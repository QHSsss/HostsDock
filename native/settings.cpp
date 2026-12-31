#include "settings.hpp"
#include <shellapi.h>
#include <windowsx.h>
#include <yyjson.h>
#include <algorithm>
#include <stdexcept>

namespace dock {
namespace {
constexpr auto settingsFile = L"\\native-settings.json";
constexpr auto runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
// 沿用旧版的启动项名称。同一份程序在线更新后仍可识别原来的设置。
constexpr auto appKey = L"hostsdock";

wstring autostartCommand() {
    wchar_t value[32768]{};
    DWORD size = sizeof(value);
    auto result = RegGetValueW(HKEY_CURRENT_USER, runKey, appKey, RRF_RT_REG_SZ, nullptr, value, &size);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return {};
    if (result != ERROR_SUCCESS) fileError("无法读取开机启动选项", result);
    return value;
}

bool startsCurrentApp(const wstring& command) {
    if (command.empty()) return false;
    auto path = executable();
    int count = 0;
    auto args = CommandLineToArgvW(command.c_str(), &count);
    if (!args) return false;
    bool matches = count == 2 && !_wcsicmp(args[0], path.c_str()) && wstring_view(args[1]) == L"--tray";
    LocalFree(args);
    return matches;
}

void setAutostart(const wstring& value) {
    bool enabled = !value.empty();
    LSTATUS status = enabled ? RegSetKeyValueW(HKEY_CURRENT_USER, runKey, appKey, REG_SZ, value.c_str(),
                                               DWORD((value.size() + 1) * sizeof(wchar_t)))
                             : RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, appKey);
    if (status != ERROR_SUCCESS && (enabled || status != ERROR_FILE_NOT_FOUND)) fileError("无法修改开机启动", status);
}

bool allowedHotkey(WORD key) {
    auto mods = HIBYTE(key), vk = LOBYTE(key);
    return (mods == (HOTKEYF_CONTROL | HOTKEYF_SHIFT) || mods == (HOTKEYF_CONTROL | HOTKEYF_ALT)) &&
           ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'));
}

class Notices final : public Window {
    Editor viewer;

public:
    using Window::Window;
    void init() override {
        auto res = FindResourceW(instance, MAKEINTRESOURCEW(202), RT_RCDATA);
        auto raw = static_cast<const char*>(LockResource(LoadResource(instance, res)));
        if (!raw) fail("无法读取开源许可。");
        viewer.create(*this, 100, true);
        viewer.set(normalize(string_view(raw, SizeofResource(instance, res))));
        viewer.send(SCI_SETWRAPMODE, SC_WRAP_WORD);
        viewer.send(SCI_SETMARGINWIDTHN, 0, 0);
        button(101, L"关闭", Tone::Border);
    }
    void layout() override {
        place(100, 12, 12, width - 24, height - 78);
        place(101, width - 100, height - 50, 84, 34);
    }
    void paint(HDC) override {}
    void command(int id, int) override {
        if (id == 101) finish(false);
    }
};

enum {
    Check = 501,
    Install,
    Stop,
    Theme,
    Scale,
    Height,
    Lines,
    Tray,
    Auto,
    Notify,
    Hotkey,
    Clear,
    About,
    Save,
    Back
};
class Preferences final : public Window {
    const wstring& folder;
    Updater& updater;
    const wstring previousStartup;
    bool dirty, initialAuto, download = false;
    Phase last = Phase::Idle;
    int lastPercent = -1;
    Settings next;
    bool start;
    wstring hint;

public:
    bool restart = false;
    Preferences(Settings& settings, const wstring& dir, Updater& updates, bool dirty)
        : Window(settings), folder(dir), updater(updates), previousStartup(autostartCommand()), dirty(dirty),
          initialAuto(startsCurrentApp(previousStartup)), next(settings), start(initialAuto) {}

    void init() override {
        button(Check, L"检查更新", Tone::Border, L'\uE72C');
        button(Install, L"更新并重启", Tone::Primary, L'\uE896');
        button(Stop, L"取消下载", Tone::Border);
        auto themes = combo(Theme);
        for (auto name : {L"跟随系统", L"浅色", L"深色"}) ComboBox_AddString(themes, name);
        ComboBox_SetCurSel(themes, next.theme == "system" ? 0 : next.theme == "light" ? 1 : 2);
        auto scale = combo(Scale), height = combo(Height);
        for (int n = 85; n <= 135; n += 5) ComboBox_AddString(scale, (std::to_wstring(n) + L"%").c_str());
        for (int n = 125; n <= 200; n += 5) ComboBox_AddString(height, (std::to_wstring(n) + L"%").c_str());
        ComboBox_SetCurSel(scale, (next.scale - 85) / 5);
        ComboBox_SetCurSel(height, (next.lineHeight - 125) / 5);
        button(Lines, L"");
        button(Tray, L"");
        button(Auto, L"");
        button(Notify, L"");
        auto key = add(Hotkey, HOTKEY_CLASSW, L"", WS_BORDER);
        SendMessageW(key, HKM_SETHOTKEY, next.hotkey, 0);
        button(Clear, L"清除", Tone::Plain);
        button(About, L"开源许可");
        button(Save, L"保存设置", Tone::Primary, L'\uE74E');
        button(Back, L"取消", Tone::Border);
        toggles();
        updateStatus();
        SetTimer(hwnd, 1, 160, nullptr);
    }
    void toggles() {
        for (auto [id, value] : {std::pair{Lines, next.numbers}, std::pair{Tray, next.tray}, std::pair{Auto, start},
                                 std::pair{Notify, next.checkOnStartup}}) {
            caption(id, value ? L"已开启" : L"已关闭");
            tone(id, value ? Tone::Selected : Tone::Border);
        }
    }
    void updateStatus() {
        last = updater.phase;
        lastPercent = updater.percent;
        bool busy = updater.busy();
        hint = L"操作前会先校验下载包，更新后保留本地配置。";
        switch (last) {
        case Phase::Checking:
            hint = L"正在获取最新正式版本…";
            break;
        case Phase::Current:
            hint = L"已是最新版本";
            break;
        case Phase::Found:
            hint = dirty ? L"有未保存的配置，请先保存再更新。"
                         : L"发现新版 " + wide(updater.available->tag) + L"  ·  " +
                               readableSize(updater.available->size);
            break;
        case Phase::Downloading:
            hint = lastPercent == 100 ? L"正在验证下载内容…" : L"正在下载  " + std::to_wstring(lastPercent) + L"%";
            break;
        case Phase::Cancelling:
            hint = L"正在取消…";
            break;
        case Phase::Ready:
            hint = L"已完成校验，正在重启…";
            break;
        case Phase::Failure:
            hint = wide(updater.error);
            break;
        default:
            break;
        }
        caption(Check, last == Phase::Checking ? L"检查中…" : last == Phase::Failure ? L"重试" : L"检查更新");
        enable(Check, !busy);
        enable(Install, !dirty && !busy);
        enable(Stop, last == Phase::Downloading);
        if (download && last == Phase::Ready) {
            restart = true;
            finish(true);
            return;
        }
        if (!busy) download = false;
        for (int id : {Theme, Scale, Height, Lines, Tray, Auto, Notify, Hotkey, Clear, Save, Back, About})
            enable(id, !download);
        layout();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void layout() override {
        place(Check, width - 149, 23, 126, 36, last != Phase::Downloading && last != Phase::Cancelling);
        place(Install, width - 166, 68, 143, 36, last == Phase::Found);
        place(Stop, width - 149, 23, 126, 36, last == Phase::Downloading || last == Phase::Cancelling);
        place(Theme, width - 175, 176, 148, 160);
        place(Scale, width - 175, 225, 148, 206);
        place(Height, width - 175, 274, 148, 206);
        for (auto [id, y] :
             {std::pair{Notify, 124}, std::pair{Lines, 320}, std::pair{Tray, 369}, std::pair{Auto, 418}})
            place(id, width - 109, y, 82, 32);
        place(Hotkey, width - 260, 468, 169, 30);
        place(Clear, width - 88, 466, 65, 34);
        place(About, 17, height - 55, 91, 35);
        place(Back, width - 231, height - 55, 75, 36);
        place(Save, width - 144, height - 55, 118, 36);
    }
    void paint(HDC dc) override {
        DrawIconEx(dc, px(24), px(18), appIcon, px(40), px(40), 0, nullptr, DI_NORMAL);
        label(dc, L"HostsDock", 78, 14, width - 246, 28, pal.ink, Brand);
        label(dc, L"原生版  " + wide(version), 79, 40, width - 250, 22, pal.sub, Small);
        label(dc, hint, 26, 67, width - (last == Phase::Found ? 206 : 52), 36,
              last == Phase::Failure ? pal.red : pal.sub, Body);
        if (last == Phase::Downloading) {
            rounded(dc, rect(26, 102, width - 52, 4), px(2), pal.line, pal.line);
            if (lastPercent) fill(dc, rect(26, 102, (width - 52) * lastPercent / 100, 4), pal.accent);
        }
        fill(dc, rect(0, 112, width, 1), pal.line);
        int y = 123;
        for (auto text : {L"启动时检查更新", L"主题", L"界面缩放", L"编辑器行高", L"显示行号",
                          L"关闭窗口时收起到托盘", L"开机启动并收起到托盘", L"全局唤起快捷键"}) {
            label(dc, text, 26, y, width - 295, 35, pal.ink);
            y += 49;
        }
        label(dc, L"快捷键可用 Ctrl + Alt 或 Ctrl + Shift 搭配字母或数字", 26, 509, width - 52, 26, pal.sub, Small);
        fill(dc, rect(0, height - 73, width, 1), pal.line);
    }
    void onClose() override {
        if (download) {
            updater.cancel();
            return;
        }
        finish(false);
    }
    optional<LRESULT> message(UINT msg, WPARAM w, LPARAM) override {
        if (msg == WM_TIMER && w == 1 && (updater.phase != last || updater.percent != lastPercent)) updateStatus();
        if (msg == WM_DESTROY) KillTimer(hwnd, 1);
        return {};
    }
    void command(int id, int) override {
        if (download && id != Stop) return;
        if (id == Back) {
            onClose();
            return;
        }
        if (id == About) {
            Notices n(prefs);
            n.modal(hwnd, L"开源许可", 780, 550, 540, 360);
            return;
        }
        if (id == Lines)
            next.numbers = !next.numbers;
        else if (id == Tray)
            next.tray = !next.tray;
        else if (id == Auto)
            start = !start;
        else if (id == Notify)
            next.checkOnStartup = !next.checkOnStartup;
        else if (id == Clear)
            SendDlgItemMessageW(hwnd, Hotkey, HKM_SETHOTKEY, 0, 0);
        else if (id == Check || id == Install || id == Stop) {
            if (id == Stop)
                updater.cancel();
            else if (!updater.busy()) {
                if (id == Install && dirty) return;
                updater.start(id == Install);
                download = id == Install;
            }
            updateStatus();
            return;
        } else if (id == Save) {
            if (!IsWindowEnabled(child(Save))) return;
            if (!initialAuto && start && !previousStartup.empty() &&
                !confirm(hwnd, L"改用原生版开机启动？",
                         L"已有其他版本的启动项。确认后将由当前程序接替，不会删除旧程序。", L"确认更换"))
                return;
            next.hotkey = WORD(SendDlgItemMessageW(hwnd, Hotkey, HKM_GETHOTKEY, 0, 0));
            next.scale = 85 + ComboBox_GetCurSel(child(Scale)) * 5;
            next.lineHeight = 125 + ComboBox_GetCurSel(child(Height)) * 5;
            auto theme = ComboBox_GetCurSel(child(Theme));
            next.theme = theme == 0 ? "system" : theme == 1 ? "light" : "dark";
            enable(Save, false);
            caption(Save, L"保存中…");
            try {
                if (initialAuto != start && autostartCommand() != previousStartup)
                    fail("开机启动项已变化，请重新打开设置后核对。");
                changeHotkey(parent, prefs.hotkey, next.hotkey);
                bool startupChanged = false;
                try {
                    if (initialAuto != start) {
                        setAutostart(start ? L"\"" + executable() + L"\" --tray" : wstring{});
                        startupChanged = true;
                    }
                    next.save(folder);
                } catch (...) {
                    changeHotkey(parent, next.hotkey, prefs.hotkey);
                    if (startupChanged) setAutostart(previousStartup);
                    throw;
                }
            } catch (...) {
                enable(Save, true);
                caption(Save, L"保存设置");
                throw;
            }
            prefs = next;
            finish(true);
            return;
        }
        toggles();
    }
};
} // namespace

void changeHotkey(HWND window, WORD from, WORD to) {
    if (from == to) return;
    if (to && !allowedHotkey(to)) fail("请使用 Ctrl + Alt 或 Ctrl + Shift 搭配字母或数字。");
    if (to) {
        auto mod = MOD_NOREPEAT | MOD_CONTROL | ((HIBYTE(to) & HOTKEYF_ALT) ? MOD_ALT : MOD_SHIFT);
        // 先注册新组合，冲突时旧快捷键仍然可用。
        if (!RegisterHotKey(window, to, mod, LOBYTE(to))) fail("该快捷键已被占用，请选择其他组合。");
    }
    if (from) UnregisterHotKey(window, from);
}

void Settings::load(const wstring& folder) {
    auto path = folder + settingsFile;
    if (!exists(path)) return;
    auto raw = read(path, 32768);
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(yyjson_read(raw.data(), raw.size(), 0),
                                                                yyjson_doc_free);
    if (!doc || !yyjson_is_obj(yyjson_doc_get_root(doc.get()))) fail("无法读取原生版设置。");
    auto value = [&](const char* key) { return yyjson_obj_get(yyjson_doc_get_root(doc.get()), key); };
    auto number = [&](const char* key, int fallback, int low, int high) {
        auto x = value(key);
        auto v = yyjson_get_sint(x);
        return yyjson_is_int(x) && v >= low && v <= high ? int(v) : fallback;
    };
    auto flag = [&](const char* key, bool fallback) {
        auto x = value(key);
        return yyjson_is_bool(x) ? yyjson_get_bool(x) : fallback;
    };
    if (auto name = yyjson_get_str(value("font")); name && *name && strlen(name) < 128) font = name;
    if (auto mode = yyjson_get_str(value("theme"));
        mode && (string_view(mode) == "dark" || string_view(mode) == "light"))
        theme = mode;
    size = number("size", size, 10, 36);
    lineHeight = number("lineHeight", lineHeight, 125, 200);
    scale = number("scale", scale, 85, 135);
    wrap = flag("wrap", wrap);
    numbers = flag("numbers", numbers);
    tray = flag("tray", tray);
    checkOnStartup = flag("checkOnStartup", checkOnStartup);
    hotkey = WORD(number("hotkey", 0, 0, 65535));
    if (!allowedHotkey(hotkey)) hotkey = 0;
    int x = number("left", 0, -60000, 60000), y = number("top", 0, -60000, 60000);
    int w = number("width", 0, 720, 20000), h = number("height", 0, 410, 20000);
    if (w && h) bounds = {x, y, x + w, y + h};
}

void Settings::save(const wstring& folder) const {
    std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> holder(yyjson_mut_doc_new(nullptr),
                                                                           yyjson_mut_doc_free);
    auto doc = holder.get();
    auto obj = yyjson_mut_obj(doc);
    if (!obj) fail("生成设置失败。");
    yyjson_mut_doc_set_root(doc, obj);
    yyjson_mut_obj_add_str(doc, obj, "font", font.c_str());
    yyjson_mut_obj_add_str(doc, obj, "theme", theme.c_str());
    yyjson_mut_obj_add_int(doc, obj, "size", size);
    yyjson_mut_obj_add_int(doc, obj, "scale", scale);
    yyjson_mut_obj_add_int(doc, obj, "lineHeight", lineHeight);
    yyjson_mut_obj_add_bool(doc, obj, "wrap", wrap);
    yyjson_mut_obj_add_bool(doc, obj, "numbers", numbers);
    yyjson_mut_obj_add_bool(doc, obj, "tray", tray);
    yyjson_mut_obj_add_bool(doc, obj, "checkOnStartup", checkOnStartup);
    yyjson_mut_obj_add_int(doc, obj, "hotkey", hotkey);
    yyjson_mut_obj_add_int(doc, obj, "left", bounds.left);
    yyjson_mut_obj_add_int(doc, obj, "top", bounds.top);
    yyjson_mut_obj_add_int(doc, obj, "width", bounds.right - bounds.left);
    yyjson_mut_obj_add_int(doc, obj, "height", bounds.bottom - bounds.top);
    std::unique_ptr<char, decltype(&free)> value(yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, nullptr),
                                                 free);
    if (!value) fail("无法生成原生版设置。");
    saveFile(folder + settingsFile, value.get(), true);
}

bool showSettings(HWND parent, Settings& settings, const wstring& folder, Updater& updates, bool dirty) {
    Preferences panel(settings, folder, updates, dirty);
    panel.modal(parent, L"设置", 558, 622);
    return panel.restart;
}
} // namespace dock
