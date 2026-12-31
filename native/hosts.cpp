#include "hosts.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <unordered_map>

namespace dock {
namespace {
constexpr string_view start = "# >>> HostsDock ";
constexpr string_view divider = "# --- HostsDock environment";
constexpr string_view finish = "# <<< HostsDock";
constexpr string_view bom = "\xef\xbb\xbf";
constexpr auto badMarker = "系统文件中的 HostsDock 标记不完整或重复，已停止写入。";
constexpr auto invalidOriginal = "找不到完整的切换前原文件，请从「备份与恢复」核对并恢复整份文件。";

bool validUTF8(string_view s) {
    return s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0) > 0;
}

string hex(const unsigned char* data, size_t n) {
    constexpr char digits[] = "0123456789abcdef";
    string out(n * 2, '0');
    for (size_t i = 0; i < n; ++i) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 15];
    }
    return out;
}

string_view strip(string_view s) {
    constexpr string_view spaces = " \t\r\n\f\v";
    auto i = s.find_first_not_of(spaces);
    return i == s.npos ? string_view{} : s.substr(i, s.find_last_not_of(spaces) - i + 1);
}

string_view word(string_view& s) {
    s = strip(s);
    auto token = s.substr(0, s.find_first_of(" \t\v\f"));
    s.remove_prefix(token.size());
    return token;
}

string withEol(string_view text, string_view eol) {
    if (eol == "\n") return string(text);
    string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

bool validName(string_view n) {
    if (n.empty() || n.size() > 253 || n.back() == '.') return false;
    while (!n.empty()) {
        auto label = n.substr(0, n.find('.'));
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for (char c : label)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
        n.remove_prefix(std::min(label.size() + 1, n.size()));
    }
    return true;
}

// 同一域名允许同时有 v4 和 v6 记录。整份切换时只验证将要写入的两段规则。
bool validate(const string& base, const string& rules, int firstEnvironment) {
    if (rules.size() > maxRules || !validUTF8(rules) || rules.find('\0') != rules.npos)
        fail("合并后的规则须为 1 MB 以内、不含空字符的 UTF-8 文本。");
    auto location = [firstEnvironment](int line) {
        if (!firstEnvironment) return "第 " + std::to_string(line) + " 行";
        if (line < firstEnvironment) return "公共规则第 " + std::to_string(line) + " 行";
        return "当前环境第 " + std::to_string(line - firstEnvironment + 1) + " 行";
    };
    struct Mapping {
        std::array<unsigned char, 16> ip;
        int line;
    };
    std::unordered_map<string, Mapping> seen;
    for (bool system : {false, true}) {
        string other;
        if (system) other = normalize(base);
        string_view remaining = system ? other : rules;
        if (system && remaining.starts_with(bom)) remaining.remove_prefix(bom.size());
        int index = 0;
        while (!remaining.empty()) {
            ++index;
            auto line = remaining.substr(0, remaining.find('\n'));
            remaining.remove_prefix(std::min(remaining.size(), line.size() + 1));
            if (!system && (line.find("# >>> HostsDock") != line.npos || line.find(finish) != line.npos ||
                            strip(line) == divider || line.find(bom) != line.npos))
                fail(location(index) + "包含软件保留标记，请先移除。");
            line = strip(line.substr(0, line.find('#')));
            if (line.empty()) continue;
            string address(word(line));
            const bool v6 = address.find(':') != address.npos;
            std::array<unsigned char, 16> ip{};
            if (line.empty() || InetPtonA(v6 ? AF_INET6 : AF_INET, address.c_str(), ip.data()) != 1) {
                if (!system) fail(location(index) + "需要有效的 IP 地址和至少一个域名。");
                continue;
            }
            while (!line.empty()) {
                string name(word(line));
                for (char& c : name)
                    if (c >= 'A' && c <= 'Z') c += 32;
                if (name.ends_with('.')) name.pop_back();
                if (!system && !validName(name)) fail(location(index) + "的域名无效，请去掉协议、端口或路径。");
                string key = v6 ? "6:" + name : name;
                auto it = seen.find(key);
                if (it != seen.end() && it->second.ip != ip) {
                    string previous = location(it->second.line);
                    if (system)
                        fail(previous + "的 " + name + " 与系统原有第 " + std::to_string(index) +
                             " 行冲突，请先核对。");
                    fail(previous + "和" + location(index) + "把 " + name + " 指向了不同地址。");
                }
                if (!system && it == seen.end()) seen.emplace(std::move(key), Mapping{ip, index});
            }
        }
        if (seen.empty() || base.empty()) break;
    }
    return !seen.empty();
}

string render(const string& base, const string& id, const optional<string>& common, const string& content,
              bool whole) {
    if (!validID(id) || (id == "common" && common)) fail(badMarker);
    const auto body = clean(content);
    const auto shared = clean(common.value_or(""));
    const int first = common ? (shared.empty() ? 1 : 3 + int(std::count(shared.begin(), shared.end(), '\n'))) : 0;
    if (!validate(base, joined(shared, body), first)) fail("没有可用的域名映射，停用请使用「全部停用」。");
    const auto i = base.find('\n');
    const string eol = i != base.npos && (!i || base[i - 1] != '\r') ? "\n" : "\r\n";
    const string extra = base.empty() || base.back() == '\n' ? "" : eol;
    string bytes =
        base + extra + string(start) + id + " " + std::to_string(extra.size()) + (whole ? " full" : "") + eol;
    if (common) {
        if (!shared.empty()) bytes += withEol(shared, eol) + eol + eol;
        bytes += string(divider) + eol;
    }
    bytes += withEol(body, eol) + eol + string(finish) + eol;
    if (bytes.size() > maxHosts) fail("合并后的系统文件超过 8 MB。");
    return bytes;
}
} // namespace

[[noreturn]] void fail(string reason) {
    throw std::runtime_error(std::move(reason));
}

wstring wide(string_view text) {
    if (text.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0);
    if (!n) fail("无效的 UTF-8 文本。");
    wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), out.data(), n);
    return out;
}

string utf8(wstring_view text) {
    if (text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0, nullptr,
                                nullptr);
    if (!n) fail("无效的文本字符。");
    string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()), out.data(), n, nullptr,
                        nullptr);
    return out;
}

string lower(string_view text) {
    auto w = wide(text);
    CharLowerBuffW(w.data(), DWORD(w.size()));
    return utf8(w);
}

string trim(string_view text) {
    return string(strip(text));
}

string normalize(string_view text) {
    string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out += '\n';
        } else
            out += text[i];
    }
    return out;
}

string clean(string_view text) {
    auto s = normalize(text);
    while (s.ends_with('\n')) s.pop_back();
    return s;
}

string sha256(string_view data) {
    unsigned char result[32];
    BCRYPT_ALG_HANDLE alg{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
        fail("无法初始化校验。");
    auto status = BCryptHash(alg, nullptr, 0, (PUCHAR)data.data(), ULONG(data.size()), result, sizeof(result));
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!BCRYPT_SUCCESS(status)) fail("数据校验失败。");
    return hex(result, sizeof(result));
}

string randomID() {
    unsigned char data[12];
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, data, sizeof(data), BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
        fail("无法生成配置编号。");
    return hex(data, sizeof(data));
}

bool validID(string_view id) {
    return id == "common" || (id.size() == 24 && id.find_first_not_of("0123456789abcdef") == id.npos);
}

string displayText(string_view bytes, string* format) {
    if (bytes.find('\0') != bytes.npos) fail("不支持含空字符的文件，请使用 UTF-8 或 GBK 纯文本。");
    string encoding = "UTF-8", out;
    if (bytes.starts_with(bom)) {
        bytes.remove_prefix(3);
        encoding += " BOM";
    }
    if (!validUTF8(bytes)) {
        // 旧文件可能混合 GBK 注释和软件写入的 UTF-8 公共段，只转码无效行。
        encoding = "GBK";
        for (auto remaining = bytes; !remaining.empty();) {
            auto span = remaining.find('\n');
            auto row = remaining.substr(0, span == remaining.npos ? remaining.size() : span + 1);
            remaining.remove_prefix(row.size());
            if (validUTF8(row)) {
                if (std::any_of(row.begin(), row.end(), [](unsigned char c) { return c > 127; }))
                    encoding = "GBK / UTF-8";
                out += row;
            } else {
                auto n = MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, row.data(), int(row.size()), nullptr, 0);
                if (!n) fail("无法识别文本编码，请另存为 UTF-8 后导入。");
                wstring w(n, L'\0');
                MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, row.data(), int(row.size()), w.data(), n);
                out += utf8(w);
            }
        }
        bytes = out;
    }
    if (format) {
        bool crlf = bytes.find("\r\n") != bytes.npos;
        bool lf = false;
        for (size_t i = 0; i < bytes.size(); ++i)
            if (bytes[i] == '\n' && (i == 0 || bytes[i - 1] != '\r')) {
                lf = true;
                break;
            }
        *format = encoding + (crlf                             ? (lf ? " · 混合换行" : " · CRLF")
                              : lf                             ? " · LF"
                              : bytes.find('\r') != bytes.npos ? " · CR"
                                                               : "");
    }
    return normalize(bytes);
}

string joined(const string& common, const string& env) {
    if (common.empty()) return env;
    return env.empty() ? common : common + "\n\n" + env;
}

string Document::rules() const {
    return common ? joined(*common, content) : content;
}

Document Document::parse(string bytes) {
    if (bytes.size() > maxHosts || bytes.find('\0') != bytes.npos) fail("仅支持 8 MB 以内的纯文本 hosts 文件。");
    Document d;
    d.raw = std::move(bytes);
    string_view raw = d.raw;
    size_t begin = raw.npos, end = raw.npos, part = 0;
    for (size_t offset = 0; offset < raw.size();) {
        auto e = raw.find('\n', offset);
        auto next = e == raw.npos ? raw.size() : e + 1;
        auto line = strip(raw.substr(offset, next - offset));
        if (!offset && line.starts_with(bom)) line.remove_prefix(bom.size());
        if (line.starts_with("# >>> HostsDock")) {
            if (begin != raw.npos || !line.starts_with(start)) fail(badMarker);
            line.remove_prefix(start.size());
            d.active = word(line);
            auto more = word(line);
            d.whole = strip(line) == "full";
            if (!validID(d.active) || (!strip(line).empty() && !d.whole)) fail(badMarker);
            begin = offset;
            if (more == "1" && raw.substr(0, offset).ends_with('\n'))
                --begin;
            else if (more == "2" && raw.substr(0, offset).ends_with("\r\n"))
                begin -= 2;
            else if (more != "0")
                fail(badMarker);
            part = d.body = next;
        } else if (line == divider && part && end == raw.npos) {
            if (d.common || d.active == "common") fail(badMarker);
            auto shared = normalize(raw.substr(part, offset - part));
            if (shared.ends_with('\n')) shared.pop_back();
            d.missingGap = !shared.empty() && !shared.ends_with('\n');
            d.common = clean(shared);
            d.boundary = offset;
            part = next;
        } else if (line.starts_with(finish)) {
            if (!part || line != finish || end != raw.npos) fail(badMarker);
            if (!validUTF8(raw.substr(d.body, offset - d.body))) fail("托管区编码已变化，请先检查系统文件。");
            d.bodyEnd = offset;
            d.content = normalize(raw.substr(part, offset - part));
            if (d.content.ends_with('\n')) d.content.pop_back();
            end = next;
        }
        offset = next;
    }
    if (begin == raw.npos)
        d.base = d.raw;
    else {
        if (end == raw.npos) fail(badMarker);
        // 有外部追加行时保留原本用于分隔标记的换行，避免两行黏在一起。
        if (end < raw.size() && begin > 0 && raw[begin - 1] != '\n') begin = raw.find('\n', begin) + 1;
        d.base = d.raw.substr(0, begin) + d.raw.substr(end);
    }
    return d;
}

string Document::applyEnvironment(const Profile& target, const string& shared) const {
    return render("", target.id, shared, target.content, true);
}

string Document::restoreManaged(const Document& archive) const {
    if (archive.active.empty()) return base;
    // 仅恢复托管段时必须延续当前的还原方式，否则整份替换前的原件会失去关联。
    return render(base, archive.active, archive.common, archive.content, whole);
}

string Document::disable(const string& savedOriginal) const {
    if (!whole) return base;
    if (savedOriginal.size() < 65 || savedOriginal[64] != '\n' ||
        sha256(string_view(savedOriginal).substr(65)) != savedOriginal.substr(0, 64))
        fail(invalidOriginal);
    auto original = savedOriginal.substr(65);
    if (!base.empty()) {
        if (!original.empty() && !original.ends_with('\n')) original += "\r\n";
        original += base;
    }
    return original;
}

string Document::updateCommon(const string& shared, const string& savedEnvironment) const {
    const string rules = clean(shared);
    if (active.empty()) return render(base, "common", {}, rules, false);
    string eol = string_view(raw).substr(0, body).ends_with("\r\n") ? "\r\n" : "\n";
    // 只补空行时连同原来的混合换行一起保留，不能重排其他映射。
    if (missingGap && common && *common == rules) return raw.substr(0, boundary) + eol + raw.substr(boundary);
    string insert, old = content;
    size_t until = bodyEnd;
    if (active == "common") {
        if (!validate(base, rules, 0)) return base;
    } else {
        string env = content;
        if (common) {
            old = *common;
            until = boundary;
        } else {
            // 早期文件没有分隔标记。只有完整匹配已保存的环境后缀，才能推断边界。
            constexpr auto unknown = "无法区分旧版公共规则与当前环境，请核对全文后重新应用环境。";
            env = clean(savedEnvironment);
            if (env.empty()) fail(unknown);
            until = body;
            if (content == env)
                old.clear();
            else {
                if (!content.ends_with("\n\n" + env)) fail(unknown);
                old = content.substr(0, content.size() - env.size() - 2);
                auto lines = std::count(old.begin(), old.end(), '\n') + 2;
                for (int i = 0; i < lines; ++i) {
                    auto n = raw.find('\n', until);
                    if (n == string::npos || n >= bodyEnd) fail(unknown);
                    until = n + 1;
                }
                if (normalize(string_view(raw).substr(until, bodyEnd - until)) != env + "\n") fail(unknown);
            }
            insert = string(divider) + eol;
        }
        validate(base, joined(rules, env), rules.empty() ? 1 : 3 + int(std::count(rules.begin(), rules.end(), '\n')));
    }
    if (old == rules) fail("公共规则已是最新内容，无需再次写入。");
    if (!rules.empty()) insert = withEol(rules, eol) + eol + (active == "common" ? "" : eol) + insert;
    return raw.substr(0, body) + insert + raw.substr(until);
}

string asProfile(string_view raw) {
    auto doc = Document::parse(string(raw));
    auto content = displayText(doc.base);
    auto rules = doc.rules();
    if (!rules.empty()) {
        if (!content.empty() && !content.ends_with('\n')) content += '\n';
        content += rules + "\n";
    }
    if (trim(content).empty() || content.size() > maxRules) fail("导入的配置需要有内容，且不超过 1 MB。");
    return content;
}
} // namespace dock
