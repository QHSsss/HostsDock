#include "ui.hpp"
#include <algorithm>

namespace dock {
namespace {
vector<string_view> split(string_view input) {
    vector<string_view> lines;
    while (!input.empty()) {
        auto end = input.find('\n');
        if (end == input.npos) end = input.size();
        lines.push_back(input.substr(0, end));
        input.remove_prefix(std::min(input.size(), end + 1));
    }
    return lines;
}
} // namespace

string differences(const string& before, const string& after) {
    if (before == after) return "@ 文本内容相同，原文件的编码或换行方式不同。";
    if (before.size() + after.size() > 2 * maxRules ||
        std::count(before.begin(), before.end(), '\n') + std::count(after.begin(), after.end(), '\n') > 80000)
        return {};
    auto left = split(before), right = split(after);
    size_t from = 0, a = left.size(), b = right.size();
    while (from < a && from < b && left[from] == right[from]) ++from;
    while (a > from && b > from && left[a - 1] == right[b - 1]) {
        --a;
        --b;
    }
    if (from == a && from == b) return "@ 文件末尾的换行发生变化。";
    // 限制差异矩阵，避免大文件占用过多内存。超限时由窗口直接显示完整预览。
    size_t n = a - from, m = b - from;
    if ((n + 1) * (m + 1) > 1500000) return {};
    vector<unsigned short> len((n + 1) * (m + 1));
    auto cell = [&](size_t i, size_t j) -> unsigned short& { return len[(i - from) * (m + 1) + j - from]; };
    for (auto i = a; i > from; --i) {
        for (auto j = b; j > from; --j)
            cell(i - 1, j - 1) =
                left[i - 1] == right[j - 1] ? cell(i, j) + 1 : std::max(cell(i - 1, j), cell(i, j - 1));
    }
    auto first = from > 2 ? from - 2 : 0;
    string result = "@ 第 " + std::to_string(first + 1) + " 行起\n";
    auto append = [&](char sign, string_view line) {
        result += sign;
        result += ' ';
        result += line;
        result += '\n';
    };
    for (auto i = first; i < from; ++i) append(' ', left[i]);
    for (size_t i = from, j = from; i < a || j < b;) {
        if (i < a && j < b && left[i] == right[j]) {
            append(' ', left[i++]);
            ++j;
        } else if (i < a && (j == b || cell(i + 1, j) >= cell(i, j + 1)))
            append('-', left[i++]);
        else
            append('+', right[j++]);
    }
    for (auto i = a; i < std::min(a + 2, left.size()); ++i) append(' ', left[i]);
    return result;
}
} // namespace dock
