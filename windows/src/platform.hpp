// Small Windows helpers shared by the app: clocks, strings, process names.
#pragma once
#include <windows.h>

#include <cstdint>
#include <string>

namespace afgw {

inline int64_t qpc_freq() {
    static const int64_t f = [] {
        LARGE_INTEGER v;
        QueryPerformanceFrequency(&v);
        return int64_t(v.QuadPart);
    }();
    return f;
}
// QPC ticks -> ns without 64-bit overflow.
inline int64_t qpc_to_ns(int64_t q) {
    const int64_t f = qpc_freq();
    return (q / f) * 1'000'000'000 + (q % f) * 1'000'000'000 / f;
}
inline int64_t now_ns() {
    LARGE_INTEGER v;
    QueryPerformanceCounter(&v);
    return qpc_to_ns(int64_t(v.QuadPart));
}

inline std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
inline std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), n);
    return w;
}

// Executable file name (e.g. L"RobloxPlayerBeta.exe") of the process owning
// a window. Uses PROCESS_QUERY_LIMITED_INFORMATION only (what Task Manager uses);
// nothing is read from the game's memory.
inline std::wstring window_exe(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring out;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH];
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) {
            out.assign(buf, n);
            const size_t s = out.find_last_of(L"\\/");
            if (s != std::wstring::npos) out = out.substr(s + 1);
        }
        CloseHandle(h);
    }
    return out;
}

// Client area of a window in physical screen pixels (process is per-monitor DPI aware).
inline bool client_rect_screen(HWND hwnd, RECT& r) {
    if (!IsWindow(hwnd) || IsIconic(hwnd) || !GetClientRect(hwnd, &r)) return false;
    POINT tl{r.left, r.top}, br{r.right, r.bottom};
    ClientToScreen(hwnd, &tl);
    ClientToScreen(hwnd, &br);
    r = {tl.x, tl.y, br.x, br.y};
    return r.right - r.left >= 64 && r.bottom - r.top >= 64;
}

std::wstring app_data_dir();  // %LOCALAPPDATA%\AeroFrameGen (created)

}  // namespace afgw
