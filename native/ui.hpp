#pragma once

#include "files.hpp"
#include <commctrl.h>
#include <Scintilla.h>
#include <functional>
#include <map>
#include <memory>

#ifndef DOCK_VERSION
#define DOCK_VERSION "v0.0.0"
#endif

namespace dock {
constexpr string_view version = DOCK_VERSION;
struct Settings {
    string font = "Consolas", theme = "system";
    int size = 15, lineHeight = 165, scale = 100;
    bool wrap = false, numbers = true, tray = true, checkOnStartup = false;
    WORD hotkey = 0;
    RECT bounds{};
    void load(const wstring& folder);
    void save(const wstring& folder) const;
};

struct Palette {
    bool dark;
    COLORREF bg, side, ink, sub, line, hover, selected, accent, green, red, comment, ip, activeLine;
    COLORREF addBg, removeBg;
};
enum class Tone { Plain, Border, Primary, Danger, Selected, Side, Warn };
struct Button {
    Tone tone;
    wchar_t glyph;
};
enum TextSize { Body, Small, Bold, Heading, Brand, Symbol, IconSmall, FontCount };
extern HINSTANCE instance;
extern HICON appIcon;
extern HICON trayIcon;
extern const wchar_t mainClass[];
extern const wchar_t dialogClass[];

wstring controlText(HWND widget);
wstring readableSize(uint64_t n);
void setText(HWND widget, const wstring& value);
void fill(HDC dc, RECT r, COLORREF color);
void rounded(HDC dc, RECT r, int radius, COLORREF color, COLORREF edge);
void alert(HWND owner, const string& message);
bool confirm(HWND owner, const wstring& title, const wstring& detail, const wstring& accept, bool danger = false);
optional<wstring> pickFile(HWND owner, bool save, const wstring& defaultName = {});
void setupClasses();

class Window {
public:
    explicit Window(Settings& settings) : prefs(settings) {}
    virtual ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Settings& prefs;
    HWND hwnd{}, parent{};
    Palette pal{};
    int width = 0, height = 0, dpi = 96, scale = 100, minW = 0, minH = 0;
    bool accepted = false;
    HFONT fonts[FontCount]{};
    HBRUSH bgBrush{}, sideBrush{};
    std::map<int, Button> buttons;
    int px(int n) const { return MulDiv(n, dpi * scale, 9600); }
    int dip(int n) const { return MulDiv(n, 9600, dpi * scale); }
    RECT rect(int x, int y, int w, int h) const { return {px(x), px(y), px(x + w), px(y + h)}; }
    HWND child(int id) const { return GetDlgItem(hwnd, id); }
    void create(HWND owner, const wstring& title, int w, int h, int minWidth = 0, int minHeight = 0);
    bool modal(HWND owner, const wstring& title, int w, int h, int minWidth = 0, int minHeight = 0);
    void finish(bool success);
    HWND add(int id, const wchar_t* cls, const wstring& text, DWORD style = 0, DWORD ex = 0);
    HWND button(int id, const wstring& text, Tone tone = Tone::Plain, wchar_t glyph = 0);
    HWND entry(int id, const wchar_t* hint, int limit = 100);
    HWND combo(int id);
    void place(int id, int x, int y, int w, int h, bool visible = true);
    void enable(int id, bool value);
    void tone(int id, Tone tone);
    void caption(int id, const wstring& value);
    void label(HDC dc, const wstring& value, int x, int y, int w, int h, COLORREF color, TextSize font = Body,
               UINT align = DT_LEFT) const;
    void border(HDC dc, int id, bool focus = true) const;
    void refreshTheme();
    void arrange();

    virtual void init() = 0;
    virtual void layout() = 0;
    virtual void paint(HDC dc) = 0;
    virtual void command(int id, int code) = 0;
    virtual bool key(MSG& msg) {
        (void)msg;
        return false;
    }
    virtual void onClose() { finish(false); }
    virtual void drawItem(const DRAWITEMSTRUCT&) {}
    virtual void themeChanged() {}
    virtual std::optional<LRESULT> message(UINT, WPARAM, LPARAM) { return {}; }
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);

private:
    void drawButton(const DRAWITEMSTRUCT&);
    void releaseTheme();
    void measure();
    bool ready = false, mainWindow = false;
};

class Editor {
public:
    HWND hwnd{};
    bool diff = false, loading = false, readonly = false;
    void create(Window& ui, int id, bool readOnly = false);
    LRESULT send(UINT code, WPARAM first = 0, LPARAM second = 0) const {
        return SendMessageW(hwnd, code, first, second);
    }
    void configure(Window& ui);
    void set(const string& text, bool differences = false);
    string text() const;
    void styleTo(Sci_Position position);
    void comment();
    bool search(const string& needle, bool backwards = false);
    int replace(const string& needle, const string& replacement, bool all);
    int line() const { return int(send(SCI_LINEFROMPOSITION, send(SCI_GETCURRENTPOS))); }
    void margin();
};
string differences(const string& before, const string& after);
} // namespace dock
