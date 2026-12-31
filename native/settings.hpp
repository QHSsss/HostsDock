#pragma once
#include "updates.hpp"

namespace dock {
void changeHotkey(HWND window, WORD from, WORD to);
bool showSettings(HWND parent, Settings& settings, const wstring& folder, Updater& updates, bool dirty);
} // namespace dock
