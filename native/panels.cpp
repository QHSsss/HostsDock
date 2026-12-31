#include "panels.hpp"
#include <windowsx.h>
#include <uxtheme.h>
#include <algorithm>
#include <stdexcept>
#include <thread>

namespace dock {

void drawRow(Window& ui, const DRAWITEMSTRUCT& item, const wstring& name, const wstring& note, COLORREF accent,
             bool active, bool dirty, bool common) {
    HDC dc = item.hDC;
    auto r = item.rcItem;
    fill(dc, r, ui.pal.side);
    if (item.itemID == UINT(-1)) return;
    const bool selected = item.itemState & ODS_SELECTED;
    int left = ui.dip(r.left), top = ui.dip(r.top), w = ui.dip(r.right - r.left), h = ui.dip(r.bottom - r.top);
    if (selected) {
        rounded(dc, ui.rect(left + 1, top + 2, w - 3, h - 4), ui.px(8), ui.pal.selected, ui.pal.selected);
        rounded(dc, ui.rect(left + 1, top + h / 2 - 10, 3, 20), ui.px(2), ui.pal.accent, ui.pal.accent);
    }
    if (!note.empty()) {
        ui.label(dc, name, left + 13, top + 6, w - 24, 23, selected ? ui.pal.accent : ui.pal.ink, Bold);
        ui.label(dc, note, left + 13, top + 29, w - 24, h - 35, ui.pal.sub, Small);
        return;
    }
    ui.label(dc, common ? L"\uE81E" : L"\uE7F4", left + 11, top, 22, h, accent, Symbol, DT_CENTER);
    const int reserve = active ? 66 : 14;
    ui.label(dc, name, left + 39, top, w - 39 - reserve - (dirty ? 12 : 0), h, selected ? ui.pal.accent : ui.pal.ink,
             selected ? Bold : Body);
    if (dirty) ui.label(dc, L"●", left + w - reserve - 12, top, 12, h, RGB(221, 137, 50), Small, DT_CENTER);
    if (active) ui.label(dc, L"● 生效中", left + w - 64, top, 56, h, ui.pal.green, Small, DT_CENTER);
}

namespace {
constexpr int field = 120, choose = 121, save = 122, back = 123;
class ProfileForm final : public Window {
    Library& lib;
    Profile& profile;
    bool rename;

public:
    ProfileForm(Settings& prefs, Library& lib, Profile& profile, bool rename)
        : Window(prefs), lib(lib), profile(profile), rename(rename) {}
    void init() override {
        auto name = entry(field, L"例如：预发布环境", 120);
        setText(name, wide(profile.name));
        SendMessageW(name, EM_SETSEL, 0, -1);
        auto list = combo(choose);
        int i = 0, selected = 0;
        for (auto color : {L"蓝色", L"绿色", L"橙色", L"紫色", L"玫红", L"灰蓝"}) {
            ComboBox_AddString(list, color);
            if (profile.color == colors[i++]) selected = i - 1;
        }
        ComboBox_SetCurSel(list, selected);
        button(back, L"取消", Tone::Border);
        button(save, L"保存", Tone::Primary, L'\uE74E');
    }
    void layout() override {
        place(field, 32, 54, width - 64, 22);
        place(choose, 23, 128, width - 46, 235);
        place(back, width - 208, height - 57, 77, 36);
        place(save, width - 120, height - 57, 97, 36);
    }
    void paint(HDC dc) override {
        label(dc, L"配置名称", 23, 14, width - 46, 26, pal.ink, Bold);
        border(dc, field);
        label(dc, L"标识颜色", 23, 94, width - 46, 26, pal.ink, Bold);
        fill(dc, rect(0, height - 78, width, 1), pal.line);
    }
    void command(int id, int) override {
        if (id == back) finish(false);
        if (id != save || !IsWindowEnabled(child(save))) return;
        auto index = ComboBox_GetCurSel(child(choose));
        if (index < 0 || index >= int(std::size(colors))) return;
        auto data = lib.profiles;
        auto p = profile;
        p.name = trim(utf8(controlText(child(field))));
        p.color = colors[index];
        if (rename) {
            auto found = std::find_if(data.begin(), data.end(), [&](const Profile& item) { return item.id == p.id; });
            if (found == data.end() || p.id == "common") fail("配置不可重命名。");
            *found = p;
        } else
            data.push_back(p);
        enable(save, false);
        caption(save, L"保存中…");
        try {
            lib.save(data);
        } catch (...) {
            caption(save, L"保存");
            enable(save, true);
            throw;
        }
        profile = std::move(p);
        finish(true);
    }
    bool key(MSG& msg) override {
        if (msg.wParam != VK_RETURN || GetFocus() != child(field)) return false;
        command(save, 0);
        return true;
    }
};

enum { PreviewEditor = 200, Compared, Current, Result, Look, FindNext, Confirm, Cancel };
constexpr UINT writeDone = WM_APP + 90;
class Preview final : public Window {
    const Library& lib;
    const Change& plan;
    Action action;
    wstring detail, applyText;
    string before, after, changes, formatBefore, formatAfter, error;
    Editor editor;
    int selected = Compared;
    std::thread worker;
    bool writing = false;

public:
    Preview(Settings& prefs, const Library& lib, const Change& plan, Action type, const string& title)
        : Window(prefs), lib(lib), plan(plan), action(type) {
        before = displayText(plan.before, &formatBefore);
        after = displayText(plan.after, &formatAfter);
        changes = differences(before, after);
        switch (action) {
        case Action::Environment:
            detail = L"将用公共规则和「" + wide(title) + L"」替换整份 hosts，未包含的原有映射会停用。";
            applyText = L"确认替换";
            break;
        case Action::Common:
            if (auto doc = Document::parse(plan.before);
                doc.active == "common" && doc.whole && Document::parse(plan.after).active.empty()) {
                detail = L"旧版曾用公共规则替换整份文件。移除最后一条映射后将还原切换前的内容。";
                applyText = L"确认停用并还原";
            } else {
                detail = L"只更新公共规则，保留当前环境与其他内容。";
                applyText = L"确认更新公共规则";
            }
            break;
        case Action::Disable:
            detail = L"停用软件管理的规则并还原切换前的内容，保留已保存的配置。";
            applyText = L"确认停用并还原";
            break;
        case Action::FullRestore:
            detail = L"整份恢复会将备份之后手动添加的行一同回退，请核对恢复后的全文。";
            applyText = L"确认恢复整份文件";
            break;
        case Action::ManagedRestore:
            detail = L"只恢复软件管理的规则，保留标记以外的其他内容。";
            applyText = L"确认恢复软件规则";
            break;
        }
        if (changes.empty()) selected = Result;
    }
    ~Preview() override {
        if (worker.joinable()) worker.join();
    }
    void init() override {
        button(Compared, changes.empty() ? L"差异过多" : L"变更对比");
        button(Current, L"当前全文");
        button(Result, action == Action::FullRestore || action == Action::ManagedRestore ? L"恢复后全文"
                       : action == Action::Disable                                       ? L"停用后全文"
                       : action == Action::Common                                        ? L"更新后全文"
                                                                                         : L"应用后全文");
        entry(Look, L"查找内容", 128);
        button(FindNext, L"查找");
        editor.create(*this, PreviewEditor, true);
        button(Cancel, L"取消", Tone::Border);
        button(Confirm, applyText, Tone::Primary, L'\uE73E');
        enable(Compared, !changes.empty());
        display(selected);
    }
    void display(int id) {
        selected = id;
        for (int tab : {Compared, Current, Result}) tone(tab, id == tab ? Tone::Selected : Tone::Plain);
        editor.set(id == Compared ? changes : id == Current ? before : after, id == Compared);
        editor.configure(*this);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void layout() override {
        place(Compared, 20, 54, 96, 34);
        place(Current, 120, 54, 96, 34);
        place(Result, 220, 54, 108, 34);
        place(Look, width - 251, 61, 158, 20);
        place(FindNext, width - 78, 54, 58, 34);
        place(PreviewEditor, 1, 106, width - 2, height - 184);
        place(Cancel, width - 277, height - 57, 82, 37);
        place(Confirm, width - 183, height - 57, 163, 37);
    }
    void themeChanged() override { editor.configure(*this); }
    void paint(HDC dc) override {
        label(dc, detail, 22, 10, width - 44, 32, pal.ink, Bold);
        border(dc, Look);
        fill(dc, rect(0, 99, width, 1), pal.line);
        fill(dc, rect(0, height - 72, width, 1), pal.line);
        auto state = changes.empty() ? L"差异较多，请核对全文" : L"写入前自动备份，可能需要管理员授权";
        label(dc, writing ? L"正在备份并写入，请完成系统授权…" : state, 22, height - 64, width - 320, 25, pal.sub,
              Small);
        label(dc, wide(formatBefore) + L"  →  " + wide(formatAfter), 22, height - 40, width - 321, 23, pal.sub,
              Small);
    }
    void onClose() override {
        if (!writing) finish(false);
    }
    void command(int id, int) override {
        if (writing) return;
        if (id == Cancel)
            finish(false);
        else if (id >= Compared && id <= Result)
            display(id);
        else if (id == FindNext) {
            if (!editor.search(utf8(controlText(child(Look))))) MessageBeep(MB_ICONINFORMATION);
        } else if (id == Confirm) {
            writing = true;
            enable(Confirm, false);
            enable(Cancel, false);
            caption(Confirm, L"写入中…");
            InvalidateRect(hwnd, nullptr, FALSE);
            try {
                worker = std::thread([this] {
                    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                    try {
                        lib.commit(plan, hwnd);
                    } catch (const std::exception& e) {
                        error = e.what();
                    }
                    if (SUCCEEDED(init)) CoUninitialize();
                    PostMessageW(hwnd, writeDone, 0, 0);
                });
            } catch (...) {
                writing = false;
                enable(Confirm, true);
                enable(Cancel, true);
                caption(Confirm, applyText);
                throw;
            }
        }
    }
    bool key(MSG& msg) override {
        if ((GetKeyState(VK_CONTROL) & 0x8000) && msg.wParam == 'F') {
            SetFocus(child(Look));
            return true;
        }
        if (GetFocus() == child(Look) && msg.wParam == VK_RETURN) {
            command(FindNext, 0);
            return true;
        }
        return false;
    }
    optional<LRESULT> message(UINT msg, WPARAM, LPARAM l) override {
        if (msg == WM_NOTIFY) {
            auto note = (SCNotification*)l;
            if (note->nmhdr.hwndFrom == editor.hwnd && note->nmhdr.code == SCN_STYLENEEDED)
                editor.styleTo(note->position);
        }
        if (msg == writeDone && writing) {
            worker.join();
            if (!error.empty()) alert(hwnd, error);
            writing = false;
            finish(error.empty());
            return 0;
        }
        return {};
    }
};

enum {
    SnapList = 300,
    SnapEditor,
    Note,
    Manual,
    Reload,
    CopyProfile,
    RemoveBackup,
    Scope,
    Restore,
    Live,
    SearchText,
    SearchButton
};
class Snapshots final : public Window {
    Library& lib;
    vector<Backup> rows;
    Editor editor;
    string file, raw, encoding, error;
    int sidebar = 252;
    bool history, loaded = false, locked = false;
    const Backup* selected() const {
        if (file.empty()) return nullptr;
        auto it = std::find_if(rows.begin(), rows.end(), [&](auto& r) { return r.file == file; });
        return it == rows.end() ? nullptr : &*it;
    }

public:
    string newID;
    Snapshots(Settings& prefs, Library& lib, bool history) : Window(prefs), lib(lib), history(history) {}
    void init() override {
        button(Live, L"当前 hosts", Tone::Side, L'\uE8A5');
        auto list = add(SnapList, L"LISTBOX", L"",
                        LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
        SetWindowTheme(list, pal.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        editor.create(*this, SnapEditor, true);
        entry(Note, L"备份备注（选填）", 48);
        button(Manual, L"立即备份", Tone::Primary, L'\uE7B8');
        button(Reload, L"重新读取", Tone::Border, L'\uE72C');
        button(CopyProfile, L"另存为配置", Tone::Border, L'\uE8C8');
        button(RemoveBackup, L"删除备份", Tone::Warn, L'\uE74D');
        auto scope = combo(Scope);
        ComboBox_AddString(scope, L"整份文件");
        ComboBox_AddString(scope, L"仅软件规则");
        ComboBox_SetCurSel(scope, 0);
        button(Restore, L"预览恢复", Tone::Primary, L'\uE890');
        entry(SearchText, L"查找原文", 128);
        button(SearchButton, L"查找");
        reload("", history);
    }
    void reload(string wanted, bool first = false) {
        rows = lib.history();
        auto list = child(SnapList);
        int current = -1;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListBox_ResetContent(list);
        for (size_t i = 0; i < rows.size(); ++i) {
            ListBox_AddString(list, wide(rows[i].date).c_str());
            if (rows[i].file == wanted) current = int(i);
        }
        if (first && !rows.empty()) current = 0;
        ListBox_SetCurSel(list, current);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, FALSE);
        display(current);
    }
    void display(int index) {
        if (index >= int(rows.size())) return;
        file = index < 0 ? "" : rows[index].file;
        if (index < 0) ListBox_SetCurSel(child(SnapList), -1);
        loaded = false;
        error.clear();
        raw.clear();
        encoding.clear();
        try {
            raw = lib.snapshot(file);
            auto text = displayText(raw, &encoding);
            editor.set(text);
            loaded = true;
        } catch (const std::exception& e) {
            error = e.what();
            editor.set("读取失败\n\n" + error + "\n\n请点击右上角「重新读取」。");
        }
        enable(CopyProfile, loaded);
        enable(RemoveBackup, loaded);
        enable(Restore, loaded);
        tone(Live, file.empty() ? Tone::Selected : Tone::Side);
        if (width > 0) layout();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void layout() override {
        sidebar = std::clamp(width / 4, 220, 288);
        place(Live, 13, 86, sidebar - 26, 40);
        place(SnapList, 10, 173, sidebar - 20, height - 184, !rows.empty());
        SendDlgItemMessageW(hwnd, SnapList, LB_SETITEMHEIGHT, 0, px(62));
        place(Note, 159, 26, std::min(width - 494, 314), 22);
        place(Manual, 181 + std::min(width - 494, 314), 17, 125, 39);
        place(Reload, width - 147, 17, 125, 39);
        place(CopyProfile, width - 151, 91, 130, 36);
        place(RemoveBackup, width - 273, 91, 114, 36, !file.empty());
        place(SnapEditor, sidebar + 1, 151, width - sidebar - 1, height - 230);
        place(Scope, width - 288, height - 54, 131, 135, !file.empty());
        place(Restore, width - 145, height - 58, 124, 38, !file.empty());
        int maxSearch = width - sidebar - (file.empty() ? 140 : 410);
        place(SearchText, sidebar + 28, height - 49, std::min(230, maxSearch), 21);
        place(SearchButton, sidebar + 43 + std::min(230, maxSearch), height - 54, 56, 32);
    }
    void themeChanged() override { editor.configure(*this); }
    void paint(HDC dc) override {
        fill(dc, rect(0, 73, sidebar, height - 73), pal.side);
        fill(dc, rect(sidebar, 73, 1, height - 73), pal.line);
        fill(dc, rect(0, 72, width, 1), pal.line);
        fill(dc, rect(sidebar, 143, width - sidebar, 1), pal.line);
        fill(dc, rect(sidebar, height - 72, width - sidebar, 1), pal.line);
        label(dc, L"备份当前 hosts", 22, 17, 126, 39, pal.ink, Bold);
        border(dc, Note);
        border(dc, SearchText);
        label(dc, L"备份记录", 24, 133, 120, 32, pal.sub, Bold);
        label(dc, std::to_wstring(rows.size()), sidebar - 84, 133, 60, 32, pal.sub, Small, DT_RIGHT);
        if (rows.empty()) label(dc, L"还没有备份", 12, 190, sidebar - 24, 40, pal.sub, Body, DT_CENTER);
        auto item = selected();
        wstring name = item ? (item->label.empty() ? (item->manual ? L"手动备份" : L"自动备份") : wide(item->label))
                            : L"当前 hosts";
        int available = width - sidebar - (item ? 308 : 185);
        label(dc, name + L"  ·  只读", sidebar + 20, 84, available, 26, pal.ink, Bold);
        label(dc, loaded ? wide(encoding) + L"  ·  " + readableSize(raw.size()) : L"读取失败，可重新读取",
              sidebar + 20, 111, available, 22, loaded ? pal.sub : pal.red, Small);
        if (item)
            label(dc, L"恢复范围", width - 370, height - 57, 74, 36, pal.sub, Small, DT_RIGHT);
        else
            label(dc, L"仅查看，不会写入系统文件", width - 250, height - 57, 226, 36, pal.sub, Small, DT_RIGHT);
    }
    void drawItem(const DRAWITEMSTRUCT& item) override {
        if (item.CtlID != SnapList || item.itemID >= rows.size()) return;
        auto& r = rows[item.itemID];
        auto label = r.label.empty() ? (r.manual ? L"手动备份" : L"自动备份") : wide(r.label);
        drawRow(*this, item, label, wide(r.date) + L"  ·  " + readableSize(r.size), pal.accent, false);
    }
    bool key(MSG& msg) override {
        if ((GetKeyState(VK_CONTROL) & 0x8000) && msg.wParam == 'F') {
            SetFocus(child(SearchText));
            return true;
        }
        if (GetFocus() == child(SearchText) && msg.wParam == VK_RETURN) {
            command(SearchButton, 0);
            return true;
        }
        return false;
    }
    optional<LRESULT> message(UINT msg, WPARAM, LPARAM l) override {
        if (msg == WM_CTLCOLORLISTBOX && (HWND)l == child(SnapList)) return (LRESULT)sideBrush;
        if (msg == WM_NOTIFY) {
            auto note = (SCNotification*)l;
            if (note->nmhdr.hwndFrom == editor.hwnd && note->nmhdr.code == SCN_STYLENEEDED)
                editor.styleTo(note->position);
        }
        return {};
    }
    void command(int id, int code) override {
        if (locked) return;
        if (id == SnapList && code == LBN_SELCHANGE) {
            display(ListBox_GetCurSel(child(SnapList)));
            return;
        }
        if (id == Live) {
            display(-1);
            return;
        }
        if (id == SearchButton) {
            if (!editor.search(utf8(controlText(child(SearchText))))) MessageBeep(MB_ICONINFORMATION);
            return;
        }
        if (id != Reload && id != Manual && id != CopyProfile && id != RemoveBackup && id != Restore) return;
        if (id != Reload && id != Manual && !loaded) return;
        locked = true;
        auto old = controlText(child(id));
        caption(id, L"处理中…");
        enable(id, false);
        UpdateWindow(child(id));
        auto complete = [&] {
            locked = false;
            if (hwnd) {
                caption(id, old);
                enable(id, loaded || id == Reload || id == Manual);
            }
        };
        try {
            if (id == Reload)
                reload(file);
            else if (id == Manual) {
                // 无论正在查看哪份备份，「立即备份」始终保存此刻系统里的原文件。
                auto bytes = lib.snapshot("");
                displayText(bytes);
                auto name = lib.backup(bytes, utf8(controlText(child(Note))), true);
                caption(Note, L"");
                reload(name);
            } else if (id == CopyProfile) {
                if (lib.snapshot(file) != raw) fail("内容已变化，请重新读取后再另存。");
                Profile p{randomID(), file.empty() ? "当前 hosts" : "备份配置", "blue", asProfile(raw)};
                if (editProfile(hwnd, prefs, lib, p, false)) {
                    newID = p.id;
                    finish(true);
                }
            } else if (id == RemoveBackup && !file.empty()) {
                auto entry = selected();
                if (entry && confirm(hwnd, L"永久删除这份备份？",
                                     wide(entry->date) + L"  ·  " + readableSize(entry->size) +
                                         L"\n\n删除后无法撤销。当前 hosts、配置和其他备份不受影响。",
                                     L"确认删除", true)) {
                    lib.removeBackup(file, sha256(raw));
                    reload("", true);
                }
            } else if (id == Restore && !file.empty()) {
                Action action = ComboBox_GetCurSel(child(Scope)) == 0 ? Action::FullRestore : Action::ManagedRestore;
                auto plan = lib.preview({action, "", file, sha256(raw)}, sha256(lib.snapshot("")));
                if (showPreview(hwnd, prefs, lib, plan, action, "")) {
                    reload("");
                }
            }
        } catch (...) {
            complete();
            throw;
        }
        complete();
    }
};
} // namespace

bool editProfile(HWND parent, Settings& settings, Library& lib, Profile& profile, bool rename) {
    ProfileForm form(settings, lib, profile, rename);
    return form.modal(parent, rename ? L"名称与颜色" : L"新增配置", 420, 270);
}

bool showPreview(HWND parent, Settings& settings, const Library& lib, const Change& plan, Action action,
                 const string& title) {
    Preview view(settings, lib, plan, action, title);
    auto name = action == Action::Common        ? L"预览公共规则"
                : action == Action::Disable     ? L"预览停用与还原"
                : action == Action::Environment ? L"预览整份替换"
                                                : L"预览恢复";
    return view.modal(parent, name, 980, 655, 700, 430);
}

string showBackups(HWND parent, Settings& settings, Library& lib, bool history) {
    Snapshots view(settings, lib, history);
    view.modal(parent, L"当前 hosts 与备份", 1100, 700, 820, 480);
    return view.newID;
}
} // namespace dock
