// Aero FrameGen for Windows: control window, hotkeys, settings, self-test.
//   Ctrl+Alt+F  start on the game in front / stop
//   Ctrl+Alt+G  pause / resume generation (overlay turns transparent)
//   Ctrl+Alt+H  show / hide the stats panel
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <windowsx.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "games.hpp"
#include "platform.hpp"
#include "selftest.hpp"
#include "session.hpp"

using namespace Gdiplus;

namespace afgw {

std::wstring app_data_dir() {
    static const std::wstring dir = [] {
        std::wstring d = L".";
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) {
            d = std::wstring(p) + L"\\AeroFrameGen";
            CoTaskMemFree(p);
        }
        CreateDirectoryW(d.c_str(), nullptr);
        CreateDirectoryW((d + L"\\shaders").c_str(), nullptr);
        return d;
    }();
    return dir;
}

}  // namespace afgw

namespace {
using namespace afgw;

constexpr UINT WM_SELFTEST_DONE = WM_APP + 1;
constexpr int kW = 920, kH = 742;  // client size in DIPs: left column = run, right column = Hyper Realistic

// Deep-space palette (matches the Android app): near-black blue, glass panels, cyan / violet light.
const Color BG(255, 4, 5, 10), CARD(200, 17, 21, 38), CARD2(220, 28, 33, 54), LINE(255, 52, 59, 79),
    TXT(255, 238, 242, 250), DIM(255, 140, 149, 171), CYAN(255, 103, 232, 249), VIOLET(255, 167, 139, 250),
    GREEN(255, 52, 211, 153), AMBER(255, 251, 191, 36), RED(255, 248, 113, 113);
constexpr float kRX = 470;  // right column x
const float kNeuralLevels[4] = {0.f, 0.5f, 0.8f, 1.f};

struct App {
    HWND hwnd = nullptr;
    float k = 1.f;  // DPI scale
    Session sess;
    Options opt;
    HWND game = nullptr;
    std::wstring gameLabel = L"Pick a game window";
    std::vector<WindowEntry> wins;
    int hover = -1;
    float phase = 0.f, glow = 0.f, genBar = 0.f;
    bool testing = false;
    std::string testReport;
    bool testPass = false;
} app;

// Clickable regions, in DIPs.
enum Hit {
    H_NONE = -1, H_POWER, H_GAME, H_Q0, H_Q1, H_Q2, H_AG0, H_AG1, H_HUD, H_TINT, H_TEST, H_PAUSE,
    H_HYPER, H_P0, H_P1, H_P2, H_P3, H_U0, H_U1, H_L0, H_L1, H_L2, H_L3, H_L4, H_N0, H_N1, H_N2, H_N3, H_XL, H_COUNT
};
RectF hit_rect(int h) {
    switch (h) {
        case H_POWER: return {160, 96, 140, 140};
        case H_PAUSE: return {178, 246, 104, 28};
        case H_GAME: return {24, 290, 412, 62};
        case H_Q0: case H_Q1: case H_Q2: return {24.f + 412.f / 3 * float(h - H_Q0), 532, 412.f / 3, 40};
        case H_AG0: case H_AG1: return {24.f + 206.f * float(h - H_AG0), 604, 206, 40};
        case H_HUD: return {24, 660, 200, 30};
        case H_TINT: return {236, 660, 200, 30};
        case H_TEST: return {24, 700, 150, 30};
        case H_HYPER: return {kRX, 96, 426, 64};
        case H_P0: case H_P1: case H_P2: case H_P3: return {kRX + 426.f / 4 * float(h - H_P0), 200, 426.f / 4, 40};
        case H_U0: case H_U1: return {kRX + 213.f * float(h - H_U0), 272, 213, 40};
        case H_L0: case H_L1: case H_L2: case H_L3: case H_L4: return {kRX + 426.f / 5 * float(h - H_L0), 344, 426.f / 5, 40};
        case H_N0: case H_N1: case H_N2: case H_N3: return {kRX + 426.f / 4 * float(h - H_N0), 416, 426.f / 4, 40};
        case H_XL: return {kRX, 468, 300, 30};
        default: return {0, 0, 0, 0};
    }
}

std::wstring ini() { return app_data_dir() + L"\\settings.ini"; }
void load_settings() {
    const std::wstring f = ini();
    app.opt.quality = std::clamp(int(GetPrivateProfileIntW(L"aero", L"quality", 1, f.c_str())), 0, 2);
    app.opt.anti_ghost = GetPrivateProfileIntW(L"aero", L"anti_ghost", 0, f.c_str()) != 0;
    app.opt.hud = GetPrivateProfileIntW(L"aero", L"hud", 1, f.c_str()) != 0;
    app.opt.tint = false;  // debug option: never persisted
    app.opt.passes = std::clamp(int(GetPrivateProfileIntW(L"aero", L"passes", 1, f.c_str())), 0, 3);
    app.opt.upscaler = std::clamp(int(GetPrivateProfileIntW(L"aero", L"upscaler", 0, f.c_str())), 0, 1);
    app.opt.look = std::clamp(int(GetPrivateProfileIntW(L"aero", L"look", 0, f.c_str())), 0, 4);
    app.opt.neural = kNeuralLevels[std::clamp(int(GetPrivateProfileIntW(L"aero", L"neural", 0, f.c_str())), 0, 3)];
    app.opt.neural_xl = GetPrivateProfileIntW(L"aero", L"neural_xl", 1, f.c_str()) != 0;
}
int neural_index() {
    for (int i = 3; i >= 0; --i)
        if (app.opt.neural >= kNeuralLevels[i] - 1e-3f) return i;
    return 0;
}
bool hyper_on() { return app.opt.passes == 3 && app.opt.upscaler == 1 && app.opt.look == 4 && app.opt.neural > 0.f; }
void save_settings() {
    const std::wstring f = ini();
    WritePrivateProfileStringW(L"aero", L"quality", std::to_wstring(app.opt.quality).c_str(), f.c_str());
    WritePrivateProfileStringW(L"aero", L"anti_ghost", app.opt.anti_ghost ? L"1" : L"0", f.c_str());
    WritePrivateProfileStringW(L"aero", L"hud", app.opt.hud ? L"1" : L"0", f.c_str());
    WritePrivateProfileStringW(L"aero", L"passes", std::to_wstring(app.opt.passes).c_str(), f.c_str());
    WritePrivateProfileStringW(L"aero", L"upscaler", std::to_wstring(app.opt.upscaler).c_str(), f.c_str());
    WritePrivateProfileStringW(L"aero", L"look", std::to_wstring(app.opt.look).c_str(), f.c_str());
    WritePrivateProfileStringW(L"aero", L"neural", std::to_wstring(neural_index()).c_str(), f.c_str());
    WritePrivateProfileStringW(L"aero", L"neural_xl", app.opt.neural_xl ? L"1" : L"0", f.c_str());
}
void push_options() {
    save_settings();
    if (app.sess.running()) {
        Options o = app.opt;
        o.enabled = app.sess.options().enabled;
        app.sess.set_options(o);
    }
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

void select_game(HWND h) {
    app.game = h;
    const std::wstring title = [&] {
        wchar_t t[256] = {};
        GetWindowTextW(h, t, 256);
        return std::wstring(t);
    }();
    const GameInfo* gi = match_game(window_exe(h), title);
    app.gameLabel = gi ? gi->name : title;
}

void start_stop(HWND foreground_fallback = nullptr) {
    if (app.sess.running()) {
        app.sess.stop();
    } else {
        if (foreground_fallback) select_game(foreground_fallback);
        if (!app.game || !IsWindow(app.game)) {
            MessageBoxW(app.hwnd, L"Pick the game window first, or press Ctrl+Alt+F while the game is in front.",
                        L"Aero FrameGen", MB_ICONINFORMATION);
            return;
        }
        Options o = app.opt;
        o.enabled = true;  // every start begins generating (no stale pause)
        app.sess.start(app.game, o);
    }
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

void pick_game_menu() {
    app.wins = list_windows(app.hwnd);
    HMENU m = CreatePopupMenu();
    if (app.wins.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"No game windows found: start the game first");
    bool sep = false;
    for (size_t i = 0; i < app.wins.size() && i < 40; ++i) {
        if (!app.wins[i].game && !sep && i > 0) AppendMenuW(m, MF_SEPARATOR, 0, nullptr), sep = true;
        std::wstring label = app.wins[i].label;
        if (label.size() > 70) label = label.substr(0, 67) + L"...";
        AppendMenuW(m, MF_STRING | (app.wins[i].hwnd == app.game ? MF_CHECKED : 0), UINT(100 + i), label.c_str());
    }
    RECT r;
    GetWindowRect(app.hwnd, &r);
    const RectF g = hit_rect(H_GAME);
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, r.left + int(g.X * app.k) + 8,
                                   r.top + int((g.Y + g.Height + 30) * app.k), 0, app.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd >= 100 && size_t(cmd - 100) < app.wins.size()) {
        select_game(app.wins[size_t(cmd - 100)].hwnd);
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

void run_selftest_async() {
    if (app.testing) return;
    app.testing = true;
    InvalidateRect(app.hwnd, nullptr, FALSE);
    std::thread([] {
        std::string r;
        const bool ok = run_selftest(r);
        app.testReport = r;
        app.testPass = ok;
        PostMessageW(app.hwnd, WM_SELFTEST_DONE, 0, 0);
    }).detach();
}

// ------------------------------------------------------------------ drawing ---

void round_rect(GraphicsPath& p, RectF r, float rad) {
    const float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
void fill_round(Graphics& g, RectF r, float rad, const Brush& b) {
    GraphicsPath p;
    round_rect(p, r, rad);
    g.FillPath(&b, &p);
}
void text(Graphics& g, const std::wstring& s, RectF r, float size, const Color& c, int style = FontStyleRegular,
          StringAlignment al = StringAlignmentNear, StringAlignment va = StringAlignmentCenter) {
    FontFamily ff(L"Segoe UI");
    Font f(&ff, size, style, UnitPixel);
    SolidBrush b(c);
    StringFormat sf;
    sf.SetAlignment(al);
    sf.SetLineAlignment(va);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
}
Color mix(const Color& a, const Color& b, float t) {
    auto m = [&](BYTE x, BYTE y) { return BYTE(float(x) + (float(y) - float(x)) * std::clamp(t, 0.f, 1.f)); };
    return Color(m(a.GetA(), b.GetA()), m(a.GetR(), b.GetR()), m(a.GetG(), b.GetG()), m(a.GetB(), b.GetB()));
}

void segmented(Graphics& g, int first, int count, int sel, const wchar_t* const* labels) {
    RectF all = hit_rect(first);
    all.Width *= float(count);
    SolidBrush bg(CARD);
    fill_round(g, all, 12, bg);
    for (int i = 0; i < count; ++i) {
        RectF r = hit_rect(first + i);
        if (i == sel) {
            RectF in(r.X + 4, r.Y + 4, r.Width - 8, r.Height - 8);
            LinearGradientBrush lg(PointF(in.X, in.Y), PointF(in.X + in.Width, in.Y), CYAN, VIOLET);
            fill_round(g, in, 9, lg);
        } else if (app.hover == first + i) {
            RectF in(r.X + 4, r.Y + 4, r.Width - 8, r.Height - 8);
            SolidBrush hb(CARD2);
            fill_round(g, in, 9, hb);
        }
        text(g, labels[i], r, 14, i == sel ? Color(255, 8, 10, 16) : TXT, i == sel ? FontStyleBold : FontStyleRegular,
             StringAlignmentCenter);
    }
}

void toggle(Graphics& g, int h, const wchar_t* label, bool on) {
    RectF r = hit_rect(h);
    RectF sw(r.X, r.Y + 5, 40, 20);
    SolidBrush track(on ? CYAN : LINE);
    fill_round(g, sw, 10, track);
    SolidBrush knob(on ? Color(255, 8, 10, 16) : DIM);
    g.FillEllipse(&knob, on ? sw.X + 22 : sw.X + 2, sw.Y + 2, 16.f, 16.f);
    text(g, label, RectF(r.X + 50, r.Y, r.Width - 50, r.Height), 14, app.hover == h ? TXT : DIM);
}

void paint(HDC hdc) {
    RECT rc;
    GetClientRect(app.hwnd, &rc);
    Bitmap buf(rc.right, rc.bottom);
    Graphics g(&buf);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.Clear(BG);
    g.ScaleTransform(app.k, app.k);
    {  // space: two soft nebulae and a twinkling starfield (deterministic positions)
        for (int i = 0; i < 2; ++i) {
            GraphicsPath ep;
            const RectF e = i == 0 ? RectF(560, -220, 560, 460) : RectF(-200, 420, 520, 420);
            ep.AddEllipse(e);
            PathGradientBrush pg(&ep);
            pg.SetCenterColor(i == 0 ? Color(48, 70, 40, 150) : Color(36, 20, 90, 120));
            Color edge(0, 0, 0, 0);
            int n = 1;
            pg.SetSurroundColors(&edge, &n);
            g.FillPath(&pg, &ep);
        }
        uint32_t r = 7;
        for (int i = 0; i < 140; ++i) {
            r = r * 1664525u + 1013904223u;
            const float x = float(r % 9200) / 10.f;
            r = r * 1664525u + 1013904223u;
            const float y = float(r % 7420) / 10.f;
            r = r * 1664525u + 1013904223u;
            const float z = 0.25f + float(r % 75) / 100.f;
            const float tw = 0.55f + 0.45f * std::sin(app.phase * 0.05f * (0.6f + z) + float(i));
            SolidBrush sb(Color(BYTE(255 * z * tw), 255, 255, 255));
            const float d = 0.6f + 1.4f * z;
            g.FillEllipse(&sb, x, y, d, d);
        }
    }
    const Snapshot s = app.sess.snapshot();
    const bool running = s.running;
    const bool paused = running && !app.sess.options().enabled;

    // Header
    text(g, L"AERO", RectF(24, 22, 200, 30), 24, TXT, FontStyleBold);
    text(g, L"FRAMEGEN", RectF(96, 24, 200, 30), 24, CYAN, FontStyleRegular);
    text(g, L"Smoother motion for any game", RectF(24, 52, 300, 20), 13, DIM);
    {
        const std::wstring st = !running ? (s.status.rfind(L"error", 0) == 0 ? L"ERROR" : L"IDLE") : paused ? L"PAUSED" : L"LIVE";
        const Color c = st == L"LIVE" ? GREEN : st == L"PAUSED" ? AMBER : st == L"ERROR" ? RED : DIM;
        RectF pill(352, 28, 84, 26);
        SolidBrush pb(Color(40, c.GetR(), c.GetG(), c.GetB()));
        fill_round(g, pill, 13, pb);
        SolidBrush dot(c);
        g.FillEllipse(&dot, pill.X + 12, pill.Y + 9, 8.f, 8.f);
        text(g, st, RectF(pill.X + 24, pill.Y, 56, pill.Height), 12, c, FontStyleBold, StringAlignmentCenter);
    }

    // Power button with rotating glow ring
    {
        const RectF r = hit_rect(H_POWER);
        const float cx = r.X + r.Width / 2, cy = r.Y + r.Height / 2;
        const float glow = app.glow;
        for (int i = 6; i >= 1; --i) {  // soft halo
            const float e = float(i) * 4.f * (0.4f + 0.6f * glow);
            SolidBrush hb(Color(BYTE(10 + 8 * glow), 61, 214, 245));
            g.FillEllipse(&hb, cx - 70 - e, cy - 70 - e, 140 + 2 * e, 140 + 2 * e);
        }
        SolidBrush face(app.hover == H_POWER ? CARD2 : CARD);
        g.FillEllipse(&face, cx - 64, cy - 64, 128.f, 128.f);
        for (int i = 0; i < 24; ++i) {  // gradient arc, brighter at the head
            const float a0 = app.phase + float(i) * 11.f;
            const float t = float(i) / 23.f;
            Pen p(mix(running ? VIOLET : LINE, running ? CYAN : DIM, t), 5.f);
            p.SetStartCap(LineCapRound);
            p.SetEndCap(LineCapRound);
            g.DrawArc(&p, cx - 66, cy - 66, 132.f, 132.f, a0, 12.f);
        }
        // power glyph
        Pen gp(running ? (paused ? AMBER : CYAN) : TXT, 5.f);
        gp.SetStartCap(LineCapRound);
        gp.SetEndCap(LineCapRound);
        g.DrawArc(&gp, cx - 22, cy - 22, 44.f, 44.f, -60.f, 300.f);
        g.DrawLine(&gp, cx, cy - 30, cx, cy - 6);
        text(g, running ? L"TAP TO STOP" : L"TAP TO START", RectF(cx - 60, cy + 28, 120, 20), 11, DIM, FontStyleBold,
             StringAlignmentCenter);
        if (running) {
            const RectF pr = hit_rect(H_PAUSE);
            SolidBrush pb(app.hover == H_PAUSE ? CARD2 : CARD);
            fill_round(g, pr, 14, pb);
            text(g, paused ? L"▶  Resume" : L"❚❚  Pause", pr, 12, paused ? AMBER : TXT, FontStyleBold,
                 StringAlignmentCenter);
        }
    }

    // Game card
    {
        const RectF r = hit_rect(H_GAME);
        SolidBrush cb(app.hover == H_GAME ? CARD2 : CARD);
        fill_round(g, r, 14, cb);
        text(g, L"GAME", RectF(r.X + 16, r.Y + 8, 200, 16), 11, DIM, FontStyleBold);
        text(g, app.gameLabel, RectF(r.X + 16, r.Y + 24, r.Width - 60, 28), 17, TXT, FontStyleBold);
        text(g, L"▾", RectF(r.X + r.Width - 40, r.Y, 30, r.Height), 18, CYAN, FontStyleRegular, StringAlignmentCenter);
    }

    // Live card
    {
        RectF r(24, 364, 412, 140);
        SolidBrush cb(CARD);
        fill_round(g, r, 14, cb);
        text(g, L"GAME", RectF(r.X + 18, r.Y + 12, 150, 16), 11, DIM, FontStyleBold);
        text(g, L"YOU SEE", RectF(r.X + 230, r.Y + 12, 150, 16), 11, DIM, FontStyleBold);
        wchar_t b[64];
        swprintf(b, 64, L"%.0f", running ? s.game_fps : 0.f);
        text(g, b, RectF(r.X + 14, r.Y + 26, 140, 52), 44, TXT, FontStyleBold);
        swprintf(b, 64, L"%.0f", running && !paused ? s.out_fps * (s.gen_pct + s.real_pct) / 100.f : 0.f);
        text(g, b, RectF(r.X + 226, r.Y + 26, 140, 52), 44, CYAN, FontStyleBold);
        text(g, L"fps", RectF(r.X + 130, r.Y + 46, 40, 24), 14, DIM);
        text(g, L"fps", RectF(r.X + 342, r.Y + 46, 40, 24), 14, DIM);
        text(g, L"→", RectF(r.X + 176, r.Y + 30, 40, 44), 26, VIOLET, FontStyleBold, StringAlignmentCenter);
        RectF bar(r.X + 18, r.Y + 88, r.Width - 36, 8);
        SolidBrush tb(LINE);
        fill_round(g, bar, 4, tb);
        if (app.genBar > 0.01f) {
            RectF fb(bar.X, bar.Y, std::max(8.f, bar.Width * app.genBar), bar.Height);
            LinearGradientBrush lg(PointF(bar.X, 0), PointF(bar.X + bar.Width, 0), CYAN, VIOLET);
            fill_round(g, fb, 4, lg);
        }
        std::wstring line;
        if (running) {
            wchar_t l[200];
            swprintf(l, 200, L"%.0f%% generated  ·  GPU %.1f ms  ·  +%.0f ms lag  ·  %dx%d", s.gen_pct,
                     s.ingest_ms + s.synth_ms, s.lag_ms, s.engine_w, s.engine_h);
            line = l;
            if (s.status != L"running") line = s.status;
            else if (s.pass_pct > 50) line = L"Game already runs at your refresh rate: showing it directly";
        } else {
            line = s.status.empty() ? L"Ctrl+Alt+F in game to start · works in borderless/windowed mode" : s.status;
        }
        text(g, line, RectF(r.X + 18, r.Y + 104, r.Width - 36, 18), 12,
             s.status.rfind(L"error", 0) == 0 ? RED : DIM);
        text(g, s.adapter.empty() ? L"" : s.adapter, RectF(r.X + 18, r.Y + 120, r.Width - 36, 16), 11, LINE);
    }

    // Settings
    text(g, L"QUALITY", RectF(24, 510, 200, 18), 11, DIM, FontStyleBold);
    static const wchar_t* q[3] = {L"Fast", L"Balanced", L"Sharp"};
    segmented(g, H_Q0, 3, app.opt.quality, q);
    text(g, L"ANTI-GHOSTING", RectF(24, 582, 200, 18), 11, DIM, FontStyleBold);
    static const wchar_t* ag[2] = {L"Normal", L"Strong"};
    segmented(g, H_AG0, 2, app.opt.anti_ghost ? 1 : 0, ag);
    // ---- right column: Hyper Realistic
    {
        const RectF r = hit_rect(H_HYPER);
        SolidBrush cb(app.hover == H_HYPER ? CARD2 : CARD);
        fill_round(g, r, 16, cb);
        Pen edge(Color(110, 167, 139, 250), 1.f);
        GraphicsPath ep;
        round_rect(ep, r, 16);
        g.DrawPath(&edge, &ep);
        text(g, L"HYPER REALISTIC", RectF(r.X + 18, r.Y + 10, 300, 22), 15, CYAN, FontStyleBold);
        text(g, L"Hyper passes + Aero SR + Photoreal + AI realism", RectF(r.X + 18, r.Y + 34, 330, 18), 12, DIM);
        const bool on = hyper_on();
        RectF sw(r.X + r.Width - 64, r.Y + 20, 46, 24);
        SolidBrush track(on ? CYAN : LINE);
        fill_round(g, sw, 12, track);
        SolidBrush knob(on ? Color(255, 8, 10, 16) : DIM);
        g.FillEllipse(&knob, on ? sw.X + 25 : sw.X + 3, sw.Y + 3, 18.f, 18.f);
    }
    text(g, L"FRAME GENERATION PASSES", RectF(kRX, 178, 300, 18), 11, DIM, FontStyleBold);
    static const wchar_t* ps[4] = {L"Fast", L"Balanced", L"Quality", L"Hyper"};
    segmented(g, H_P0, 4, app.opt.passes, ps);
    text(g, L"UPSCALING", RectF(kRX, 250, 300, 18), 11, DIM, FontStyleBold);
    static const wchar_t* us[2] = {L"Stretch", L"Aero SR"};
    segmented(g, H_U0, 2, app.opt.upscaler, us);
    text(g, L"LOOK", RectF(kRX, 322, 300, 18), 11, DIM, FontStyleBold);
    static const wchar_t* ls[5] = {L"Off", L"Natural", L"Vivid", L"Cinema", L"Photo"};
    segmented(g, H_L0, 5, app.opt.look, ls);
    text(g, L"AI REALISM (NEURAL NETWORK)", RectF(kRX, 394, 300, 18), 11, DIM, FontStyleBold);
    static const wchar_t* ns[4] = {L"Off", L"50%", L"80%", L"100%"};
    segmented(g, H_N0, 4, neural_index(), ns);
    toggle(g, H_XL, L"XL network (746k, for PCs)", app.opt.neural_xl);
    text(g,
         L"AI realism re-lights each frame toward real photos with a network trained on\n"
         L"game frames vs. street photos. It keeps the game's detail and colours; it is\n"
         L"not DLSS 5. Aero SR and looks also apply when the game already runs at your\n"
         L"refresh rate. AI frame-gen mode is phone-only for now.",
         RectF(kRX, 512, 426, 90), 11, DIM, FontStyleRegular, StringAlignmentNear, StringAlignmentNear);
    toggle(g, H_HUD, L"Stats on game", app.opt.hud);
    toggle(g, H_TINT, L"Tint generated frames", app.opt.tint);
    {
        const RectF r = hit_rect(H_TEST);
        SolidBrush tb(app.hover == H_TEST ? CARD2 : CARD);
        fill_round(g, r, 10, tb);
        text(g, app.testing ? L"Testing..." : L"Run self-test", r, 13, app.testing ? AMBER : TXT, FontStyleBold,
             StringAlignmentCenter);
    }
    text(g, L"Ctrl+Alt+F start/stop · G pause · H stats", RectF(186, 700, 250, 30), 11, DIM, FontStyleRegular,
         StringAlignmentFar);

    Graphics screen(hdc);
    screen.DrawImage(&buf, 0, 0);
}

int hit_test(int x, int y) {
    const float fx = float(x) / app.k, fy = float(y) / app.k;
    for (int h = 0; h < H_COUNT; ++h) {
        if (h == H_PAUSE && !app.sess.running()) continue;
        const RectF r = hit_rect(h);
        if (r.Contains(fx, fy)) return h;
    }
    return H_NONE;
}

void on_click(int h) {
    switch (h) {
        case H_POWER: start_stop(); break;
        case H_PAUSE: {
            Options o = app.sess.options();
            o.enabled = !o.enabled;
            app.sess.set_options(o);
            break;
        }
        case H_GAME: pick_game_menu(); break;
        case H_Q0: case H_Q1: case H_Q2: app.opt.quality = h - H_Q0, push_options(); break;
        case H_AG0: case H_AG1: app.opt.anti_ghost = h == H_AG1, push_options(); break;
        case H_HUD: app.opt.hud = !app.opt.hud, push_options(); break;
        case H_TINT: app.opt.tint = !app.opt.tint, push_options(); break;
        case H_TEST: run_selftest_async(); break;
        case H_HYPER: {
            const bool on = !hyper_on();
            app.opt.passes = on ? 3 : 1, app.opt.upscaler = on ? 1 : 0, app.opt.look = on ? 4 : 0, app.opt.neural = on ? 0.8f : 0.f;
            push_options();
            break;
        }
        case H_P0: case H_P1: case H_P2: case H_P3: app.opt.passes = h - H_P0, push_options(); break;
        case H_U0: case H_U1: app.opt.upscaler = h - H_U0, push_options(); break;
        case H_L0: case H_L1: case H_L2: case H_L3: case H_L4: app.opt.look = h - H_L0, push_options(); break;
        case H_N0: case H_N1: case H_N2: case H_N3: app.opt.neural = kNeuralLevels[h - H_N0], push_options(); break;
        case H_XL: app.opt.neural_xl = !app.opt.neural_xl, push_options(); break;
        default: break;
    }
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            app.hwnd = h;
            app.k = float(GetDpiForWindow(h)) / 96.f;
            RegisterHotKey(h, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'F');
            RegisterHotKey(h, 2, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'G');
            RegisterHotKey(h, 3, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'H');
            SetTimer(h, 1, 33, nullptr);
            return 0;
        case WM_DPICHANGED: {
            app.k = float(HIWORD(wp)) / 96.f;
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_TIMER: {
            const Snapshot s = app.sess.snapshot();
            const bool live = s.running && app.sess.options().enabled;
            app.phase = std::fmod(app.phase + (live ? 6.f : 1.2f), 360.f);
            app.glow += ((live ? 1.f : 0.15f) - app.glow) * 0.08f;
            app.genBar += ((live ? s.gen_pct / 100.f : 0.f) - app.genBar) * 0.15f;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_HOTKEY:
            if (wp == 1) {
                HWND fg = GetForegroundWindow();
                start_stop(fg && fg != h && !app.sess.running() ? fg : nullptr);
            } else if (wp == 2 && app.sess.running()) {
                on_click(H_PAUSE);
            } else if (wp == 3) {
                on_click(H_HUD);
            }
            return 0;
        case WM_MOUSEMOVE: {
            const int ht = hit_test(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (ht != app.hover) app.hover = ht, InvalidateRect(h, nullptr, FALSE);
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            app.hover = -1;
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, app.hover >= 0 ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_LBUTTONUP: on_click(hit_test(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_SELFTEST_DONE: {
            app.testing = false;
            const std::wstring path = app_data_dir() + L"\\selftest.txt";
            if (FILE* f = _wfopen(path.c_str(), L"wb")) {
                fwrite(app.testReport.data(), 1, app.testReport.size(), f);
                fclose(f);
            }
            const std::wstring msg2 = widen(app.testReport) + L"\r\nSaved to " + path;
            MessageBoxW(h, msg2.c_str(), app.testPass ? L"Self-test passed" : L"Self-test FAILED",
                        app.testPass ? MB_ICONINFORMATION : MB_ICONWARNING);
            return 0;
        }
        case WM_DESTROY:
            app.sess.stop();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int run_cli_selftest() {
    const bool console = AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole();
    std::string r;
    const bool ok = run_selftest(r);
    if (console) {
        DWORD n;
        WriteConsoleA(GetStdHandle(STD_OUTPUT_HANDLE), r.c_str(), DWORD(r.size()), &n, nullptr);
    }
    const std::wstring path = app_data_dir() + L"\\selftest.txt";
    if (FILE* f = _wfopen(path.c_str(), L"wb")) {
        fwrite(r.data(), 1, r.size(), f);
        fclose(f);
    }
    return ok ? 0 : 1;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (cmd && wcsstr(cmd, L"--selftest")) return run_cli_selftest();

    HANDLE single = CreateMutexW(nullptr, TRUE, L"AeroFrameGenSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND w = FindWindowW(L"AeroFrameGenMain", nullptr)) ShowWindow(w, SW_RESTORE), SetForegroundWindow(w);
        return 0;
    }
    GdiplusStartupInput gsi;
    ULONG_PTR gtok;
    GdiplusStartup(&gtok, &gsi, nullptr);
    load_settings();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"AeroFrameGenMain";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const UINT dpi = GetDpiForSystem();
    RECT r{0, 0, LONG(kW * dpi / 96), LONG(kH * dpi / 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"Aero FrameGen", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                             r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    // Dark title bar on Windows 10 20H1+ / 11 (attribute 20 = DWMWA_USE_IMMERSIVE_DARK_MODE).
    using DwmSet = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
        if (auto set = reinterpret_cast<DwmSet>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
            BOOL on = TRUE;
            set(h, 20, &on, sizeof on);
        }
    ShowWindow(h, show);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    GdiplusShutdown(gtok);
    if (single) CloseHandle(single);
    return 0;
}
