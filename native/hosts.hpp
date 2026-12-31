#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dock {
using std::optional;
using std::string;
using std::string_view;
using std::vector;
using std::wstring;
using std::wstring_view;
constexpr size_t maxHosts = 8 << 20;
constexpr size_t maxRules = 1 << 20;
constexpr size_t maxLibrary = 32 << 20;

[[noreturn]] void fail(string reason);
wstring wide(string_view text);
string utf8(wstring_view text);
string lower(string_view text);
string trim(string_view text);
string normalize(string_view text);
string clean(string_view rules);
string sha256(string_view data);
string randomID();
bool validID(string_view id);
string displayText(string_view data, string* format = nullptr);
string asProfile(string_view raw);
string joined(const string& common, const string& environment);

struct Profile {
    string id, name, color, content;
};
inline constexpr const char* colors[] = {"blue", "jade", "orange", "violet", "rose", "slate"};

struct Document {
    string raw, base, active, content;
    optional<string> common;
    bool whole = false, missingGap = false;
    size_t body = 0, boundary = 0, bodyEnd = 0;

    static Document parse(string bytes);
    string rules() const;
    string applyEnvironment(const Profile& target, const string& shared) const;
    string updateCommon(const string& shared, const string& savedEnvironment) const;
    string restoreManaged(const Document& archive) const;
    string disable(const string& savedOriginal) const;
};

// 完整预览保留原始字节，差异显示只处理解码后的文本。
struct Change {
    string before, after;
    optional<string> original;
    string backupName, backupHash, libraryHash;
};
enum class Action { Environment, Common, Disable, FullRestore, ManagedRestore };
struct Request {
    Action action;
    string target, backupName, backupHash;
};
struct Backup {
    string file, date, label;
    uint64_t modified = 0, size = 0;
    bool manual = false;
};

string read(const wstring& path, size_t limit = maxHosts);
void saveFile(const wstring& path, string_view bytes, bool replace);
wstring systemHosts();
wstring dataFolder();
wstring executable();
void replaceChecked(const wstring& path, const string& beforeHash, const string& after);
void applySystem(const string& beforeHash, const string& after, void* owner);
int elevatedWrite(wstring_view id, wstring_view proof);
bool isElevated();

class Library {
public:
    explicit Library(wstring directory, wstring file);
    vector<Profile> profiles;
    wstring folder, hosts;
    string revision;
    void open();
    void save(const vector<Profile>& items);
    const Profile* find(string_view id) const;
    vector<Backup> history() const;
    string snapshot(const string& file) const;
    string backup(const string& raw, const string& label, bool manual) const;
    void removeBackup(const string& file, const string& expected) const;
    Change preview(const Request& request, const string& expected) const;
    void commit(const Change& plan, void* owner = nullptr) const;

private:
    wstring configPath;
    string original() const;
};
} // namespace dock
