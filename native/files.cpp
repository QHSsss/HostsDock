#include "files.hpp"
#include <shlobj.h>
#include <shellapi.h>
#include <windns.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace dock {
namespace {
constexpr auto changed = "系统 hosts 已被其他程序修改，请刷新后重新核对。";
constexpr auto occupied = "其他程序正在占用 hosts，请释放文件占用后重新应用。";

struct Busy {};
struct View {
    void* data;
    ~View() {
        if (data) UnmapViewOfFile(data);
    }
};

BY_HANDLE_FILE_INFORMATION regular(HANDLE h, bool writable = false) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info)) fileError("无法读取文件属性");
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        (writable && ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) || info.nNumberOfLinks != 1)))
        fail("文件是链接、只读文件或特殊文件，操作已停止。");
    return info;
}

string readHandle(HANDLE h, size_t limit) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size)) fileError("无法读取文件大小");
    if (size.QuadPart < 0 || uint64_t(size.QuadPart) > limit) fail("文件超过允许的大小。");
    string data(size_t(size.QuadPart), '\0');
    DWORD count = 0;
    if (!data.empty() && !ReadFile(h, data.data(), DWORD(data.size()), &count, nullptr)) {
        if (GetLastError() == ERROR_LOCK_VIOLATION) fail(occupied);
        fileError("读取文件失败");
    }
    if (count != data.size()) fail("读取期间文件长度发生变化，请重新读取。");
    return data;
}

void writeBytes(HANDLE h, string_view data) {
    DWORD n = 0;
    if (!data.empty() && (!WriteFile(h, data.data(), DWORD(data.size()), &n, nullptr) || n != data.size()))
        fileError("文件未能完整写入");
    if (!SetEndOfFile(h) || !FlushFileBuffers(h)) fileError("无法完成写入");
}

struct PendingFile {
    wstring path;
    PendingFile(const wstring& destination, string_view data) {
        path =
            destination.substr(0, destination.find_last_of(L"\\/") + 1) + L".hostsdock-" + wide(randomID()) + L".tmp";
        Handle h(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!h) fileError("无法创建临时文件");
        try {
            writeBytes(h.value, data);
        } catch (...) {
            h.close();
            DeleteFileW(path.c_str());
            throw;
        }
    }
    ~PendingFile() {
        if (!path.empty()) DeleteFileW(path.c_str());
    }
};

void seekStart(HANDLE h) {
    if (!SetFilePointerEx(h, {}, nullptr, FILE_BEGIN)) fileError("定位文件失败");
}

void replaceOnce(const wstring& path, const string& revision, const string& after) {
    Handle input(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!input) {
        if (GetLastError() == ERROR_SHARING_VIOLATION) throw Busy{};
        fileError("无法打开 hosts");
    }
    auto info = regular(input.value, true);
    auto before = readHandle(input.value, maxHosts);
    if (sha256(before) != revision) fail(changed);
    Document::parse(before);
    if (before == after) return;
    PendingFile pending(path, after);
    {
        Handle check(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!check) fail(changed);
        auto now = regular(check.value, true);
        if (info.dwVolumeSerialNumber != now.dwVolumeSerialNumber || info.nFileIndexHigh != now.nFileIndexHigh ||
            info.nFileIndexLow != now.nFileIndexLow)
            fail(changed);
    }
    if (ReplaceFileW(path.c_str(), pending.path.c_str(), nullptr, 0, nullptr, nullptr)) {
        pending.path.clear();
        return;
    }
    // 有些系统服务允许共享写入却禁止替换。只在这种情况下锁定原件并再次比对。
    auto code = GetLastError();
    if (code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION) fileError("替换 hosts 失败", code);
    input.close();
    Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        if (GetLastError() == ERROR_SHARING_VIOLATION) throw Busy{};
        fileError("无法写入 hosts");
    }
    regular(file.value, true);
    OVERLAPPED block{};
    if (!LockFileEx(file.value, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, maxHosts + 1, 0, &block))
        throw Busy{};
    if (readHandle(file.value, maxHosts) != before) fail(changed);
    try {
        seekStart(file.value);
        writeBytes(file.value, after);
        seekStart(file.value);
        if (readHandle(file.value, maxHosts) != after) fail("写入后校验失败。");
    } catch (...) {
        try {
            seekStart(file.value);
            writeBytes(file.value, before);
        } catch (...) {
            fail("写入失败且无法回滚，请立即从备份恢复。");
        }
        throw;
    }
    UnlockFileEx(file.value, 0, maxHosts + 1, 0, &block);
}
} // namespace

[[noreturn]] void fileError(string what, DWORD code) {
    if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION) fail(what + "，文件正被其他程序占用。");
    if (code == ERROR_ACCESS_DENIED) fail(what + "，请检查写入权限或只读属性。");
    fail(what + "（系统错误 " + std::to_string(code) + "）。");
}

Mutex::Mutex(const wstring& name) : handle(CreateMutexW(nullptr, FALSE, name.c_str())) {
    if (!handle || GetLastError() == ERROR_ALREADY_EXISTS) fail("已有操作正在进行，请稍后重试。");
}

bool exists(const wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) return false;
    fileError("无法检查文件状态");
}

wstring executable() {
    wstring path(32768, 0);
    DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!n || n >= path.size()) fail("无法确定应用路径。");
    path.resize(n);
    return path;
}

wstring dataFolder() {
    PWSTR raw{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw))) fail("无法定位本地数据目录。");
    wstring dir(raw);
    CoTaskMemFree(raw);
    return dir + L"\\HostsDock";
}

wstring systemHosts() {
    wchar_t dir[MAX_PATH + 1]{};
    auto n = GetSystemDirectoryW(dir, MAX_PATH);
    if (!n || n >= MAX_PATH) fail("无法定位系统目录。");
    return wstring(dir) + L"\\drivers\\etc\\hosts";
}

void ensureDirectory(const wstring& path) {
    if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        fileError("无法创建数据目录");
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        fail("数据目录异常，请检查链接或目录权限。");
}

string read(const wstring& path, size_t limit) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) fileError("无法读取文件");
    regular(file.value);
    return readHandle(file.value, limit);
}

void saveFile(const wstring& path, string_view bytes, bool replace) {
    PendingFile tmp(path, bytes);
    if (!MoveFileExW(tmp.path.c_str(), path.c_str(),
                     MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
        fileError("保存失败，原文件已保留");
    tmp.path.clear();
}

void removeChecked(const wstring& path, const string& expected) {
    Handle h(CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!h) fileError("无法打开要删除的备份");
    regular(h.value, true);
    if (sha256(readHandle(h.value, maxHosts)) != expected) fail("备份内容已变化，请重新核对。");
    // 校验和删除使用同一个句柄，避免误删被换到同名路径的新文件。
    FILE_DISPOSITION_INFO info{TRUE};
    if (!SetFileInformationByHandle(h.value, FileDispositionInfo, &info, sizeof(info))) fileError("无法删除备份");
}

void replaceChecked(const wstring& path, const string& beforeHash, const string& after) {
    Document::parse(after);
    Mutex guard(L"Global\\HostsDock.SystemWrite." + wide(sha256(utf8(path))));
    for (DWORD delay : {0, 100, 250, 500}) {
        if (delay) Sleep(delay);
        try {
            replaceOnce(path, beforeHash, after);
            return;
        } catch (const Busy&) {
        }
    }
    fail(occupied);
}

bool isElevated() {
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) fileError("无法检查权限");
    Handle held(token);
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size)) fileError("读取权限失败");
    return elevation.TokenIsElevated != 0;
}

// 授权进程只接收一次性编号与摘要，不接受目标路径；原文不写进命令行或临时目录。
constexpr size_t resultSize = 1024;
constexpr size_t mapSize = sizeof(DWORD) + 64 + maxHosts + resultSize;
constexpr auto mapPrefix = L"Local\\HostsDock.Commit.";
void applySystem(const string& beforeHash, const string& after, void* owner) {
    if (isElevated()) {
        replaceChecked(systemHosts(), beforeHash, after);
        return;
    }
    if (beforeHash.size() != 64 || after.size() > maxHosts) fail("预览已失效。");
    wstring id = wide(randomID());
    string packet = beforeHash + after;
    Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(mapSize),
                                      (mapPrefix + id).c_str()));
    if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS) fail("创建本地授权通道失败。");
    View view{MapViewOfFile(mapping.value, FILE_MAP_WRITE, 0, 0, mapSize)};
    if (!view.data) fail("打开本地授权通道失败。");
    auto data = static_cast<char*>(view.data);
    DWORD len = DWORD(packet.size());
    memcpy(data, &len, sizeof(len));
    memcpy(data + sizeof(len), packet.data(), packet.size());
    wstring self = executable(), parameters = L"--apply " + id + L" " + wide(sha256(packet));
    SHELLEXECUTEINFOW run{sizeof(run)};
    run.hwnd = static_cast<HWND>(owner);
    run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    run.lpVerb = L"runas";
    run.lpFile = self.c_str();
    run.lpParameters = parameters.c_str();
    run.nShow = SW_HIDE;
    if (!ShellExecuteExW(&run)) {
        if (GetLastError() == ERROR_CANCELLED) fail("已取消管理员授权，系统文件保持不变。");
        fileError("请求管理员权限失败");
    }
    Handle child(run.hProcess);
    if (WaitForSingleObject(child.value, 60000) != WAIT_OBJECT_0) fail("暂时无法确认写入结果，请重新读取后核对。");
    DWORD code = 1;
    GetExitCodeProcess(child.value, &code);
    if (code != 0) {
        const char* error = data + mapSize - resultSize;
        fail(*error ? string(error, strnlen(error, resultSize)) : "未能完成写入，请重新读取系统文件。");
    }
}

int elevatedWrite(wstring_view id, wstring_view proof) {
    if (id.size() != 24 || !validID(utf8(id)) || proof.size() != 64 || !isElevated()) return 1;
    Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, (mapPrefix + wstring(id)).c_str()));
    if (!mapping) return 1;
    View view{MapViewOfFile(mapping.value, FILE_MAP_WRITE, 0, 0, mapSize)};
    if (!view.data) return 1;
    auto data = static_cast<char*>(view.data);
    DWORD len{};
    memcpy(&len, data, sizeof(len));
    if (len < 64 || len > maxHosts + 64) return 1;
    try {
        const string packet(data + sizeof(len), len);
        if (sha256(packet) != utf8(proof)) fail("授权内容已变化，未写入。");
        replaceChecked(systemHosts(), packet.substr(0, 64), packet.substr(64));
        return 0;
    } catch (const std::exception& e) {
        auto size = std::min(strlen(e.what()), resultSize - 1);
        memcpy(data + mapSize - resultSize, e.what(), size);
        return 1;
    }
}
} // namespace dock
