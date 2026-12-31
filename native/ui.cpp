#include "ui.hpp"
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <stdexcept>
#include <cmath>

namespace dock {
HINSTANCE instance{};
HICON appIcon{}, trayIcon{};
const wchar_t mainClass[] = L"HostsDock.Native.Main";
const wchar_t dialogClass[] = L"HostsDock.Native.Panel";

namespace {
constexpr auto hoverProp = L"HostsDock.Button.Hover";
LRESULT CALLBACK trackButton(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (msg == WM_MOUSEMOVE && !GetPropW(h, hoverProp)) {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, h, 0};
        TrackMouseEvent(&tracking);
        SetPropW(h, hoverProp, HANDLE(1));
        InvalidateRect(h, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
        RemovePropW(h, hoverProp);
        if (msg == WM_MOUSELEAVE) InvalidateRect(h, nullptr, FALSE);
    } else if (msg == WM_SETCURSOR && IsWindowEnabled(h)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    }
    return DefSubclassProc(h, msg, w, l);
}

Palette palette(const string& mode) {
    DWORD light = 1, size = sizeof(light);
    if (mode == "system")
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    if (mode == "dark" || (mode == "system" && !light)) {
        return {true,
                RGB(25, 30, 41),
                RGB(31, 38, 52),
                RGB(231, 238, 252),
                RGB(164, 181, 205),
                RGB(55, 65, 85),
                RGB(43, 54, 74),
                RGB(38, 61, 103),
                RGB(134, 175, 255),
                RGB(83, 210, 164),
                RGB(255, 131, 135),
                RGB(100, 201, 154),
                RGB(183, 160, 255),
                RGB(33, 44, 62),
                RGB(26, 59, 52),
                RGB(74, 39, 48)};
    }
    return {false,
            RGB(255, 255, 255),
            RGB(245, 248, 253),
            RGB(25, 37, 65),
            RGB(86, 103, 135),
            RGB(220, 228, 242),
            RGB(233, 239, 249),
            RGB(226, 236, 255),
            RGB(35, 84, 221),
            RGB(4, 139, 97),
            RGB(191, 48, 65),
            RGB(0, 126, 88),
            RGB(99, 64, 218),
            RGB(242, 246, 255),
            RGB(226, 249, 237),
            RGB(255, 234, 237)};
}

COLORREF mix(COLORREF a, COLORREF b, int percent) {
    auto blend = [percent](int x, int y) { return (x * (100 - percent) + y * percent) / 100; };
    return RGB(blend(GetRValue(a), GetRValue(b)), blend(GetGValue(a), GetGValue(b)),
               blend(GetBValue(a), GetBValue(b)));
}

void drawText(HDC dc, const wstring& str, RECT r, HFONT font, COLORREF color, UINT align) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, str.c_str(), int(str.size()), &r,
              DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align);
    SelectObject(dc, old);
}
} // namespace

wstring controlText(HWND widget) {
    wstring result(GetWindowTextLengthW(widget) + 1, L'\0');
    auto n = GetWindowTextW(widget, result.data(), int(result.size()));
    result.resize(n);
    return result;
}

void setText(HWND widget, const wstring& value) {
    if (controlText(widget) != value) SetWindowTextW(widget, value.c_str());
}

wstring readableSize(uint64_t n) {
    wchar_t buffer[48]{};
    if (n < 1024) return std::to_wstring(n) + L" B";
    if (n < 1048576)
        swprintf(buffer, 48, L"%.1f KB", n / 1024.0);
    else
        swprintf(buffer, 48, L"%.1f MB", n / 1048576.0);
    return buffer;
}

void fill(HDC dc, RECT r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

void rounded(HDC dc, RECT r, int radius, COLORREF color, COLORREF edge) {
    auto oldB = SelectObject(dc, GetStockObject(DC_BRUSH));
    auto oldP = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, edge);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, 2 * radius, 2 * radius);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
}

void alert(HWND owner, const string& message) {
    MessageBoxW(owner, wide(message).c_str(), L"HostsDock", MB_ICONWARNING | MB_OK);
}

bool confirm(HWND owner, const wstring& title, const wstring& detail, const wstring& accept, bool danger) {
    TASKDIALOG_BUTTON options[] = {{IDYES, accept.c_str()}, {IDCANCEL, L"取消"}};
    TASKDIALOGCONFIG cfg{sizeof(cfg)};
    cfg.hwndParent = owner;
    cfg.pszWindowTitle = L"HostsDock";
    cfg.pszMainInstruction = title.c_str();
    cfg.pszContent = detail.c_str();
    cfg.pszMainIcon = danger ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    cfg.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    cfg.pButtons = options;
    cfg.cButtons = 2;
    cfg.nDefaultButton = IDCANCEL;
    int result = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&cfg, &result, nullptr, nullptr))) {
        return MessageBoxW(owner, detail.c_str(), title.c_str(), MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONWARNING) ==
               IDOK;
    }
    return result == IDYES;
}

optional<wstring> pickFile(HWND owner, bool save, const wstring& defaultName) {
    vector<wchar_t> buffer(32768, 0);
    if (save) {
        wstring safe = defaultName;
        for (auto& c : safe)
            if (wcschr(L"<>:\"/\\|?*", c)) c = '_';
        safe += L".txt";
        std::copy_n(safe.begin(), std::min(safe.size(), buffer.size() - 1), buffer.begin());
    }
    OPENFILENAMEW dlg{sizeof(dlg)};
    dlg.hwndOwner = owner;
    dlg.lpstrFile = buffer.data();
    dlg.nMaxFile = DWORD(buffer.size());
    dlg.lpstrTitle = save ? L"导出配置" : L"从文件导入";
    dlg.lpstrFilter = save ? L"文本文件\0*.txt\0所有文件\0*.*\0" : L"所有文件\0*.*\0文本文件\0*.txt\0";
    dlg.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_DONTADDTORECENT |
                (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (save) dlg.lpstrDefExt = L"txt";
    if (save ? GetSaveFileNameW(&dlg) : GetOpenFileNameW(&dlg)) return wstring(buffer.data());
    if (CommDlgExtendedError()) fail("无法打开文件选择窗口。");
    return {};
}

void setupClasses() {
    INITCOMMONCONTROLSEX common{sizeof(common),
                                ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_HOTKEY_CLASS | ICC_PROGRESS_CLASS};
    if (!InitCommonControlsEx(&common) || !Scintilla_RegisterClasses(instance)) fail("无法初始化原生编辑器。");
    appIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR);
    if (FAILED(LoadIconMetric(instance, MAKEINTRESOURCEW(101), LIM_SMALL, &trayIcon))) trayIcon = appIcon;
    for (auto name : {mainClass, dialogClass}) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = instance;
        wc.lpfnWndProc = Window::dispatch;
        wc.lpszClassName = name;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = appIcon;
        wc.hIconSm = trayIcon;
        if (!RegisterClassExW(&wc)) fileError("无法注册窗口");
    }
}

void Window::releaseTheme() {
    for (auto& font : fonts) {
        if (font) DeleteObject(font);
        font = nullptr;
    }
    if (bgBrush) DeleteObject(bgBrush);
    if (sideBrush) DeleteObject(sideBrush);
    bgBrush = sideBrush = nullptr;
}

Window::~Window() {
    releaseTheme();
}

void Window::refreshTheme() {
    const auto oldBg = bgBrush, oldSide = sideBrush;
    pal = palette(prefs.theme);
    BOOL dark = pal.dark;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    bgBrush = CreateSolidBrush(pal.bg);
    sideBrush = CreateSolidBrush(pal.side);
    if (oldBg) DeleteObject(oldBg);
    if (oldSide) DeleteObject(oldSide);
    constexpr int sizes[] = {14, 12, 14, 21, 18, 17, 14};
    HFONT old[FontCount]{};
    for (int i = 0; i < FontCount; ++i) {
        old[i] = fonts[i];
        fonts[i] =
            CreateFontW(-px(sizes[i]), 0, 0, 0, (i >= Bold && i <= Brand) ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE,
                        FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH, i >= Symbol ? L"Segoe MDL2 Assets" : L"Microsoft YaHei UI");
    }
    for (HWND item = GetWindow(hwnd, GW_CHILD); item; item = GetWindow(item, GW_HWNDNEXT)) {
        wchar_t cls[80]{};
        GetClassNameW(item, cls, 80);
        if (wcscmp(cls, L"Scintilla") != 0) SendMessageW(item, WM_SETFONT, (WPARAM)fonts[Body], FALSE);
        if (_wcsicmp(cls, L"ListBox") == 0 || _wcsicmp(cls, L"ComboBox") == 0)
            SetWindowTheme(item, pal.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        if (_wcsicmp(cls, L"ComboBox") == 0) {
            SendMessageW(item, CB_SETITEMHEIGHT, (WPARAM)-1, px(25));
            SendMessageW(item, CB_SETITEMHEIGHT, 0, px(27));
        }
    }
    for (auto font : old)
        if (font) DeleteObject(font);
    if (ready) {
        themeChanged();
        layout();
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}

HWND Window::add(int id, const wchar_t* cls, const wstring& text, DWORD style, DWORD ex) {
    auto h = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 1, 1, hwnd,
                             (HMENU)(INT_PTR)id, instance, nullptr);
    if (!h) fileError("无法创建界面控件");
    if (wcscmp(cls, L"Scintilla") != 0) SendMessageW(h, WM_SETFONT, (WPARAM)fonts[Body], FALSE);
    return h;
}

HWND Window::button(int id, const wstring& text, Tone t, wchar_t glyph) {
    buttons[id] = {t, glyph};
    auto b = add(id, L"BUTTON", text, BS_OWNERDRAW | BS_NOTIFY);
    SetWindowSubclass(b, trackButton, 1, 0);
    return b;
}

HWND Window::entry(int id, const wchar_t* hint, int limit) {
    auto e = add(id, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(e, EM_SETCUEBANNER, TRUE, (LPARAM)hint);
    SendMessageW(e, EM_SETLIMITTEXT, limit, 0);
    return e;
}

HWND Window::combo(int id) {
    auto h = add(id, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | CBS_NOINTEGRALHEIGHT);
    SetWindowTheme(h, pal.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    SendMessageW(h, CB_SETITEMHEIGHT, (WPARAM)-1, px(25));
    SendMessageW(h, CB_SETITEMHEIGHT, 0, px(27));
    return h;
}

void Window::place(int id, int x, int y, int w, int h, bool visible) {
    auto item = child(id);
    auto r = rect(x, y, w, h);
    if (!item) return;
    if (!visible) {
        if (GetWindowLongPtrW(item, GWL_STYLE) & WS_VISIBLE) ShowWindow(item, SW_HIDE);
        return;
    }
    SetWindowPos(item, nullptr, r.left, r.top, std::max(1L, r.right - r.left), std::max(1L, r.bottom - r.top),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Window::enable(int id, bool value) {
    HWND h = child(id);
    if (bool(IsWindowEnabled(h)) != value) {
        EnableWindow(h, value);
        InvalidateRect(h, nullptr, FALSE);
    }
}

void Window::tone(int id, Tone t) {
    if (buttons.at(id).tone != t) {
        buttons.at(id).tone = t;
        InvalidateRect(child(id), nullptr, FALSE);
    }
}

void Window::caption(int id, const wstring& value) {
    setText(child(id), value);
}

void Window::label(HDC dc, const wstring& value, int x, int y, int w, int h, COLORREF color, TextSize font,
                   UINT align) const {
    drawText(dc, value, rect(x, y, w, h), fonts[font], color, align);
}

void Window::border(HDC dc, int id, bool focus) const {
    auto item = child(id);
    if (!(GetWindowLongW(item, GWL_STYLE) & WS_VISIBLE)) return;
    RECT r{};
    GetWindowRect(item, &r);
    MapWindowPoints(nullptr, hwnd, (POINT*)&r, 2);
    InflateRect(&r, px(9), px(6));
    rounded(dc, r, px(7), pal.bg, focus && GetFocus() == item ? pal.accent : pal.line);
}

void Window::drawButton(const DRAWITEMSTRUCT& info) {
    auto h = info.hwndItem;
    const auto& b = buttons.at(int(info.CtlID));
    auto r = info.rcItem;
    auto dc = info.hDC;
    bool hover = GetPropW(h, hoverProp), disabled = info.itemState & ODS_DISABLED;
    bool down = info.itemState & ODS_SELECTED, left = b.tone == Tone::Side;
    COLORREF outer = left ? pal.side : pal.bg, background = outer, edge = outer, ink = left ? pal.sub : pal.ink;
    bool strong = b.tone == Tone::Primary || b.tone == Tone::Danger;
    if (strong) {
        edge = background = b.tone == Tone::Primary ? RGB(36, 87, 226) : RGB(196, 51, 67);
        ink = RGB(255, 255, 255);
    } else if (b.tone == Tone::Border)
        edge = pal.line;
    else if (b.tone == Tone::Selected) {
        edge = background = pal.selected;
        ink = pal.accent;
    } else if (b.tone == Tone::Warn)
        ink = pal.red;
    if ((hover || down) && !disabled) {
        background = strong ? mix(background, down ? RGB(0, 0, 0) : RGB(255, 255, 255), down ? 18 : 9) : pal.hover;
        if (!strong && b.tone != Tone::Warn) ink = pal.accent;
        if (b.tone != Tone::Border) edge = background;
    }
    if (disabled) {
        ink = mix(ink, outer, 53);
        if (strong) edge = background = mix(background, outer, 58);
    }
    if ((info.itemState & ODS_FOCUS) && !(info.itemState & ODS_NOFOCUSRECT)) edge = pal.accent;
    fill(dc, r, outer);
    rounded(dc, r, px(7), background, edge);
    auto txt = controlText(h);
    HFONT f = fonts[strong ? Bold : Body];
    int sz = px(18);
    if (b.glyph) {
        SIZE ext{};
        auto prev = SelectObject(dc, f);
        GetTextExtentPoint32W(dc, txt.c_str(), int(txt.size()), &ext);
        SelectObject(dc, prev);
        const int gap = txt.empty() ? 0 : px(7);
        auto x = left ? px(12) : std::max(px(1), int((r.right - sz - gap - ext.cx) / 2));
        RECT iconRect{x, r.top, x + sz, r.bottom};
        drawText(dc, wstring(1, b.glyph), iconRect, fonts[txt.empty() ? Symbol : IconSmall], ink, DT_CENTER);
        r.left = x + sz + gap;
    }
    if (!txt.empty()) drawText(dc, txt, r, f, ink, (left || b.glyph) ? DT_LEFT : DT_CENTER);
}

void Window::measure() {
    RECT r{};
    GetClientRect(hwnd, &r);
    width = dip(r.right);
    height = dip(r.bottom);
}

void Window::arrange() {
    if (!hwnd || !ready || IsIconic(hwnd)) return;
    // 小屏幕或高缩放时优先保留操作区，窗口放大后再恢复用户设定的缩放。
    RECT client{};
    GetClientRect(hwnd, &client);
    auto fit = [this](int pixels, int units) {
        return int((int64_t(pixels) * 9600) / (int64_t(dpi) * std::max(units, 1)));
    };
    int next = std::max(30, std::min({prefs.scale, fit(client.right, minW), fit(client.bottom, minH)}));
    bool resize = next != scale;
    scale = next;
    measure();
    if (resize)
        refreshTheme();
    else
        layout();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void Window::create(HWND owner, const wstring& title, int w, int h, int minWidth, int minHeight) {
    parent = owner;
    mainWindow = !owner;
    minW = minWidth ? minWidth : w;
    minH = minHeight ? minHeight : h;
    auto style = DWORD(WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN);
    if (minWidth) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    if (!owner) style |= WS_MINIMIZEBOX;
    dpi = owner ? int(GetDpiForWindow(owner)) : int(GetDpiForSystem());
    scale = prefs.scale;
    RECT area{};
    bool restore = mainWindow && prefs.bounds.right > prefs.bounds.left && prefs.bounds.bottom > prefs.bounds.top &&
                   MonitorFromRect(&prefs.bounds, MONITOR_DEFAULTTONULL);
    HMONITOR monitor = restore ? MonitorFromRect(&prefs.bounds, MONITOR_DEFAULTTONEAREST)
                               : MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    area = mi.rcWork;
    RECT frame = rect(0, 0, w, h);
    AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi);
    LONG widePx = std::min<LONG>(area.right - area.left,
                                 restore ? prefs.bounds.right - prefs.bounds.left : frame.right - frame.left);
    LONG highPx = std::min<LONG>(area.bottom - area.top,
                                 restore ? prefs.bounds.bottom - prefs.bounds.top : frame.bottom - frame.top);
    RECT center = area;
    if (owner) GetWindowRect(owner, &center);
    auto x = std::clamp(restore ? prefs.bounds.left : (center.left + center.right - widePx) / 2, area.left,
                        area.right - widePx);
    auto y = std::clamp(restore ? prefs.bounds.top : (center.top + center.bottom - highPx) / 2, area.top,
                        area.bottom - highPx);
    if (!CreateWindowExW(owner ? WS_EX_DLGMODALFRAME : 0, mainWindow ? mainClass : dialogClass, title.c_str(), style,
                         x, y, widePx, highPx, owner, nullptr, instance, this))
        fail("无法建立窗口。");
}

bool Window::modal(HWND owner, const wstring& title, int w, int h, int minWidth, int minHeight) {
    create(owner, title, w, h, minWidth, minHeight);
    EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    auto first = GetNextDlgTabItem(hwnd, nullptr, FALSE);
    if (first) SetFocus(first);
    MSG msg{};
    while (hwnd) {
        auto state = GetMessageW(&msg, nullptr, 0, 0);
        if (state <= 0) {
            PostQuitMessage(int(msg.wParam));
            break;
        }
        try {
            if (msg.message == WM_KEYDOWN && (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
                if (key(msg)) continue;
                if (msg.wParam == VK_ESCAPE) {
                    onClose();
                    continue;
                }
                if (msg.wParam == VK_TAB && IsDialogMessageW(hwnd, &msg)) continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } catch (const std::exception& e) {
            alert(hwnd, e.what());
        }
    }
    if (hwnd) finish(false);
    if (IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    return accepted;
}

void Window::finish(bool success) {
    accepted = success;
    if (parent) EnableWindow(parent, TRUE);
    if (hwnd) DestroyWindow(hwnd);
}

LRESULT CALLBACK Window::dispatch(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto ui = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        ui = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ui));
        ui->hwnd = h;
    }
    if (!ui) return DefWindowProcW(h, msg, w, l);
    try {
        if (msg == WM_CREATE) {
            ui->dpi = int(GetDpiForWindow(h));
            ui->measure();
            ui->refreshTheme();
            ui->init();
            ui->ready = true;
            ui->arrange();
            return 0;
        }
        if (msg == WM_NCDESTROY) {
            ui->ready = false;
            ui->hwnd = nullptr;
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, w, l);
        }
        if (ui->ready) {
            auto custom = ui->message(msg, w, l);
            if (custom) return *custom;
        }
        switch (msg) {
        case WM_CLOSE:
            ui->onClose();
            return 0;
        case WM_SIZE:
            if (w != SIZE_MINIMIZED) ui->arrange();
            return 0;
        case WM_GETMINMAXINFO: {
            auto size = reinterpret_cast<MINMAXINFO*>(l);
            MONITORINFO mi{sizeof(mi)};
            GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
            RECT frame{0, 0, MulDiv(ui->minW, ui->dpi, 96), MulDiv(ui->minH, ui->dpi, 96)};
            AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongW(h, GWL_STYLE)), FALSE, 0, ui->dpi);
            size->ptMinTrackSize = {std::min(frame.right - frame.left, mi.rcWork.right - mi.rcWork.left),
                                    std::min(frame.bottom - frame.top, mi.rcWork.bottom - mi.rcWork.top)};
            return 0;
        }
        case WM_DPICHANGED: {
            ui->dpi = LOWORD(w);
            auto r = reinterpret_cast<RECT*>(l);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            if (ui->ready) ui->refreshTheme();
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (ui->ready && ui->prefs.theme == "system") ui->refreshTheme();
            break;
        case WM_COMMAND:
            if (ui->ready) {
                if (ui->buttons.contains(LOWORD(w)) && HIWORD(w) != BN_CLICKED) return 0;
                if (HIWORD(w) == EN_SETFOCUS || HIWORD(w) == EN_KILLFOCUS) InvalidateRect(h, nullptr, FALSE);
                ui->command(LOWORD(w), HIWORD(w));
            }
            return 0;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)w;
            SetTextColor(dc, ui->pal.ink);
            SetBkColor(dc, ui->pal.bg);
            return (LRESULT)ui->bgBrush;
        }
        case WM_DRAWITEM: {
            auto info = reinterpret_cast<DRAWITEMSTRUCT*>(l);
            if (info->CtlType == ODT_BUTTON && ui->buttons.contains(info->CtlID))
                ui->drawButton(*info);
            else if (ui->ready)
                ui->drawItem(*info);
            return TRUE;
        }
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto target = BeginPaint(h, &ps);
            auto r = ps.rcPaint;
            auto cx = r.right - r.left, cy = r.bottom - r.top;
            if (cx > 0 && cy > 0 && ui->ready) {
                auto dc = CreateCompatibleDC(target);
                auto bitmap = CreateCompatibleBitmap(target, cx, cy);
                auto previous = SelectObject(dc, bitmap);
                SetViewportOrgEx(dc, -r.left, -r.top, nullptr);
                fill(dc, r, ui->pal.bg);
                ui->paint(dc);
                BitBlt(target, r.left, r.top, cx, cy, dc, r.left, r.top, SRCCOPY);
                SelectObject(dc, previous);
                DeleteObject(bitmap);
                DeleteDC(dc);
            }
            EndPaint(h, &ps);
            return 0;
        }
        }
    } catch (const std::exception& e) {
        alert(h, e.what());
        return msg == WM_CREATE ? -1 : 0;
    }
    return DefWindowProcW(h, msg, w, l);
}
} // namespace dock
