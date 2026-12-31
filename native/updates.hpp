#pragma once
#include "ui.hpp"
#include <atomic>
#include <thread>

namespace dock {
struct Release {
    string tag, digest;
    size_t size = 0;
};
optional<Release> checkMetadata(const string& metadata, string_view current);
bool approvedURL(wstring_view url);
bool nativeResources(HMODULE module);
void verifyPackage(const string& payload, const Release& release);
constexpr UINT updateMessage = WM_APP + 41;
enum class Phase { Idle, Checking, Current, Found, Downloading, Cancelling, Ready, Failure };

class Updater {
public:
    HWND owner{};
    Phase phase = Phase::Idle;
    optional<Release> available;
    string error;
    std::atomic<int> percent{0};
    bool busy() const;
    void start(bool download);
    void cancel();
    void done();
    void relaunch();
    ~Updater();

private:
    std::thread worker;
    std::atomic<bool> cancelled{false};
    optional<Release> result;
    string payload, failure;
};
void waitForHandoff(wstring_view token, DWORD previous);
void discardPrevious(wstring_view token, wstring_view digest);
} // namespace dock
