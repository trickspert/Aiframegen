#include "games.hpp"

#include <algorithm>
#include <cwctype>

#include "platform.hpp"

namespace afgw {

const std::vector<GameInfo>& known_games() {
    // The overlay never touches a game's process or memory, so it is the mode
    // for games with anti-cheat (Roblox Hyperion, Easy Anti-Cheat, ...).
    static const std::vector<GameInfo> g = {
        {L"RobloxPlayerBeta.exe", nullptr, L"Roblox", L"overlay (anti-cheat safe)"},
        {L"Windows10Universal.exe", L"Roblox", L"Roblox (Store)", L"overlay (anti-cheat safe)"},
        {L"javaw.exe", L"Minecraft", L"Minecraft Java", L"overlay, or the Aero mod for depth-based quality"},
        {L"java.exe", L"Minecraft", L"Minecraft Java", L"overlay, or the Aero mod for depth-based quality"},
        {L"Minecraft.Windows.exe", nullptr, L"Minecraft Bedrock", L"overlay"},
        {L"RocketLeague.exe", nullptr, L"Rocket League", L"overlay; use Borderless window mode"},
        {L"FortniteClient-Win64-Shipping.exe", nullptr, L"Fortnite", L"overlay; use Windowed Fullscreen"},
        {L"cs2.exe", nullptr, L"Counter-Strike 2", L"overlay; adds latency, not for ranked"},
        {L"eldenring.exe", nullptr, L"Elden Ring", L"overlay; great fit (60 fps cap)"},
        {L"GenshinImpact.exe", nullptr, L"Genshin Impact", L"overlay"},
        {L"Terraria.exe", nullptr, L"Terraria", L"overlay (60 fps game)"},
        {L"Stardew Valley.exe", nullptr, L"Stardew Valley", L"overlay (60 fps game)"},
        {L"GTA5.exe", nullptr, L"GTA V", L"overlay; use Windowed Borderless"},
        {L"RDR2.exe", nullptr, L"Red Dead Redemption 2", L"overlay; use Windowed Borderless"},
        {L"bsapp.exe", nullptr, L"Brawl Stars (emulator)", L"overlay"},
        {L"HD-Player.exe", nullptr, L"BlueStacks (Android games)", L"overlay"},
        {L"dnplayer.exe", nullptr, L"LDPlayer (Android games)", L"overlay"},
    };
    return g;
}

static bool ieq(const std::wstring& a, const wchar_t* b) {
    const size_t n = wcslen(b);
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; ++i)
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    return true;
}

const GameInfo* match_game(const std::wstring& exe, const std::wstring& title) {
    for (const GameInfo& g : known_games())
        if (ieq(exe, g.exe) && (!g.title_hint || title.find(g.title_hint) != std::wstring::npos)) return &g;
    return nullptr;
}

std::vector<WindowEntry> list_windows(HWND exclude) {
    struct Ctx {
        HWND exclude;
        std::vector<WindowEntry> out;
    } ctx{exclude, {}};
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (h == c->exclude || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
            if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
            wchar_t t[256];
            if (GetWindowTextW(h, t, 256) <= 0) return TRUE;
            RECT r;
            if (!client_rect_screen(h, r)) return TRUE;
            WindowEntry e{h, t, window_exe(h), L"", nullptr};
            if (ieq(e.exe, L"explorer.exe") || ieq(e.exe, L"AeroFrameGen.exe") || ieq(e.exe, L"TextInputHost.exe"))
                return TRUE;
            e.game = match_game(e.exe, e.title);
            e.label = e.game ? std::wstring(e.game->name) + L"  —  " + e.title : e.title + L"  (" + e.exe + L")";
            c->out.push_back(std::move(e));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    std::stable_sort(ctx.out.begin(), ctx.out.end(),
                     [](const WindowEntry& a, const WindowEntry& b) { return (a.game != nullptr) > (b.game != nullptr); });
    return ctx.out;
}

}  // namespace afgw
