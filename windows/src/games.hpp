// Known games: friendly names and how Aero handles each one. Matching is by
// executable name (and window title for Java, where the exe is javaw.exe).
#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace afgw {

struct GameInfo {
    const wchar_t* exe;
    const wchar_t* title_hint;  // nullptr: any title
    const wchar_t* name;
    const wchar_t* note;
};

const std::vector<GameInfo>& known_games();
const GameInfo* match_game(const std::wstring& exe, const std::wstring& title);

struct WindowEntry {
    HWND hwnd;
    std::wstring title, exe, label;
    const GameInfo* game;  // nullptr if not a known game
};
// Visible, capturable top-level windows; known games first.
std::vector<WindowEntry> list_windows(HWND exclude);

}  // namespace afgw
