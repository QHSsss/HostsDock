#include "panels.hpp"
#include "settings.hpp"

#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <algorithm>
#include <set>
#include <stdexcept>
#include <string_view>

namespace dock {
namespace {
enum {
    Create = 700,
    Current,
    Filter,
    Profiles,
    Import,
    History,
    Preferences,
    More,
    Save,
    Apply,
    Family,
    Minus,
    Size,
    Plus,
    Wrap,
    Search,
    Comment,
    Undo,
    Redo,
    Code,
    Reload,
    Disable,
    Query,
    Replacement,
    FindNext,
    ReplaceOne,
    ReplaceAll,
    CloseFind,
    Rename,
    Copy,
    Export,
    MoveUp,
    MoveDown,
    Delete,
    OpenMain,
    Exit,
    TrayFirst = 1400
};
constexpr UINT trayEvent = WM_APP + 1, rowAction = WM_APP + 2;
constexpr UINT_PTR filterTimer = 1, statusTimer = 2, editTimer = 3, settingsTimer = 4;
constexpr UINT activateMessage = WM_APP + 5;
UINT taskbarCreated{};

int CALLBACK collectFonts(const LOGFONTW* info, const TEXTMETRICW*, DWORD, LPARAM context) {
    if (*info->lfFaceName && *info->lfFaceName != L'@')
        reinterpret_cast<std::set<wstring>*>(context)->insert(info->lfFaceName);
    return TRUE;
}

COLORREF profileColor(const Profile& profile, const Palette& pal) {
    if (profile.color == "jade") return pal.green;
    if (profile.color == "orange") return RGB(213, 131, 31);
    if (profile.color == "rose") return pal.red;
    if (profile.color == "violet") return pal.ip;
    if (profile.color == "slate") return pal.sub;
    return pal.accent;
}

wstring menuText(const string& name) {
    auto text = wide(name);
    for (size_t i = 0; (i = text.find(L'&', i)) != text.npos; i += 2) text.insert(i, L"&");
    return text;
}

struct Menu {
    HMENU h = CreatePopupMenu();
    ~Menu() {
        if (h) DestroyMenu(h);
    }
    void add(int id, const wstring& name, bool available = true, bool checked = false) {
        AppendMenuW(h, MF_STRING | (available ? 0 : MF_GRAYED) | (checked ? MF_CHECKED : 0), id, name.c_str());
    }
    void split() { AppendMenuW(h, MF_SEPARATOR, 0, nullptr); }
    int select(HWND owner, POINT point, bool right = false) {
        return TrackPopupMenu(
            h, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | (right ? TPM_RIGHTALIGN : TPM_LEFTALIGN), point.x,
            point.y, 0, owner, nullptr);
    }
};

struct Workspace final : Window {
    Library& lib;
    Updater updates;
    Editor editor;
    NOTIFYICONDATAW icon{};
    bool trayAdded = false, showSearch = false, busy = false, closing = false;
    bool edited = false, systemOK = false, commonDiff = false, envDiff = false, missingGap = false;
    int sidebar = 242, hover = -1, pressedRow = -1, pressedAction = 0;
    string selected, active, revision, systemError;
    wstring notice;
    vector<string> visible;
    std::map<string, string> drafts;
    std::map<string, std::pair<LRESULT, LRESULT>> positions;

    Workspace(Settings& prefs, Library& lib) : Window(prefs), lib(lib) {}
    const Profile& current() const {
        auto profile = lib.find(selected);
        if (!profile) fail("未找到选中配置，请重新打开程序。");
        return *profile;
    }
    bool dirty(const string& id) const { return (id == selected && edited) || drafts.contains(id); }
    bool applyDirty() const { return dirty(selected) || dirty("common"); }
    bool activeHere() const { return selected == active || (selected == "common" && !active.empty()); }
    bool changed() const { return selected == "common" ? (commonDiff || missingGap) : envDiff; }

    void init() override {
        updates.owner = hwnd;
        refresh();
        selected = lib.find(active) ? active : lib.profiles[lib.profiles.size() > 1 ? 1 : 0].id;
        button(Create, L"", Tone::Border, L'\uE710');
        button(Current, L"读取当前 hosts", Tone::Border, L'\uE8A5');
        entry(Filter, L"搜索配置或域名", 96);
        auto list = add(Profiles, L"LISTBOX", L"",
                        LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | WS_VSCROLL);
        SetWindowTheme(list, pal.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        SetWindowSubclass(list, profileMouse, 1, (DWORD_PTR)this);
        button(Import, L"从文件导入", Tone::Side, L'\uE8B5');
        button(History, L"备份与恢复", Tone::Side, L'\uE81C');
        button(Preferences, L"设置", Tone::Side, L'\uE713');
        button(More, L"", Tone::Plain, L'\uE712');
        button(Save, L"保存", Tone::Border, L'\uE74E');
        button(Apply, L"应用此配置", Tone::Primary, L'\uE768');
        auto font = combo(Family);
        std::set<wstring> families = {L"Consolas", L"Microsoft YaHei UI", wide(prefs.font)};
        LOGFONTW match{};
        match.lfCharSet = DEFAULT_CHARSET;
        auto dc = GetDC(hwnd);
        EnumFontFamiliesExW(dc, &match, collectFonts, (LPARAM)&families, 0);
        ReleaseDC(hwnd, dc);
        SendMessageW(font, WM_SETREDRAW, FALSE, 0);
        for (auto& name : families) ComboBox_AddString(font, name.c_str());
        SendMessageW(font, WM_SETREDRAW, TRUE, 0);
        ComboBox_SetCurSel(font, ComboBox_FindStringExact(font, -1, wide(prefs.font).c_str()));
        SendMessageW(font, CB_SETDROPPEDWIDTH, px(266), 0);
        button(Minus, L"", Tone::Border, L'\uE738');
        auto number = entry(Size, L"", 2);
        SetWindowLongPtrW(number, GWL_STYLE, GetWindowLongPtrW(number, GWL_STYLE) | ES_CENTER | ES_NUMBER);
        button(Plus, L"", Tone::Border, L'\uE710');
        button(Wrap, L"自动换行", Tone::Plain, L'\uE8E4');
        button(Search, L"", Tone::Plain, L'\uE721');
        button(Comment, L"", Tone::Plain, L'\uE90A');
        button(Undo, L"", Tone::Plain, L'\uE7A7');
        button(Redo, L"", Tone::Plain, L'\uE7A6');
        entry(Query, L"查找", 1024);
        entry(Replacement, L"替换为", 1024);
        button(FindNext, L"下一个", Tone::Border);
        button(ReplaceOne, L"替换", Tone::Border);
        button(ReplaceAll, L"全部替换", Tone::Border);
        button(CloseFind, L"", Tone::Plain, L'\uE711');
        editor.create(*this, Code);
        button(Reload, L"", Tone::Plain, L'\uE72C');
        button(Disable, L"全部停用", Tone::Plain, L'\uE7E8');
        initTips();
        showProfile();
        refill();
        installTray();
        if (prefs.hotkey) {
            try {
                changeHotkey(hwnd, 0, prefs.hotkey);
            } catch (const std::exception& e) {
                prefs.hotkey = 0;
                notify(wide(e.what()));
            }
        }
        if (prefs.checkOnStartup && version != "v0.0.0") updates.start(false);
    }

    void initTips() {
        auto tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                       WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                                       CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, instance, nullptr);
        struct Tip {
            int id;
            const wchar_t* text;
        };
        for (auto tip :
             {Tip{Create, L"新增配置  Ctrl + N"}, Tip{More, L"名称、复制、导出、移动与删除"},
              Tip{Reload, L"重新读取生效状态"}, Tip{Minus, L"缩小字号  Ctrl + −"}, Tip{Plus, L"放大字号  Ctrl + +"},
              Tip{Size, L"字号 10 至 36，Ctrl + 0 还原"}, Tip{Search, L"查找和替换  Ctrl + F"},
              Tip{Comment, L"切换注释  Ctrl + /"}, Tip{Undo, L"撤销  Ctrl + Z"}, Tip{Redo, L"重做  Ctrl + Y"},
              Tip{CloseFind, L"关闭查找  Esc"}, Tip{Save, L"仅保存到本地  Ctrl + S"}}) {
            TOOLINFOW tool{sizeof(tool)};
            tool.hwnd = hwnd;
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.uId = (UINT_PTR)child(tip.id);
            tool.lpszText = const_cast<LPWSTR>(tip.text);
            SendMessageW(tooltip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
        }
    }

    void layout() override {
        sidebar = std::clamp(width / 5 + 12, 232, 284);
        place(Create, sidebar - 50, 17, 34, 34);
        place(Current, 16, 67, sidebar - 32, 39);
        place(Filter, 26, 126, sidebar - 52, 22);
        place(Profiles, 10, 170, sidebar - 20, height - 323, !visible.empty());
        SendDlgItemMessageW(hwnd, Profiles, LB_SETITEMHEIGHT, 0, px(48));
        place(Import, 11, height - 137, sidebar - 22, 40);
        place(History, 11, height - 94, sidebar - 22, 40);
        place(Preferences, 11, height - 51, 111, 39);
        place(More, width - 336, 18, 34, 38);
        place(Save, width - 291, 18, 94, 38);
        place(Apply, width - 185, 17, 166, 40);
        int family = std::clamp(width - sidebar - 465, 126, 212);
        int x = sidebar + 19;
        place(Family, x, 86, family, 360);
        x += family + 13;
        place(Minus, x, 86, 33, 33);
        place(Size, x + 37, 92, 36, 22);
        place(Plus, x + 77, 86, 33, 33);
        place(Wrap, x + 126, 86, 107, 33);
        place(Search, width - 183, 86, 38, 33);
        place(Comment, width - 143, 86, 38, 33);
        place(Undo, width - 96, 86, 38, 33);
        place(Redo, width - 56, 86, 38, 33);
        int span = (width - sidebar - 331) / 2;
        place(Query, sidebar + 29, 148, span, 22, showSearch);
        place(Replacement, sidebar + 59 + span, 148, span, 22, showSearch);
        place(FindNext, width - 253, 143, 67, 32, showSearch);
        place(ReplaceOne, width - 179, 143, 56, 32, showSearch);
        place(ReplaceAll, width - 116, 143, 75, 32, showSearch);
        place(CloseFind, width - 39, 143, 31, 32, showSearch);
        int top = showSearch ? 190 : 139;
        place(Code, sidebar + 1, top, width - sidebar - 2, height - top - 44);
        int statusEnd = sidebar + std::clamp((width - sidebar) * 3 / 10, 168, 300);
        place(Reload, statusEnd, height - 35, 31, 30);
        place(Disable, statusEnd + 38, height - 35, 104, 30, !active.empty());
    }

    void paint(HDC dc) override {
        fill(dc, rect(0, 0, sidebar, height), pal.side);
        fill(dc, rect(sidebar, 0, 1, height), pal.line);
        fill(dc, rect(sidebar + 1, 73, width - sidebar, 1), pal.line);
        fill(dc, rect(sidebar + 1, 131, width - sidebar, 1), pal.line);
        fill(dc, rect(sidebar + 1, height - 40, width - sidebar, 1), pal.line);
        fill(dc, rect(18, height - 146, sidebar - 36, 1), pal.line);
        DrawIconEx(dc, px(19), px(18), appIcon, px(32), px(32), 0, nullptr, DI_NORMAL);
        label(dc, L"HostsDock", 61, 14, sidebar - 118, 40, pal.ink, Brand);
        border(dc, Filter);
        if (visible.empty()) label(dc, L"未找到匹配的配置", 16, 182, sidebar - 32, 38, pal.sub, Body, DT_CENTER);
        auto newVersion = bool(updates.available);
        label(dc, newVersion ? L"有新版" : wide(version), 122, height - 51, sidebar - 136, 39,
              newVersion ? pal.accent : pal.sub, Small, DT_RIGHT);
        auto name = wide(current().name);
        SIZE size{};
        auto prev = SelectObject(dc, fonts[Heading]);
        GetTextExtentPoint32W(dc, name.c_str(), int(name.size()), &size);
        SelectObject(dc, prev);
        int titleWidth = std::min(dip(size.cx) + 3, width - sidebar - 464);
        label(dc, name, sidebar + 22, 12, titleWidth, 48, pal.ink, Heading);
        bool pending = dirty(selected) || (activeHere() && changed());
        wstring badge = dirty(selected) ? L"未保存" : pending ? L"待应用" : activeHere() ? L"生效中" : L"预览中";
        int tag = sidebar + titleWidth + 34;
        bool live = activeHere() && !pending;
        auto chip = live ? pal.addBg : pal.selected;
        rounded(dc, rect(tag, 24, 60, 24), px(6), chip, chip);
        label(dc, badge, tag, 24, 60, 24, live ? pal.green : pal.accent, Small, DT_CENTER);
        fill(dc, rect(width - 101, 91, 1, 23), pal.line);
        if (showSearch) {
            border(dc, Query);
            border(dc, Replacement);
            fill(dc, rect(sidebar + 1, 183, width - sidebar, 1), pal.line);
        }
        auto state = lib.find(active);
        wstring system = !systemOK        ? L"系统状态未知"
                         : active.empty() ? L"系统原有配置"
                                          : L"当前生效 · " + (state ? wide(state->name) : L"备份配置");
        label(dc, L"●", sidebar + 16, height - 39, 18, 38,
              !systemOK        ? pal.red
              : active.empty() ? pal.sub
                               : pal.green,
              Small, DT_CENTER);
        int statusEnd = sidebar + std::clamp((width - sidebar) * 3 / 10, 168, 300);
        label(dc, system, sidebar + 39, height - 39, statusEnd - sidebar - 41, 38, pal.sub, Small);
        int end = statusEnd + (active.empty() ? 42 : 153);
        int line = editor.line() + 1, column = int(editor.send(SCI_GETCOLUMN, editor.send(SCI_GETCURRENTPOS))) + 1;
        auto cursor = L"UTF-8      第 " + std::to_wstring(line) + L" 行，第 " + std::to_wstring(column) + L" 列";
        label(dc, notice.empty() ? cursor : notice, end, height - 39, width - end - 20, 38,
              notice.empty() ? pal.sub : pal.accent, Small, DT_RIGHT);
    }

    void drawItem(const DRAWITEMSTRUCT& item) override {
        if (item.CtlID != Profiles) return;
        if (item.itemID >= visible.size()) {
            fill(item.hDC, item.rcItem, pal.side);
            if (visible.empty())
                label(item.hDC, L"未找到匹配的配置", 0, 6, dip(item.rcItem.right), 36, pal.sub, Small, DT_CENTER);
            return;
        }
        auto p = lib.find(visible[item.itemID]);
        if (!p) return;
        bool live = p->id == active;
        bool common = p->id == "common";
        bool actions = !common && !live && (hover == int(item.itemID) || selected == p->id);
        auto drawing = item;
        if (actions) {
            auto r = item.rcItem;
            fill(item.hDC, r, pal.side);
            drawing.rcItem.right -= px(55);
            int x = dip(r.right) - 55, y = dip(r.top);
            label(item.hDC, L"\uE70F", x, y, 26, 48, pal.sub, IconSmall, DT_CENTER);
            label(item.hDC, L"\uE74D", x + 26, y, 27, 48, pal.red, IconSmall, DT_CENTER);
        }
        drawRow(*this, drawing, wide(p->name), {}, profileColor(*p, pal), live, dirty(p->id), common);
    }

    static LRESULT CALLBACK profileMouse(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ptr) {
        auto& self = *reinterpret_cast<Workspace*>(ptr);
        if (msg == WM_MOUSELEAVE) {
            self.hover = -1;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) {
            auto hit = SendMessageW(h, LB_ITEMFROMPOINT, 0, l);
            int row = LOWORD(hit);
            RECT r{};
            if (HIWORD(hit) || row >= int(self.visible.size()) || ListBox_GetItemRect(h, row, &r) == LB_ERR ||
                GET_Y_LPARAM(l) < r.top || GET_Y_LPARAM(l) >= r.bottom)
                row = -1;
            if (msg == WM_MOUSEMOVE && self.hover != row) {
                self.hover = row;
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
                TrackMouseEvent(&track);
                InvalidateRect(h, nullptr, FALSE);
            }
            int right = r.right - GET_X_LPARAM(l);
            int action = 0;
            if (row >= 0 && (row == self.hover || self.selected == self.visible[row]) &&
                self.visible[row] != "common" && self.visible[row] != self.active && right >= 0 &&
                right <= self.px(55))
                action = right <= self.px(29) ? Delete : Rename;
            if (msg == WM_LBUTTONDOWN) {
                self.pressedRow = row;
                self.pressedAction = action;
                if (action) {
                    SetCapture(h);
                    return 0;
                }
            } else if (msg == WM_LBUTTONUP && self.pressedAction) {
                bool same = action == self.pressedAction && self.pressedRow == row;
                self.pressedAction = 0;
                ReleaseCapture();
                if (same) SendMessageW(self.hwnd, rowAction, action, row);
                return 0;
            }
        }
        if (msg == WM_CAPTURECHANGED) self.pressedAction = 0;
        return DefSubclassProc(h, msg, w, l);
    }

    void notify(wstring message) {
        notice = std::move(message);
        if (hwnd) {
            SetTimer(hwnd, statusTimer, 4200, nullptr);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void refresh() {
        active.clear();
        systemOK = false;
        commonDiff = false;
        missingGap = false;
        envDiff = false;
        systemError.clear();
        try {
            auto doc = Document::parse(read(lib.hosts));
            revision = sha256(doc.raw);
            active = doc.active;
            auto p = lib.find(active);
            auto common = clean(lib.profiles[0].content);
            if (p) {
                auto expected = active == "common" ? common : joined(common, clean(p->content));
                envDiff = doc.rules() != expected || (active != "common" && (!doc.whole || !doc.base.empty()));
            } else
                envDiff = !active.empty();
            commonDiff = doc.common ? *doc.common != common : envDiff;
            missingGap = doc.missingGap;
            systemOK = true;
        } catch (const std::exception& e) {
            systemError = e.what();
        }
        if (trayAdded) updateTrayText();
        if (editor.hwnd) {
            layout();
            updateActions();
            InvalidateRect(child(Profiles), nullptr, FALSE);
        }
    }

    void refill() {
        auto list = child(Profiles);
        auto term = lower(trim(utf8(controlText(child(Filter)))));
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListBox_ResetContent(list);
        visible.clear();
        hover = -1;
        int focus = -1;
        for (const auto& p : lib.profiles) {
            if (!term.empty() && lower(p.name).find(term) == string::npos &&
                lower(drafts.contains(p.id) ? drafts.at(p.id) : p.content).find(term) == string::npos)
                continue;
            if (p.id == selected) focus = int(visible.size());
            visible.push_back(p.id);
            ListBox_AddString(list, wide(p.name).c_str());
        }
        ListBox_SetCurSel(list, focus);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        place(Profiles, 10, 170, sidebar - 20, height - 323, !visible.empty());
        InvalidateRect(hwnd, nullptr, FALSE);
        InvalidateRect(list, nullptr, FALSE);
    }

    void updateActions() {
        if (!editor.hwnd) return;
        bool gap = selected == "common" && missingGap && !commonDiff && !dirty(selected);
        auto label = selected == "common" ? (gap            ? L"补上空行"
                                             : applyDirty() ? L"保存并应用公共规则"
                                                            : L"应用公共规则")
                     : applyDirty()       ? L"保存并应用"
                                          : L"应用此配置";
        caption(Apply, label);
        enable(Apply, !busy && systemOK && (!activeHere() || changed() || applyDirty()));
        enable(Save, !busy && dirty(selected));
        enable(Disable, !busy && systemOK && !active.empty());
        enable(Undo, editor.send(SCI_CANUNDO) != 0);
        enable(Redo, editor.send(SCI_CANREDO) != 0);
        tone(Wrap, prefs.wrap ? Tone::Selected : Tone::Plain);
        enable(Minus, prefs.size > 10);
        enable(Plus, prefs.size < 36);
        if (GetFocus() != child(Size)) caption(Size, std::to_wstring(prefs.size));
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // 草稿按配置编号分开。切换预览只缓存编辑内容，不自动保存，更不修改系统文件。
    void cacheDraft() {
        if (selected.empty() || !editor.hwnd) return;
        KillTimer(hwnd, editTimer);
        if (edited) {
            auto value = editor.text();
            if (value == normalize(current().content))
                drafts.erase(selected);
            else
                drafts[selected] = std::move(value);
            edited = false;
            InvalidateRect(child(Profiles), nullptr, FALSE);
        }
        positions[selected] = {editor.send(SCI_GETCURRENTPOS), editor.send(SCI_GETFIRSTVISIBLELINE)};
    }

    void showProfile() {
        auto draft = drafts.find(selected);
        editor.set(draft != drafts.end() ? draft->second : normalize(current().content));
        if (auto p = positions.find(selected); p != positions.end()) {
            editor.send(SCI_GOTOPOS, p->second.first);
            editor.send(SCI_SETFIRSTVISIBLELINE, p->second.second);
        }
        edited = false;
        updateActions();
    }

    void selectProfile(const string& id, bool reveal) {
        if (!lib.find(id)) return;
        if (id != selected) {
            cacheDraft();
            selected = id;
            showProfile();
        }
        if (reveal) {
            caption(Filter, L"");
            KillTimer(hwnd, filterTimer);
            refill();
        } else {
            auto i = std::find(visible.begin(), visible.end(), selected);
            if (i != visible.end()) ListBox_SetCurSel(child(Profiles), int(i - visible.begin()));
            InvalidateRect(child(Profiles), nullptr, FALSE);
        }
    }

    void saveDrafts(bool all, bool includeCommon) {
        cacheDraft();
        auto data = lib.profiles;
        vector<string> saved;
        for (auto& p : data) {
            auto draft = drafts.find(p.id);
            if (draft == drafts.end()) continue;
            if (!all && p.id != selected && !(includeCommon && p.id == "common")) continue;
            p.content = draft->second;
            saved.push_back(p.id);
        }
        if (saved.empty()) return;
        lib.save(data);
        for (const auto& id : saved) drafts.erase(id);
        editor.send(SCI_SETSAVEPOINT);
        InvalidateRect(child(Profiles), nullptr, FALSE);
        refresh();
    }

    void apply(bool disable) {
        cacheDraft();
        const string before = revision;
        // 更新公共区时不把环境中尚未应用的编辑内容写进去。
        if (!disable) saveDrafts(false, true);
        auto action = disable ? Action::Disable : selected == "common" ? Action::Common : Action::Environment;
        auto plan = lib.preview({action, selected}, before);
        bool success = showPreview(hwnd, prefs, lib, plan, action, current().name);
        refresh();
        if (success)
            notify(disable                    ? L"已停用并还原"
                   : action == Action::Common ? L"公共规则已更新"
                                              : L"已应用 " + wide(current().name));
    }

    void themeChanged() override {
        if (!editor.hwnd) return;
        editor.configure(*this);
        SendDlgItemMessageW(hwnd, Family, CB_SETITEMHEIGHT, (WPARAM)-1, px(25));
        SendDlgItemMessageW(hwnd, Family, CB_SETITEMHEIGHT, 0, px(27));
        updateActions();
    }
    void changeFont(int size) {
        prefs.size = std::clamp(size, 10, 36);
        caption(Size, std::to_wstring(prefs.size));
        editor.configure(*this);
        updateActions();
        SetTimer(hwnd, settingsTimer, 400, nullptr);
    }
    void searchBar(bool open) {
        showSearch = open;
        layout();
        tone(Search, open ? Tone::Selected : Tone::Plain);
        InvalidateRect(hwnd, nullptr, FALSE);
        if (open) {
            auto n = editor.send(SCI_GETSELECTIONEND) - editor.send(SCI_GETSELECTIONSTART);
            if (n > 0 && n <= 256) {
                string value(n + 1, 0);
                editor.send(SCI_GETSELTEXT, 0, (LPARAM)value.data());
                value.pop_back();
                if (value.find('\n') == value.npos) caption(Query, wide(value));
            }
            SetFocus(child(Query));
            SendDlgItemMessageW(hwnd, Query, EM_SETSEL, 0, -1);
        } else
            SetFocus(editor.hwnd);
    }

    void newProfile(int type) {
        cacheDraft();
        Profile p{randomID(), "", "blue", ""};
        if (type == Copy) {
            p.name = current().name + " 副本";
            p.color = current().color;
            p.content = editor.text();
        } else if (type == Import) {
            auto path = pickFile(hwnd, false);
            if (!path) return;
            auto base = path->substr(path->find_last_of(L"\\/") + 1);
            p.name = utf8(base.substr(0, base.find_last_of('.')));
            auto doc = Document::parse(read(*path));
            p.content = doc.whole ? doc.rules() : displayText(doc.base);
            if (trim(p.content).empty() || p.content.size() > maxRules)
                fail("请导入有内容且不超过 1 MB 的文本配置。");
        }
        if (editProfile(hwnd, prefs, lib, p, false)) {
            selectProfile(p.id, true);
            notify(L"已保存新配置");
        }
    }

    void profileAction(int type, string id) {
        cacheDraft();
        auto item = lib.find(id);
        if (!item || (id == "common" && type != Copy && type != Export)) return;
        if (type == Copy) {
            newProfile(Copy);
            return;
        }
        if (type == Export) {
            auto path = pickFile(hwnd, true, wide(item->name));
            if (!path) return;
            if (!lower(utf8(*path)).ends_with(".txt")) fail("请选择 .txt 文本文件。");
            auto value = editor.text();
            if (value.size() > maxRules) fail("导出内容超过 1 MB。");
            string output;
            for (char c : normalize(value)) {
                if (c == '\n') output += '\r';
                output += c;
            }
            saveFile(*path, output, true);
            notify(L"已导出当前内容");
            return;
        }
        if (type == Rename) {
            auto p = *item;
            if (editProfile(hwnd, prefs, lib, p, true)) {
                refill();
                refresh();
            }
            return;
        }
        auto data = lib.profiles;
        auto i = int(item - lib.profiles.data());
        if (type == Delete) {
            if (id == active) fail("请先停用生效环境，再删除配置。");
            wstring detail = L"只删除这份本地配置，当前 hosts 和备份不受影响。";
            if (dirty(id)) detail += L"\n尚未保存的编辑内容也会被删除。";
            if (!confirm(hwnd, L"删除「" + wide(item->name) + L"」？", detail, L"确认删除", true)) return;
            data.erase(data.begin() + i);
            lib.save(data);
            drafts.erase(id);
            positions.erase(id);
            if (selected == id) {
                selected = data[std::min(i, int(data.size()) - 1)].id;
                showProfile();
            }
            notify(L"已删除配置");
        } else if (type == MoveUp || type == MoveDown) {
            int to = i + (type == MoveUp ? -1 : 1);
            if (to < 1 || to >= int(data.size())) return;
            std::swap(data[i], data[to]);
            lib.save(data);
        }
        refill();
        refresh();
    }

    void popup(POINT point, bool right) {
        Menu menu;
        auto idx = &current() - lib.profiles.data();
        if (idx) menu.add(Rename, L"名称与颜色");
        menu.add(Copy, L"复制为新配置");
        menu.add(Export, L"导出当前内容…");
        if (idx) {
            menu.split();
            menu.add(MoveUp, L"上移", idx > 1);
            menu.add(MoveDown, L"下移", idx + 1 < ptrdiff_t(lib.profiles.size()));
            menu.split();
            menu.add(Delete, active == selected ? L"请先停用后删除" : L"删除配置", active != selected && systemOK);
        }
        auto id = menu.select(hwnd, point, right);
        if (id) profileAction(id, selected);
    }

    void updateTrayText() {
        auto p = lib.find(active);
        auto tooltip = L"HostsDock · " + (!systemOK        ? wstring(L"状态未知")
                                          : active.empty() ? wstring(L"未启用")
                                          : p              ? wide(p->name)
                                                           : wstring(L"备份配置"));
        wcsncpy_s(icon.szTip, tooltip.c_str(), _TRUNCATE);
        if (trayAdded) Shell_NotifyIconW(NIM_MODIFY, &icon);
    }

    void installTray() {
        icon = {sizeof(icon)};
        icon.hWnd = hwnd;
        icon.uID = 1;
        icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        icon.uCallbackMessage = trayEvent;
        icon.hIcon = trayIcon;
        trayAdded = false;
        updateTrayText();
        trayAdded = Shell_NotifyIconW(NIM_ADD, &icon);
        if (!trayAdded) notify(L"托盘不可用，关闭时将退出");
    }

    void reveal() {
        if (!IsWindowEnabled(hwnd)) {
            auto top = GetLastActivePopup(hwnd);
            if (top) SetForegroundWindow(top);
            return;
        }
        ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(hwnd);
        if (!busy) refresh();
    }

    void trayMenu() {
        if (!IsWindowEnabled(hwnd) || busy) {
            reveal();
            return;
        }
        refresh();
        Menu menu;
        menu.add(OpenMain, L"打开 HostsDock");
        menu.split();
        int next = TrayFirst;
        for (const auto& p : lib.profiles)
            if (p.id != "common") menu.add(next++, menuText(p.name), systemOK, p.id == active);
        menu.split();
        menu.add(Disable, L"全部停用", systemOK && !active.empty());
        menu.add(Exit, L"退出");
        POINT point{};
        GetCursorPos(&point);
        SetForegroundWindow(hwnd);
        int pick = menu.select(hwnd, point, false);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        if (!pick) return;
        if (pick == Exit) {
            exitApp(false);
            return;
        }
        reveal();
        if (pick == Disable) {
            command(Disable, 0);
            return;
        }
        if (pick >= TrayFirst && pick - TrayFirst + 1 < int(lib.profiles.size())) {
            cacheDraft();
            selectProfile(lib.profiles[pick - TrayFirst + 1].id, true);
            if (applyDirty()) {
                notify(L"有未保存内容，请先核对并保存");
                return;
            }
            if (IsWindowEnabled(child(Apply))) command(Apply, 0);
        }
    }

    void saveWindow() {
        if (!IsIconic(hwnd) && !IsZoomed(hwnd)) GetWindowRect(hwnd, &prefs.bounds);
        prefs.save(lib.folder);
    }

    void exitApp(bool restart) {
        if (closing) return;
        cacheDraft();
        if (!drafts.empty()) {
            if (restart) fail("仍有未保存的配置，请先保存。");
            reveal();
            auto answer = MessageBoxW(hwnd, L"还有未保存的配置。退出前是否全部保存？\n选择「否」将丢弃未保存的修改。",
                                      L"退出 HostsDock", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
            if (answer == IDCANCEL) return;
            if (answer == IDYES) saveDrafts(true, false);
        }
        saveWindow();
        if (restart) {
            try {
                updates.relaunch();
            } catch (...) {
                updates.available.reset();
                updates.phase = Phase::Idle;
                throw;
            }
        }
        closing = true;
        updates.cancel();
        DestroyWindow(hwnd);
    }

    void onClose() override {
        if (!IsWindowEnabled(hwnd) || busy || closing) return;
        cacheDraft();
        if (prefs.tray && trayAdded) {
            saveWindow();
            ShowWindow(hwnd, SW_HIDE);
        } else
            exitApp(false);
    }

    void command(int id, int code) override {
        if (busy || closing) return;
        if (id == Filter && code == EN_CHANGE) {
            SetTimer(hwnd, filterTimer, 140, nullptr);
            return;
        }
        if (id == Profiles && code == LBN_SELCHANGE) {
            int row = ListBox_GetCurSel(child(Profiles));
            if (row >= 0 && row < int(visible.size())) selectProfile(visible[row], false);
            return;
        }
        if (id == Family && code == CBN_SELCHANGE) {
            // 选择通知到达时组合框显示文本可能还没刷新，按选中索引读取字体。
            auto box = child(Family);
            auto index = ComboBox_GetCurSel(box);
            if (index == CB_ERR) return;
            auto length = ComboBox_GetLBTextLen(box, index);
            if (length <= 0) return;
            wstring face(length + 1, L'\0');
            if (ComboBox_GetLBText(box, index, face.data()) == CB_ERR) return;
            face.resize(length);
            prefs.font = utf8(face);
            changeFont(prefs.size);
            return;
        }
        if (id == Size && code == EN_KILLFOCUS) {
            auto value = controlText(child(Size));
            changeFont(value.empty() ? prefs.size : _wtoi(value.c_str()));
            return;
        }
        if (!buttons.contains(id)) return;
        if (!IsWindowEnabled(child(id))) return;
        busy = true;
        auto previous = controlText(child(id));
        bool loading = id == Apply || id == Save || id == Current || id == History || id == Disable;
        if (loading) {
            caption(id, id == Save ? L"保存中…" : id == Apply || id == Disable ? L"预览中…" : L"读取中…");
            enable(id, false);
            UpdateWindow(child(id));
        }
        auto release = [&] {
            busy = false;
            if (!hwnd) return;
            if (loading) {
                caption(id, previous);
                enable(id, true);
            }
            updateActions();
        };
        try {
            switch (id) {
            case Create:
            case Import:
                newProfile(id);
                break;
            case More: {
                RECT box{};
                GetWindowRect(child(More), &box);
                popup({box.right, box.bottom}, true);
                break;
            }
            case Save:
                saveDrafts(false, false);
                notify(L"已保存到本地");
                break;
            case Apply:
            case Disable:
                apply(id == Disable);
                break;
            case Current:
            case History: {
                cacheDraft();
                auto imported = showBackups(hwnd, prefs, lib, id == History);
                if (!imported.empty()) selectProfile(imported, true);
                refresh();
                break;
            }
            case Preferences: {
                cacheDraft();
                auto restart = showSettings(hwnd, prefs, lib.folder, updates, !drafts.empty());
                if (restart) {
                    exitApp(true);
                    break;
                }
                arrange();
                refreshTheme();
                break;
            }
            case Minus:
            case Plus:
                changeFont(prefs.size + (id == Plus ? 1 : -1));
                SetFocus(editor.hwnd);
                break;
            case Wrap:
                prefs.wrap = !prefs.wrap;
                changeFont(prefs.size);
                break;
            case Search:
                searchBar(!showSearch);
                break;
            case CloseFind:
                searchBar(false);
                break;
            case Comment:
                editor.comment();
                SetFocus(editor.hwnd);
                break;
            case Undo:
                editor.send(SCI_UNDO);
                SetFocus(editor.hwnd);
                break;
            case Redo:
                editor.send(SCI_REDO);
                SetFocus(editor.hwnd);
                break;
            case FindNext:
            case ReplaceOne:
            case ReplaceAll: {
                auto needle = utf8(controlText(child(Query)));
                if (needle.empty()) {
                    SetFocus(child(Query));
                    break;
                }
                if (id == FindNext) {
                    if (!editor.search(needle)) notify(L"没有匹配内容");
                } else {
                    auto n = editor.replace(needle, utf8(controlText(child(Replacement))), id == ReplaceAll);
                    notify(L"已替换 " + std::to_wstring(n) + L" 处");
                }
                break;
            }
            case Reload:
                refresh();
                if (!systemOK) fail(systemError);
                notify(L"已重新读取系统状态");
                break;
            }
        } catch (...) {
            if (id == Apply || id == Disable) refresh();
            release();
            throw;
        }
        release();
    }

    bool key(MSG& msg) override {
        if (busy || closing || !IsWindowEnabled(hwnd)) return false;
        const auto k = msg.wParam;
        const bool ctrl = GetKeyState(VK_CONTROL) & 0x8000;
        const auto focus = GetFocus();
        if (msg.message == WM_MOUSEWHEEL && ctrl && msg.hwnd == editor.hwnd) {
            changeFont(prefs.size + (GET_WHEEL_DELTA_WPARAM(msg.wParam) > 0 ? 1 : -1));
            return true;
        }
        if (msg.message != WM_KEYDOWN) return false;
        if (ctrl && !(GetKeyState(VK_MENU) & 0x8000)) {
            if (k == 'F') {
                searchBar(true);
                return true;
            }
            if (k == 'N' || k == 'S') {
                if (!(msg.lParam & (1LL << 30))) command(k == 'N' ? Create : Save, 0);
                return true;
            }
            if (k == 'K') {
                SetFocus(child(Filter));
                SendDlgItemMessageW(hwnd, Filter, EM_SETSEL, 0, -1);
                return true;
            }
            if (k == VK_OEM_2 && focus == editor.hwnd) {
                command(Comment, 0);
                return true;
            }
            if (k == VK_OEM_PLUS || k == VK_ADD || k == VK_OEM_MINUS || k == VK_SUBTRACT || k == '0') {
                changeFont(k == '0' ? 15 : prefs.size + (k == VK_OEM_PLUS || k == VK_ADD ? 1 : -1));
                return true;
            }
        }
        if (k == VK_RETURN && focus == child(Size)) {
            SetFocus(editor.hwnd);
            return true;
        }
        if (k == VK_RETURN && (focus == child(Query) || focus == child(Replacement))) {
            if (focus == child(Query) && (GetKeyState(VK_SHIFT) & 0x8000))
                editor.search(utf8(controlText(focus)), true);
            else
                command(focus == child(Query) ? FindNext : ReplaceOne, 0);
            return true;
        }
        if (k == VK_ESCAPE && focus == child(Filter)) {
            caption(Filter, L"");
            SetFocus(editor.hwnd);
            return true;
        }
        if (k == VK_ESCAPE && showSearch) {
            searchBar(false);
            return true;
        }
        if (k == VK_DELETE && focus == child(Profiles)) {
            profileAction(Delete, selected);
            return true;
        }
        return false;
    }

    optional<LRESULT> message(UINT msg, WPARAM w, LPARAM l) override {
        if (msg == taskbarCreated) {
            installTray();
            if (!trayAdded) reveal();
            return 0;
        }
        switch (msg) {
        case WM_CTLCOLORLISTBOX:
            if ((HWND)l == child(Profiles)) return (LRESULT)sideBrush;
            break;
        case WM_NOTIFY: {
            auto note = (SCNotification*)l;
            if (note->nmhdr.hwndFrom != editor.hwnd || editor.loading) break;
            if (note->nmhdr.code == SCN_STYLENEEDED)
                editor.styleTo(note->position);
            else if (note->nmhdr.code == SCN_MODIFIED &&
                     (note->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))) {
                edited = true;
                if (note->linesAdded) editor.margin();
                SetTimer(hwnd, editTimer, 160, nullptr);
                updateActions();
            } else if (note->nmhdr.code == SCN_UPDATEUI) {
                auto r = rect(width - 255, height - 39, 255, 39);
                InvalidateRect(hwnd, &r, FALSE);
            }
            break;
        }
        case WM_TIMER:
            if (w < filterTimer || w > settingsTimer || busy || !IsWindowEnabled(hwnd)) break;
            KillTimer(hwnd, w);
            if (w == statusTimer) {
                notice.clear();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (w == settingsTimer) prefs.save(lib.folder);
            if (w == editTimer) {
                cacheDraft();
                updateActions();
            }
            if (w == filterTimer) {
                cacheDraft();
                refill();
            }
            return 0;
        case WM_CONTEXTMENU:
            if ((HWND)w == child(Profiles) && !busy) {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                if (pt.x == -1 && pt.y == -1) {
                    RECT r{};
                    GetWindowRect(child(Profiles), &r);
                    pt = {r.left + 20, r.top + 20};
                } else {
                    auto point = pt;
                    ScreenToClient(child(Profiles), &point);
                    auto hit = SendDlgItemMessageW(hwnd, Profiles, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y));
                    if (HIWORD(hit) || LOWORD(hit) >= visible.size()) return 0;
                    RECT bounds{};
                    ListBox_GetItemRect(child(Profiles), LOWORD(hit), &bounds);
                    if (!PtInRect(&bounds, point)) return 0;
                    selectProfile(visible[LOWORD(hit)], false);
                }
                popup(pt, false);
                return 0;
            }
            break;
        case rowAction:
            if (!busy && IsWindowEnabled(hwnd) && l >= 0 && size_t(l) < visible.size())
                profileAction(int(w), visible[l]);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) != WA_INACTIVE && !busy && !closing && IsWindowEnabled(hwnd)) refresh();
            break;
        case WM_HOTKEY:
        case activateMessage:
            reveal();
            return 0;
        case trayEvent:
            if (l == WM_LBUTTONUP) reveal();
            if (l == WM_RBUTTONUP) trayMenu();
            return 0;
        case updateMessage:
            updates.done();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_DESTROY:
            closing = true;
            if (trayAdded) Shell_NotifyIconW(NIM_DELETE, &icon);
            if (prefs.hotkey) UnregisterHotKey(hwnd, prefs.hotkey);
            for (auto timer : {filterTimer, statusTimer, editTimer, settingsTimer}) KillTimer(hwnd, timer);
            PostQuitMessage(0);
            return 0;
        }
        return {};
    }
};

int runApp(bool tray, int argc, wchar_t** argv) {
    const bool handoff = argc == 5 && wstring_view(argv[1]) == L"--handoff";
    if (handoff) waitForHandoff(argv[2], DWORD(_wtoi(argv[3])));
    // 与旧版共用同一个实例锁，两版不能同时编辑配置库和切换前原件。
    Handle single(CreateMutexW(nullptr, FALSE, L"wails-app-io.github.qhssss.hostsdock-sim"));
    if (!single) fileError("无法建立应用实例");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (auto previous = FindWindowW(mainClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(previous, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(previous, activateMessage, 0, 0);
        } else if (!tray) {
            fail("已有 HostsDock 正在运行。请先从系统托盘退出旧版，再打开原生版。");
        }
        return 0;
    }
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    Library lib(dataFolder(), systemHosts());
    lib.open();
    Settings settings;
    settings.load(lib.folder);
    Workspace view(settings, lib);
    view.create(nullptr, L"HostsDock", 1190, 740, 868, 532);
    if (handoff) {
        try {
            discardPrevious(argv[2], argv[4]);
        } catch (...) {
            view.notify(L"新版已启动，旧版副本仍保留");
        }
    }
    if (!tray || !view.trayAdded) {
        ShowWindow(view.hwnd, SW_SHOWNORMAL);
        UpdateWindow(view.hwnd);
        SetFocus(view.editor.hwnd);
    }
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        try {
            if (view.key(msg)) continue;
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && msg.hwnd != view.editor.hwnd &&
                IsDialogMessageW(view.hwnd, &msg))
                continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } catch (const std::exception& e) {
            alert(view.hwnd, e.what());
        }
    }
    return int(msg.wParam);
}
} // namespace
} // namespace dock

int WINAPI wWinMain(HINSTANCE app, HINSTANCE, LPWSTR, int) {
    using namespace dock;
    instance = app;
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    const auto action = argc > 1 ? wstring_view(argv[1]) : wstring_view{};
    if (action == L"--check") {
        // 无界面自检只注册编辑器类与读取资源，不加载配置，不创建窗口或托盘。
        if (!nativeResources(instance) || !Scintilla_RegisterClasses(instance)) return 1;
        WNDCLASSEXW editor{sizeof(editor)};
        bool registered = GetClassInfoExW(instance, L"Scintilla", &editor) != FALSE;
        Scintilla_ReleaseResources();
        return registered ? 0 : 1;
    }
    if (action == L"--apply") {
        try {
            return argc == 4 ? elevatedWrite(argv[2], argv[3]) : 1;
        } catch (...) {
            return 1;
        }
    }
    if (argc > 1 && !(action == L"--tray" && argc == 2) && !(action == L"--handoff" && argc == 5)) return 1;
    const auto co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int status = 1;
    try {
        setupClasses();
        status = runApp(action == L"--tray", argc, argv);
    } catch (const std::exception& e) {
        alert(nullptr, e.what());
    }
    Scintilla_ReleaseResources();
    if (trayIcon && trayIcon != appIcon) DestroyIcon(trayIcon);
    if (appIcon) DestroyIcon(appIcon);
    if (SUCCEEDED(co)) CoUninitialize();
    LocalFree(argv);
    return status;
}
