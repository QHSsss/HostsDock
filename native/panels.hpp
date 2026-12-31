#pragma once

#include "ui.hpp"

namespace dock {
bool editProfile(HWND parent, Settings& settings, Library& lib, Profile& profile, bool rename);
bool showPreview(HWND parent, Settings& settings, const Library& lib, const Change& plan, Action action,
                 const string& title);
string showBackups(HWND parent, Settings& settings, Library& lib, bool history);
void drawRow(Window& ui, const DRAWITEMSTRUCT& info, const wstring& name, const wstring& note, COLORREF accent,
             bool active, bool dirty = false, bool common = false);
} // namespace dock
