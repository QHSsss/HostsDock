#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "hosts.hpp"

namespace dock {
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    void close() {
        if (*this) CloseHandle(value);
        value = nullptr;
    }
};
struct Mutex {
    Handle handle;
    explicit Mutex(const wstring& name);
};
void ensureDirectory(const wstring& path);
void removeChecked(const wstring& file, const string& expected);
bool exists(const wstring& path);
[[noreturn]] void fileError(string what, DWORD code = GetLastError());
} // namespace dock
