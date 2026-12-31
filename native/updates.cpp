#include "updates.hpp"
#include <winhttp.h>
#include <yyjson.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>

namespace dock {
namespace {
constexpr char repo[] = "QHSsss/HostsDock";
constexpr auto releaseURL = L"https://api.github.com/repos/QHSsss/HostsDock/releases/latest";
constexpr auto eventPrefix = L"Local\\HostsDock.Relaunch.";

struct Internet {
    HINTERNET handle;
    explicit Internet(HINTERNET value) : handle(value) {
        if (!handle) fail("连接版本服务器失败，请检查网络后重试。");
    }
    Internet(const Internet&) = delete;
    ~Internet() { WinHttpCloseHandle(handle); }
};

std::array<int, 4> versionParts(string_view tag, bool stable) {
    constexpr auto invalid = "版本信息无效，已停止更新。";
    if (!tag.starts_with('v')) fail(invalid);
    tag.remove_prefix(1);
    std::array<int, 4> parts{0, 0, 0, INT_MAX};
    for (int i = 0; i < 4; ++i) {
        if (tag.empty() || tag.front() < '0' || tag.front() > '9') fail(invalid);
        auto [ptr, ec] = std::from_chars(tag.data(), tag.data() + tag.size(), parts[i]);
        if (ec != std::errc{} || (ptr - tag.data() > 1 && tag.front() == '0')) fail(invalid);
        tag.remove_prefix(ptr - tag.data());
        if (i < 2) {
            if (!tag.starts_with('.')) fail(invalid);
            tag.remove_prefix(1);
        } else if (i == 2 && !tag.empty() && !stable && tag.starts_with("-beta.")) {
            tag.remove_prefix(6);
        } else {
            if (!tag.empty() || (i == 3 && !parts[i])) fail(invalid);
            break;
        }
    }
    return parts;
}

string downloadURL(wstring url, size_t maxLength, bool metadata, std::atomic<bool>& cancel,
                   std::atomic<int>& progress) {
    Internet session(WinHttpOpen(L"HostsDock/" DOCK_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    WinHttpSetTimeouts(session.handle, 5000, 6000, 8000, 10000);
    ULONGLONG deadline = GetTickCount64() + (metadata ? 20000 : 120000);
    for (int jump = 0; jump < 5; ++jump) {
        if (cancel) return {};
        if (GetTickCount64() > deadline) fail("更新请求超时，请重试。");
        if ((metadata && url != releaseURL) || (!metadata && !approvedURL(url))) fail("更新地址不属于官方发布站点。");
        auto split = url.find(L'/', 8);
        auto domain = url.substr(8, split - 8);
        Internet connection(WinHttpConnect(session.handle, domain.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
        Internet request(WinHttpOpenRequest(connection.handle, L"GET", url.c_str() + split, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        // 关闭自动跳转，仅允许正式仓库及其加密附件域名。每一跳重新校验。
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
            fail("无法校验更新跳转。");
        const wchar_t* headers = metadata
                                     ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2026-03-10\r\n"
                                     : L"Accept: application/octet-stream\r\n";
        if (!WinHttpSendRequest(request.handle, headers, DWORD(-1), nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.handle, nullptr))
            fail("无法读取版本服务器响应，请稍后重试。");
        DWORD code = 0, bytes = sizeof(code);
        if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                                 &code, &bytes, nullptr))
            fail("未收到有效的下载状态。");
        if (!metadata && (code == 301 || code == 302 || code == 303 || code == 307 || code == 308)) {
            wchar_t next[8192]{};
            bytes = sizeof(next);
            if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_LOCATION, nullptr, next, &bytes, nullptr))
                fail("更新跳转无效。");
            url = next;
            continue;
        }
        if (code == 403 || code == 429) fail("版本服务器限制访问，请稍后重试。");
        if (code != 200) fail("下载失败（" + std::to_string(code) + "）。");
        string out;
        char block[32768];
        while (!cancel) {
            if (GetTickCount64() > deadline) fail("下载超时，请检查网络后重试。");
            if (!WinHttpReadData(request.handle, block, sizeof(block), &bytes)) fail("下载中断，请重新检查更新。");
            if (bytes == 0) return out;
            if (out.size() + bytes > maxLength) fail("下载内容超出允许大小。");
            out.append(block, bytes);
            if (!metadata) progress = int(out.size() * 100 / maxLength);
        }
        return {};
    }
    fail("更新地址跳转次数过多。");
}

string jsonString(yyjson_val* object, const char* key) {
    auto val = yyjson_obj_get(object, key);
    return yyjson_is_str(val) ? string(yyjson_get_str(val), yyjson_get_len(val)) : string{};
}

wstring previousPath(wstring_view token) {
    if (token.size() != 24 || !validID(utf8(token))) fail("更新交接编号无效。");
    return executable() + L"." + wstring(token) + L".bak";
}
} // namespace

bool approvedURL(wstring_view url) {
    if (url.find_first_of(L"\\\r\n\t#") != url.npos) return false;
    return url.starts_with(L"https://github.com/QHSsss/HostsDock/releases/download/") ||
           url.starts_with(L"https://release-assets.githubusercontent.com/") ||
           url.starts_with(L"https://objects.githubusercontent.com/");
}

optional<Release> checkMetadata(const string& metadata, string_view current) {
    if (current == "v0.0.0") fail("本地开发构建不支持在线更新。");
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(yyjson_read(metadata.data(), metadata.size(), 0),
                                                                yyjson_doc_free);
    auto root = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
    if (!root || !yyjson_is_false(yyjson_obj_get(root, "draft")) ||
        !yyjson_is_false(yyjson_obj_get(root, "prerelease")))
        fail("未读到有效的正式版本。");
    auto tag = jsonString(root, "tag_name");
    if (versionParts(tag, true) <= versionParts(current, false)) return {};
    auto assets = yyjson_obj_get(root, "assets");
    size_t i, n;
    yyjson_val* file;
    yyjson_arr_foreach(assets, i, n, file) {
        if (jsonString(file, "state") != "uploaded" ||
            jsonString(file, "name") != "HostsDock-" + tag + "-win-x64.exe")
            continue;
        auto digest = jsonString(file, "digest");
        auto size = yyjson_get_uint(yyjson_obj_get(file, "size"));
        if (!size || size > (128 << 20) || !digest.starts_with("sha256:") || digest.size() != 71 ||
            digest.find_first_not_of("0123456789abcdef", 7) != digest.npos)
            fail("新版校验信息无效。");
        return Release{tag, digest.substr(7), size_t(size)};
    }
    fail("新版程序尚未上传完成，请稍后重试。");
}

bool nativeResources(HMODULE module) {
    auto marker = FindResourceW(module, MAKEINTRESOURCEW(201), RT_RCDATA);
    constexpr string_view signature = "HostsDock.Win32.Scintilla";
    if (!marker || SizeofResource(module, marker) < signature.size()) return false;
    auto raw = static_cast<const char*>(LockResource(LoadResource(module, marker)));
    return raw && string_view(raw, signature.size()) == signature &&
           FindResourceW(module, MAKEINTRESOURCEW(101), RT_GROUP_ICON) &&
           FindResourceW(module, MAKEINTRESOURCEW(1), RT_MANIFEST) &&
           FindResourceW(module, MAKEINTRESOURCEW(202), RT_RCDATA);
}

void verifyPackage(const string& payload, const Release& release) {
    if (payload.size() != release.size || sha256(payload) != release.digest || !payload.starts_with("MZ"))
        fail("下载包校验失败，已保留原程序。");
}

bool Updater::busy() const {
    return phase == Phase::Checking || phase == Phase::Downloading || phase == Phase::Cancelling;
}

Updater::~Updater() {
    cancelled = true;
    if (worker.joinable()) worker.join();
}

void Updater::start(bool download) {
    if (busy() || worker.joinable()) return;
    if (download && !available) fail("请先检查更新。");
    cancelled = false;
    percent = 0;
    error.clear();
    failure.clear();
    result.reset();
    payload.clear();
    auto expected = available;
    if (!download) available.reset();
    phase = download ? Phase::Downloading : Phase::Checking;
    try {
        worker = std::thread([this, download, expected] {
            try {
                if (download) {
                    auto url = L"https://github.com/" + wide(repo) + L"/releases/download/" + wide(expected->tag) +
                               L"/HostsDock-" + wide(expected->tag) + L"-win-x64.exe";
                    payload = downloadURL(url, expected->size, false, cancelled, percent);
                    if (!cancelled) verifyPackage(payload, *expected);
                } else {
                    auto json = downloadURL(releaseURL, 1 << 20, true, cancelled, percent);
                    if (!cancelled) result = checkMetadata(json, version);
                }
            } catch (const std::exception& e) {
                failure = e.what();
            }
            PostMessageW(owner, updateMessage, 0, 0);
        });
    } catch (...) {
        phase = Phase::Idle;
        throw;
    }
}

void Updater::cancel() {
    if (!busy()) return;
    cancelled = true;
    phase = Phase::Cancelling;
}

void Updater::done() {
    if (!worker.joinable()) return;
    worker.join();
    if (cancelled) {
        payload.clear();
        phase = available ? Phase::Found : Phase::Idle;
    } else if (!failure.empty()) {
        available.reset();
        payload.clear();
        error = failure;
        phase = Phase::Failure;
    } else if (phase == Phase::Checking) {
        available = result;
        phase = available ? Phase::Found : Phase::Current;
    } else
        phase = Phase::Ready;
}

// 旧程序保持运行，直到新进程确认能够加载。任何交接失败都会优先恢复原路径。
void Updater::relaunch() {
    if (phase != Phase::Ready || !available) fail("尚未完成更新包校验。");
    verifyPackage(payload, *available);
    if (isElevated()) fail("请使用普通权限启动后再更新。");
    auto self = executable();
    auto token = wide(randomID()), old = previousPath(token);
    auto staged = self + L"." + token + L".new";
    auto digest = wide(sha256(read(self, 128 << 20)));
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, (eventPrefix + token).c_str()));
    if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) fail("无法创建更新交接事件。");
    saveFile(staged, payload, false);
    bool moved = false, installed = false;
    try {
        verifyPackage(read(staged, 128 << 20), *available);
        HMODULE image = LoadLibraryExW(staged.c_str(), nullptr,
                                       LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        bool valid = image && nativeResources(image);
        if (image) FreeLibrary(image);
        if (!valid) fail("发布包与原生版不兼容，已保留原程序。");
        if (!MoveFileW(self.c_str(), old.c_str())) fileError("无法创建回滚副本");
        moved = true;
        if (!MoveFileW(staged.c_str(), self.c_str())) fileError("无法安装更新");
        installed = true;
        auto cmd =
            L"\"" + self + L"\" --handoff " + token + L" " + std::to_wstring(GetCurrentProcessId()) + L" " + digest;
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(self.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child))
            fileError("启动新版失败");
        Handle thread(child.hThread), process(child.hProcess);
        HANDLE handles[] = {ready.value, process.value};
        if (WaitForMultipleObjects(2, handles, FALSE, 15000) != WAIT_OBJECT_0) fail("新版未能启动，已取消更新。");
    } catch (...) {
        if (installed && !MoveFileW(self.c_str(), staged.c_str())) fail("回滚遇到文件占用，原版保留于 " + utf8(old));
        if (moved && !MoveFileW(old.c_str(), self.c_str())) fail("请手动从以下位置恢复原程序 " + utf8(old));
        DeleteFileW(staged.c_str());
        throw;
    }
}

void waitForHandoff(wstring_view token, DWORD previous) {
    auto backup = previousPath(token);
    Handle owner(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, previous));
    Handle signal(OpenEventW(EVENT_MODIFY_STATE, FALSE, (eventPrefix + wstring(token)).c_str()));
    if (!owner || !signal || !exists(backup)) fail("更新交接已失效。");
    if (!SetEvent(signal.value) || WaitForSingleObject(owner.value, 30000) != WAIT_OBJECT_0)
        fail("等待旧进程退出超时。");
}

void discardPrevious(wstring_view token, wstring_view digest) {
    if (digest.size() != 64) return;
    auto path = previousPath(token);
    if (sha256(read(path, 128 << 20)) == utf8(digest)) DeleteFileW(path.c_str());
}
} // namespace dock
