#include "ui.hpp"
#include <algorithm>

namespace dock {
namespace {
enum Styles { Address = 1, Comment, Added, Removed, HeadingLine };
}

void Editor::create(Window& ui, int id, bool readOnly) {
    readonly = readOnly;
    hwnd = ui.add(id, L"Scintilla", L"", WS_CLIPCHILDREN | WS_VSCROLL | WS_HSCROLL);
    send(SCI_SETCODEPAGE, SC_CP_UTF8);
    send(SCI_SETEOLMODE, SC_EOL_LF);
    send(SCI_SETMODEVENTMASK, SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT);
    send(SCI_SETTABWIDTH, 4);
    send(SCI_SETMARGINWIDTHN, 1, 0);
    send(SCI_SETFONTQUALITY, SC_EFF_QUALITY_LCD_OPTIMIZED);
    send(SCI_SETSCROLLWIDTH, 1);
    send(SCI_SETSCROLLWIDTHTRACKING, 1);
    send(SCI_SETENDATLASTLINE, 1);
    send(SCI_SETREADONLY, readonly);
    configure(ui);
}

void Editor::margin() {
    if (!send(SCI_GETMARGINWIDTHN, 0)) return;
    auto digits = std::max<size_t>(3, std::to_string(send(SCI_GETLINECOUNT)).size());
    auto pixels = send(SCI_TEXTWIDTH, STYLE_LINENUMBER, (LPARAM)string(digits + 2, '9').c_str());
    if (pixels != send(SCI_GETMARGINWIDTHN, 0)) send(SCI_SETMARGINWIDTHN, 0, pixels);
}

void Editor::configure(Window& ui) {
    const auto& p = ui.prefs;
    const auto& c = ui.pal;
    // Scintilla 的字号单位是百分之一磅。配置沿用原版的逻辑像素值。
    send(SCI_STYLESETFONT, STYLE_DEFAULT, (LPARAM)p.font.c_str());
    send(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, MulDiv(p.size * 75, ui.scale, 100));
    send(SCI_STYLESETFORE, STYLE_DEFAULT, c.ink);
    send(SCI_STYLESETBACK, STYLE_DEFAULT, c.bg);
    send(SCI_STYLECLEARALL);
    send(SCI_STYLESETFORE, Address, c.ip);
    send(SCI_STYLESETFORE, Comment, c.comment);
    send(SCI_STYLESETFORE, Added, c.green);
    send(SCI_STYLESETBACK, Added, c.addBg);
    send(SCI_STYLESETEOLFILLED, Added, 1);
    send(SCI_STYLESETFORE, Removed, c.red);
    send(SCI_STYLESETBACK, Removed, c.removeBg);
    send(SCI_STYLESETEOLFILLED, Removed, 1);
    send(SCI_STYLESETFORE, HeadingLine, c.sub);
    send(SCI_STYLESETFORE, STYLE_LINENUMBER, c.sub);
    send(SCI_STYLESETBACK, STYLE_LINENUMBER, c.side);
    send(SCI_STYLESETSIZEFRACTIONAL, STYLE_LINENUMBER, MulDiv((p.size - 2) * 75, ui.scale, 100));
    send(SCI_SETCARETFORE, c.accent);
    send(SCI_SETCARETWIDTH, ui.px(2));
    send(SCI_SETCARETLINEVISIBLE, !readonly);
    send(SCI_SETCARETLINEBACK, c.activeLine);
    send(SCI_SETSELBACK, TRUE, c.dark ? RGB(45, 74, 135) : RGB(199, 220, 255));
    send(SCI_SETMARGINLEFT, 0, ui.px(16));
    send(SCI_SETMARGINRIGHT, 0, ui.px(14));
    send(SCI_SETMARGINWIDTHN, 0, (p.numbers && !diff) ? 1 : 0);
    send(SCI_SETEXTRAASCENT, 0);
    send(SCI_SETEXTRADESCENT, 0);
    int extra = std::max(0, ui.px(p.size * p.lineHeight / 100) - int(send(SCI_TEXTHEIGHT, 0)));
    send(SCI_SETEXTRAASCENT, extra / 2);
    send(SCI_SETEXTRADESCENT, extra - extra / 2);
    send(SCI_SETWRAPMODE, p.wrap ? SC_WRAP_WORD : SC_WRAP_NONE);
    send(SCI_SETHSCROLLBAR, !p.wrap);
    margin();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void Editor::set(const string& value, bool differences) {
    loading = true;
    diff = differences;
    send(SCI_SETREADONLY, FALSE);
    send(SCI_SETUNDOCOLLECTION, FALSE);
    send(SCI_SETTEXT, 0, (LPARAM)value.c_str());
    send(SCI_EMPTYUNDOBUFFER);
    send(SCI_SETUNDOCOLLECTION, !readonly);
    send(SCI_SETSAVEPOINT);
    send(SCI_SETREADONLY, readonly);
    send(SCI_GOTOPOS, 0);
    send(SCI_SETXOFFSET, 0);
    send(SCI_SETFIRSTVISIBLELINE, 0);
    loading = false;
    margin();
    styleTo(std::min<LRESULT>(send(SCI_GETLENGTH), 8192));
}

string Editor::text() const {
    string s(size_t(send(SCI_GETLENGTH)) + 1, 0);
    send(SCI_GETTEXT, s.size(), (LPARAM)s.data());
    s.pop_back();
    return s;
}

void Editor::styleTo(Sci_Position position) {
    if (loading || position <= 0) return;
    auto start = send(SCI_POSITIONFROMLINE, send(SCI_LINEFROMPOSITION, send(SCI_GETENDSTYLED)));
    auto last = send(SCI_LINEFROMPOSITION, position);
    auto end = send(SCI_POSITIONFROMLINE, last + 1);
    if (end < 0) end = send(SCI_GETLENGTH);
    if (start < 0 || end <= start) return;
    // 只对失效的可见行标色，大文件不在每次输入时重新扫描全文。
    string bytes(size_t(end - start) + 1, 0);
    Sci_TextRangeFull range{{start, end}, bytes.data()};
    send(SCI_GETTEXTRANGEFULL, 0, (LPARAM)&range);
    bytes.pop_back();
    string styles(bytes.size(), 0);
    for (size_t offset = 0; offset < bytes.size();) {
        auto next = bytes.find('\n', offset);
        if (next == bytes.npos) next = bytes.size();
        if (diff) {
            if (bytes[offset] == '+' || bytes[offset] == '-' || bytes[offset] == '@')
                std::fill(styles.begin() + offset, styles.begin() + next,
                          bytes[offset] == '+'   ? Added
                          : bytes[offset] == '-' ? Removed
                                                 : HeadingLine);
        } else {
            auto i = offset;
            while (i < next && (bytes[i] == ' ' || bytes[i] == '\t')) ++i;
            for (; i < next && bytes[i] != ' ' && bytes[i] != '\t' && bytes[i] != '#'; ++i) styles[i] = Address;
            while (i < next && bytes[i] != '#') ++i;
            if (i < next) std::fill(styles.begin() + i, styles.begin() + next, Comment);
        }
        offset = next + 1;
    }
    send(SCI_STARTSTYLING, start);
    send(SCI_SETSTYLINGEX, styles.size(), (LPARAM)styles.data());
}

void Editor::comment() {
    if (readonly) return;
    auto a = send(SCI_GETSELECTIONSTART), b = send(SCI_GETSELECTIONEND);
    int first = int(send(SCI_LINEFROMPOSITION, a)), last = int(send(SCI_LINEFROMPOSITION, b));
    if (first < last && b == send(SCI_POSITIONFROMLINE, last)) --last;
    auto from = send(SCI_POSITIONFROMLINE, first);
    auto until = send(SCI_GETLINEENDPOSITION, last);
    auto segment = text().substr(from, until - from);
    bool unmark = true;
    vector<size_t> starts;
    for (size_t i = 0; i <= segment.size();) {
        auto e = segment.find('\n', i);
        if (e == segment.npos) e = segment.size();
        while (i < e && (segment[i] == ' ' || segment[i] == '\t')) ++i;
        if (i < e || first == last) {
            starts.push_back(i);
            if (i == e || segment[i] != '#') unmark = false;
        }
        i = e + 1;
    }
    if (starts.empty()) return;
    string result;
    size_t cursor = 0;
    for (auto pos : starts) {
        result.append(segment, cursor, pos - cursor);
        cursor = pos;
        if (unmark) {
            ++cursor;
            if (cursor < segment.size() && segment[cursor] == ' ') ++cursor;
        } else
            result += "# ";
    }
    result.append(segment, cursor);
    send(SCI_BEGINUNDOACTION);
    send(SCI_SETTARGETRANGE, from, until);
    send(SCI_REPLACETARGET, result.size(), (LPARAM)result.data());
    send(SCI_SETSEL, from, from + result.size());
    send(SCI_ENDUNDOACTION);
}

bool Editor::search(const string& needle, bool backwards) {
    if (needle.empty()) return false;
    auto len = send(SCI_GETLENGTH);
    auto pos = send(backwards ? SCI_GETSELECTIONSTART : SCI_GETSELECTIONEND);
    send(SCI_SETSEARCHFLAGS, 0);
    for (int i = 0; i < 2; ++i) {
        send(SCI_SETTARGETRANGE, i ? (backwards ? len : 0) : pos, i ? pos : (backwards ? 0 : len));
        if (send(SCI_SEARCHINTARGET, needle.size(), (LPARAM)needle.data()) >= 0) {
            send(SCI_SETSEL, send(SCI_GETTARGETSTART), send(SCI_GETTARGETEND));
            send(SCI_SCROLLCARET);
            return true;
        }
    }
    return false;
}

int Editor::replace(const string& needle, const string& replacement, bool all) {
    if (readonly || needle.empty()) return 0;
    auto from = all ? 0 : send(SCI_GETSELECTIONSTART);
    auto len = send(SCI_GETLENGTH);
    int n = 0;
    // 先算出整次替换的结果，超出上限时不保留半次修改。
    auto input = text();
    string output;
    size_t cursor = 0;
    send(SCI_SETSEARCHFLAGS, 0);
    while (from <= len) {
        send(SCI_SETTARGETRANGE, from, len);
        if (send(SCI_SEARCHINTARGET, needle.size(), (LPARAM)needle.data()) < 0) break;
        auto pos = send(SCI_GETTARGETSTART);
        auto size = send(SCI_GETTARGETEND) - pos;
        if (size <= 0) break;
        output.append(input, cursor, size_t(pos) - cursor);
        output += replacement;
        if (output.size() > maxRules) fail("替换结果超过单个配置的大小限制。");
        cursor = size_t(pos + size);
        ++n;
        from = pos + size;
        if (!all) break;
    }
    if (!n) return 0;
    auto caret = output.size();
    output.append(input, cursor);
    if (output.size() > maxRules) fail("替换结果超过单个配置的大小限制。");
    send(SCI_BEGINUNDOACTION);
    send(SCI_SETTARGETRANGE, 0, len);
    send(SCI_REPLACETARGET, output.size(), (LPARAM)output.data());
    send(SCI_SETSEL, caret, caret);
    send(SCI_SCROLLCARET);
    send(SCI_ENDUNDOACTION);
    return n;
}
} // namespace dock
