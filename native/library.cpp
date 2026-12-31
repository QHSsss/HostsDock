#include "files.hpp"
#include <wincrypt.h>
#include <windns.h>
#include <yyjson.h>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace dock {
namespace {
constexpr auto stale = "本地配置已被其他程序修改，请先导出草稿，再重新打开。";
constexpr auto oldBackup = "备份内容已变化，请重新选择并核对。";
constexpr auto backupDir = L"\\backups\\";
constexpr auto originalName = L"\\before-switch.bin";

size_t characterCount(string_view s) {
    return std::count_if(s.begin(), s.end(), [](unsigned char ch) { return (ch & 0xc0) != 0x80; });
}

void validateProfiles(const vector<Profile>& items) {
    if (items.empty() || items.front().id != "common" || items.front().name != "公共规则") fail("缺少公共规则。");
    std::unordered_set<string> ids, names;
    for (const auto& p : items) {
        if (!validID(p.id) || !ids.insert(p.id).second) fail("配置编号无效或重复。");
        if (p.name.empty() || characterCount(p.name) > 60 || trim(p.name) != p.name ||
            std::any_of(p.name.begin(), p.name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
            fail("配置名称应为 1 至 60 个字符，不能含有控制字符。");
        if (!names.insert(lower(p.name)).second) fail("配置名称已存在，请更换名称。");
        if (std::find(std::begin(colors), std::end(colors), p.color) == std::end(colors)) fail("配置颜色无效。");
        if (p.content.size() > maxRules || p.content.find('\0') != string::npos)
            fail("单个配置不能超过 1 MB 或含有空字符。");
    }
}

string encodeLibrary(const vector<Profile>& items) {
    validateProfiles(items);
    std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> holder(yyjson_mut_doc_new(nullptr),
                                                                           yyjson_mut_doc_free);
    auto doc = holder.get();
    auto root = yyjson_mut_arr(doc);
    if (!doc || !root) fail("无法生成本地配置。");
    yyjson_mut_doc_set_root(doc, root);
    for (const auto& p : items) {
        auto obj = yyjson_mut_obj(doc);
        if (!obj || !yyjson_mut_obj_add_str(doc, obj, "id", p.id.c_str()) ||
            !yyjson_mut_obj_add_str(doc, obj, "name", p.name.c_str()) ||
            !yyjson_mut_obj_add_str(doc, obj, "color", p.color.c_str()) ||
            !yyjson_mut_obj_add_str(doc, obj, "content", p.content.c_str()) || !yyjson_mut_arr_append(root, obj))
            fail("无法生成本地配置。");
    }
    size_t n = 0;
    std::unique_ptr<char, decltype(&free)> json(yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &n), free);
    if (!json || n > maxLibrary) fail("无法保存配置，请检查编码和大小（最多 32 MB）。");
    return string(json.get(), n);
}

string encodeLabel(const string& label) {
    if (label.empty()) return {};
    DWORD n = 0;
    constexpr auto flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    if (!CryptBinaryToStringA((const BYTE*)label.data(), DWORD(label.size()), flags, nullptr, &n))
        fail("无法编码备注。");
    string result(n, '\0');
    if (!CryptBinaryToStringA((const BYTE*)label.data(), DWORD(label.size()), flags, result.data(), &n))
        fail("无法编码备注。");
    result.resize(n);
    while (result.ends_with('=')) result.pop_back();
    std::replace(result.begin(), result.end(), '+', '-');
    std::replace(result.begin(), result.end(), '/', '_');
    return result;
}

optional<Backup> parseBackup(const string& file) {
    if (!file.ends_with(".bak") || file.size() < 44 || file.size() > 180 || file[8] != '-' || file[15] != '-')
        return {};
    for (size_t i = 0; i < 15; ++i)
        if (i != 8 && (file[i] < '0' || file[i] > '9')) return {};
    if (!validID(string_view(file).substr(16, 24))) return {};
    Backup record;
    record.file = file;
    const string suffix = file.substr(40, file.size() - 44);
    if (suffix.empty()) return record;
    record.manual = true;
    if (suffix == "-manual") return record;
    if (!suffix.starts_with("-manual-") || suffix.size() <= 8) return {};
    const string encoded = suffix.substr(8);
    if (encoded.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != string::npos)
        return {};
    string b64 = encoded;
    std::replace(b64.begin(), b64.end(), '-', '+');
    std::replace(b64.begin(), b64.end(), '_', '/');
    while (b64.size() % 4) b64 += '=';
    DWORD n = 96;
    record.label.resize(n);
    if (!CryptStringToBinaryA(b64.data(), DWORD(b64.size()), CRYPT_STRING_BASE64, (BYTE*)record.label.data(), &n,
                              nullptr, nullptr))
        return {};
    record.label.resize(n);
    if (record.label.find('\0') != string::npos ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, record.label.data(), n, nullptr, 0) ||
        encodeLabel(record.label) != encoded)
        return {};
    return record;
}

string timestamp(const SYSTEMTIME& s, bool compact) {
    char buf[40]{};
    snprintf(buf, sizeof(buf), compact ? "%04u%02u%02u-%02u%02u%02u" : "%04u-%02u-%02u %02u:%02u:%02u", s.wYear,
             s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
    return buf;
}
} // namespace

Library::Library(wstring directory, wstring file)
    : folder(std::move(directory)), hosts(std::move(file)), configPath(folder + L"\\profiles.json") {
}

void Library::open() {
    ensureDirectory(folder);
    ensureDirectory(folder + L"\\backups");
    Mutex guard(L"Local\\HostsDock.Library." + wide(sha256(utf8(folder))));
    if (!exists(configPath)) {
        vector<Profile> examples = {{"common", "公共规则", "slate", "# 公共规则会与所选环境一同应用\n"},
                                    {randomID(), "本地开发", "blue",
                                     "# 本地开发 · 示例域名可直接替换\n127.0.0.1    app.example.test    "
                                     "api.example.test\n127.0.0.1    static.example.test\n"},
                                    {randomID(), "测试环境", "jade",
                                     "# 测试环境 · 请将示例地址改为实际地址\n192.0.2.10    app.example.test    "
                                     "api.example.test\n192.0.2.10    static.example.test\n"}};
        saveFile(configPath, encodeLibrary(examples), false);
    }
    string data = read(configPath, maxLibrary);
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(yyjson_read(data.data(), data.size(), 0),
                                                                yyjson_doc_free);
    if (!doc || !yyjson_is_arr(yyjson_doc_get_root(doc.get()))) fail("配置库格式无效，已保留原文件。");
    vector<Profile> items;
    size_t index, count;
    yyjson_val* item;
    yyjson_arr_foreach(yyjson_doc_get_root(doc.get()), index, count, item) {
        auto field = [item](const char* key) {
            auto val = yyjson_obj_get(item, key);
            if (!yyjson_is_str(val)) fail("配置记录缺少字段，已保留原文件。");
            return string(yyjson_get_str(val), yyjson_get_len(val));
        };
        items.push_back({field("id"), field("name"), field("color"), field("content")});
    }
    validateProfiles(items);
    profiles = std::move(items);
    revision = sha256(data);
}

const Profile* Library::find(string_view id) const {
    for (auto& p : profiles)
        if (p.id == id) return &p;
    return nullptr;
}

void Library::save(const vector<Profile>& items) {
    Mutex guard(L"Local\\HostsDock.Library." + wide(sha256(utf8(folder))));
    string bytes = encodeLibrary(items);
    if (sha256(read(configPath, maxLibrary)) != revision) fail(stale);
    std::unordered_set<string> keep;
    for (auto& p : items) keep.insert(p.id);
    for (const auto& p : profiles)
        if (!keep.contains(p.id)) {
            auto active = Document::parse(read(hosts)).active;
            if (find(active) && !keep.contains(active)) fail("请先停用当前环境，再删除配置。");
            break;
        }
    saveFile(configPath, bytes, true);
    profiles = items;
    revision = sha256(bytes);
}

vector<Backup> Library::history() const {
    vector<Backup> list;
    WIN32_FIND_DATAW info{};
    auto handle = FindFirstFileW((folder + backupDir + L"*.bak").c_str(), &info);
    if (handle == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return {};
        fileError("无法读取备份列表");
    }
    struct Guard {
        HANDLE h;
        ~Guard() { FindClose(h); }
    } guard{handle};
    do {
        if (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        auto row = parseBackup(utf8(info.cFileName));
        if (!row) continue;
        FILETIME local{};
        SYSTEMTIME time{};
        FileTimeToLocalFileTime(&info.ftLastWriteTime, &local);
        FileTimeToSystemTime(&local, &time);
        row->date = timestamp(time, false);
        row->size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        row->modified = (uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
        list.push_back(std::move(*row));
    } while (FindNextFileW(handle, &info));
    if (GetLastError() != ERROR_NO_MORE_FILES) fileError("读取备份列表失败");
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.modified > b.modified; });
    return list;
}

string Library::snapshot(const string& file) const {
    if (file.empty()) return read(hosts);
    if (!parseBackup(file)) fail("无效的备份编号。");
    return read(folder + backupDir + wide(file));
}

string Library::backup(const string& raw, const string& label, bool manual) const {
    auto note = trim(label);
    if (characterCount(note) > 24 ||
        std::any_of(note.begin(), note.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        fail("备份备注最多 24 个字符，不能含控制字符。");
    if (manual && read(hosts) != raw) fail("系统文件已变化，请重新读取后再备份。");
    SYSTEMTIME now{};
    GetLocalTime(&now);
    auto file = timestamp(now, true) + "-" + randomID();
    if (manual) file += "-manual" + (note.empty() ? string{} : "-" + encodeLabel(note));
    file += ".bak";
    saveFile(folder + backupDir + wide(file), raw, false);
    return file;
}

void Library::removeBackup(const string& file, const string& expected) const {
    if (expected.empty() || !parseBackup(file)) fail("请先查看要删除的备份。");
    removeChecked(folder + backupDir + wide(file), expected);
}

string Library::original() const {
    auto path = folder + originalName;
    if (!exists(path)) fail("缺少切换前的原文件，请从备份中预览并恢复整份文件。");
    return read(path, maxHosts + 65);
}

Change Library::preview(const Request& request, const string& expected) const {
    if (sha256(read(configPath, maxLibrary)) != revision) fail(stale);
    auto doc = Document::parse(read(hosts));
    if (sha256(doc.raw) != expected) fail("系统文件已变化，请刷新后重新核对。");
    Change plan;
    plan.libraryHash = revision;
    const auto& common = profiles.front().content;
    switch (request.action) {
    case Action::Environment: {
        auto selected = find(request.target);
        if (!selected || selected->id == "common") fail("请先选择环境。");
        plan.after = doc.applyEnvironment(*selected, common);
        break;
    }
    case Action::Common: {
        auto current = find(doc.active);
        plan.after = doc.updateCommon(common, current ? current->content : "");
        // 早期版本曾用公共规则整份覆盖。清空或注释最后一条映射时，都要找回完整原件。
        if (doc.active == "common" && doc.whole && plan.after == doc.base) plan.after = doc.disable(original());
        break;
    }
    case Action::Disable:
        if (doc.active.empty()) fail("当前没有启用任何软件规则。");
        plan.after = doc.disable(doc.whole ? original() : "");
        break;
    case Action::FullRestore:
    case Action::ManagedRestore: {
        if (request.backupName.empty()) fail("请选择要恢复的备份。");
        auto raw = snapshot(request.backupName);
        if (sha256(raw) != request.backupHash) fail(oldBackup);
        plan.backupName = request.backupName;
        plan.backupHash = request.backupHash;
        auto archive = Document::parse(std::move(raw));
        if (request.action == Action::FullRestore)
            plan.after = std::move(archive.raw);
        else if (archive.active.empty() && doc.whole)
            plan.after = doc.disable(original());
        else
            plan.after = doc.restoreManaged(archive);
        break;
    }
    }
    if (doc.raw == plan.after) fail("当前文件与预览结果相同，无需写入。");
    auto next = Document::parse(plan.after);
    // 连续切换不能用上一个环境覆盖最初的原件，停用始终回到本轮切换前。
    if (!doc.whole && next.whole) plan.original = sha256(doc.base) + "\n" + doc.base;
    plan.before = std::move(doc.raw);
    return plan;
}

void Library::commit(const Change& plan, void* owner) const {
    Mutex guard(L"Local\\HostsDock.Library." + wide(sha256(utf8(folder))));
    if (sha256(read(configPath, maxLibrary)) != plan.libraryHash) fail(stale);
    if (!plan.backupName.empty() && sha256(snapshot(plan.backupName)) != plan.backupHash) fail(oldBackup);
    if (read(hosts) != plan.before) fail("预览之后系统文件已变化，请重新核对。");
    // 必须先写好可回滚的备份，再请求系统权限。测试构建只能写临时文件。
    backup(plan.before, "", false);
    if (plan.original) saveFile(folder + originalName, *plan.original, true);
#ifdef HOSTSDOCK_TEST
    (void)owner;
    if (hosts == systemHosts()) fail("测试禁止写入系统文件。");
    replaceChecked(hosts, sha256(plan.before), plan.after);
#else
    if (hosts != systemHosts()) fail("写入目标异常。");
    applySystem(sha256(plan.before), plan.after, owner);
#endif
    if (read(hosts) != plan.after) fail("文件已写入，但内容再次发生变化，请重新读取核对。");
#ifndef HOSTSDOCK_TEST
    HMODULE dns = LoadLibraryExW(L"dnsapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto flush = dns ? reinterpret_cast<BOOL(WINAPI*)()>(GetProcAddress(dns, "DnsFlushResolverCache")) : nullptr;
    const bool ok = flush && flush();
    if (dns) FreeLibrary(dns);
    if (!ok) fail("配置已写入，系统解析缓存未能刷新。");
#endif
}
} // namespace dock
