// CPU reference tests: motion recovery, interpolation quality vs. naive blend,
// HUD preservation, scene-cut fallback and frame pacing.
#include <cmath>
#include <cstdio>
#include <vector>

#include "afg/framegen.hpp"
#include "afg/pacer.hpp"
#include "check.hpp"
#include "scene.hpp"

using namespace afg;
using namespace afg::test;

static double psnr_region(const ImageRGBA8& a, const ImageRGBA8& b, int x0, int y0, int x1, int y1) {
    double se = 0;
    size_t n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            for (int c = 0; c < 3; ++c) {
                const double d = double(a.at(x, y)[c]) - double(b.at(x, y)[c]);
                se += d * d;
                ++n;
            }
    return se == 0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 * double(n) / se);
}

TEST(pyramid_dims_and_values) {
    ImageRGBA8 img(10, 6);
    for (auto& v : img.px) v = 255;
    auto pyr = build_pyramid(img, 2);
    CHECK(pyr[0].w == 5 && pyr[0].h == 3);
    CHECK(pyr[1].w == 2 && pyr[1].h == 1);
    CHECK(std::fabs(pyr[1].at(1, 0) - 1.0f) < 1e-5f);
    CHECK(auto_levels(1920, 1080) == 5);
    CHECK(auto_levels(256, 192) == 3);
}

TEST(bilateral_search_recovers_global_translation) {
    Scene s;
    s.fg = false;
    s.hud = false;
    s.bg_vx = 12.f;  // full-res px per frame => half-motion at L0 = 12/4 = 3
    s.bg_vy = -8.f;  // => -2
    const auto A = render(s, 0.f), B = render(s, 1.f);
    CpuFrameGen fg;
    fg.estimate(A, B);
    const auto& f = fg.flow();
    int good = 0;
    for (int by = 1; by < f.gh - 1; ++by)
        for (int bx = 1; bx < f.gw - 1; ++bx) {
            const Vec2 u = f.at(bx, by);
            if (std::fabs(u.x - 3.f) <= 0.5f && std::fabs(u.y + 2.f) <= 0.5f) ++good;
        }
    const int interior = (f.gw - 2) * (f.gh - 2);
    CHECK_MSG(good >= interior * 9 / 10, "good=%d of %d", good, interior);
    CHECK_MSG(fg.mean_cost() < 0.02f, "mean cost %.4f", fg.mean_cost());
}

TEST(interpolation_beats_blend_on_moving_scene) {
    Scene s;  // background + occluding foreground + static HUD
    const auto A = render(s, 0.f), B = render(s, 1.f), gt = render(s, 0.5f);
    CpuFrameGen fg;
    fg.estimate(A, B);
    SynthStats st;
    const auto mid = fg.generate(0.5f, &st);
    const double p_fg = psnr(mid, gt, 4);
    const double p_bl = psnr(linear_blend(A, B, 0.5f), gt, 4);
    std::printf("  PSNR framegen=%.2f dB blend=%.2f dB fallback=%.1f%%\n", p_fg, p_bl, st.fallback_fraction * 100);
    CHECK(!st.scene_cut);
    // Residual error sits on anti-aliased pixels that mix a static and a moving
    // layer (HUD border) and on the occlusion band; no single vector fixes those.
    CHECK_MSG(p_fg > p_bl + 4.0, "framegen %.2f vs blend %.2f", p_fg, p_bl);
    CHECK_MSG(p_fg > 30.0, "framegen %.2f", p_fg);
}

TEST(large_motion_is_tracked) {
    Scene s;
    s.fg = false;
    s.hud = false;
    s.bg_vx = 44.f;
    s.bg_vy = 20.f;
    const auto A = render(s, 0.f), B = render(s, 1.f), gt = render(s, 0.5f);
    CpuFrameGen fg;
    fg.estimate(A, B);
    const auto mid = fg.generate(0.5f);
    const double p = psnr(mid, gt, 32);  // borders reveal unseen content
    std::printf("  PSNR large motion=%.2f dB (blend %.2f)\n", p, psnr(linear_blend(A, B, 0.5f), gt, 32));
    CHECK_MSG(p > 32.0, "psnr %.2f", p);
}

TEST(non_half_phase_for_multi_frame) {
    Scene s;
    s.fg = false;
    const auto A = render(s, 0.f), B = render(s, 1.f);
    CpuFrameGen fg;
    fg.estimate(A, B);
    for (float t : {0.25f, 0.75f}) {
        const double p = psnr(fg.generate(t), render(s, t), 8);
        std::printf("  t=%.2f PSNR=%.2f dB\n", t, p);
        CHECK_MSG(p > 30.0, "t=%.2f psnr %.2f", t, p);
    }
}

TEST(static_hud_stays_sharp) {
    Scene s;
    s.bg_vx = 10.f;
    const auto A = render(s, 0.f), B = render(s, 1.f);
    CpuFrameGen fg;
    fg.estimate(A, B);
    const auto mid = fg.generate(0.5f);
    const double p = psnr_region(mid, A, 0, 0, 44, 16);  // HUD interior is identical in A, B and truth
    std::printf("  HUD PSNR=%.2f dB\n", p);
    CHECK_MSG(p > 30.0, "hud psnr %.2f", p);
}

TEST(scene_cut_duplicates_nearest_frame) {
    Scene s1, s2;
    s2.bg_seed = 5;
    s2.fg = false;
    s2.hud = false;
    const auto A = render(s1, 0.f), B = render(s2, 0.f);
    CpuFrameGen fg;
    fg.estimate(A, B);
    SynthStats st;
    const auto early = fg.generate(0.3f, &st);
    CHECK_MSG(st.scene_cut, "mean cost %.4f", fg.mean_cost());
    CHECK(early.px == A.px);
    const auto late = fg.generate(0.7f);
    CHECK(late.px == B.px);
}

TEST(pacer_interpolates_between_steady_frames) {
    PacerConfig c;
    c.margin_ns = 0;
    Pacer p(c);
    const int64_t I = 16'666'667;  // 60 fps source
    for (uint64_t i = 0; i < 4; ++i) CHECK(p.on_source_frame(i, int64_t(i) * I));
    CHECK(std::llabs(p.interval_ns() - I) < 1000);
    // Display at 120 Hz: a point between source frames 2 and 3, minus one interval of delay.
    FramePlan fp = p.plan(3 * I + I / 2);
    CHECK(fp.kind == FramePlan::Generated);
    CHECK(fp.a_id == 2 && fp.b_id == 3);
    CHECK(std::fabs(fp.t - 0.5f) < 0.01f);
    fp = p.plan(4 * I);  // exactly on a source frame
    CHECK(fp.kind == FramePlan::Real && fp.a_id == 3);
}

TEST(pacer_never_extrapolates_and_rejects_bad_time) {
    Pacer p;
    CHECK(p.on_source_frame(1, 1000));
    CHECK(!p.on_source_frame(2, 1000));
    CHECK(p.on_source_frame(2, 17'000'000));
    const FramePlan fp = p.plan(int64_t(1e12));
    CHECK(fp.kind == FramePlan::Real && fp.a_id == 2);
    CHECK(p.plan(0).kind == FramePlan::Real);
}

TEST(pacer_ignores_stalls_in_cadence) {
    Pacer p;
    const int64_t I = 25'000'000;  // 40 fps
    int64_t t = 0;
    uint64_t id = 0;
    for (int i = 0; i < 40; ++i) p.on_source_frame(id++, t += I);
    p.on_source_frame(id++, t += 900'000'000);  // loading hitch
    CHECK_MSG(std::llabs(p.interval_ns() - I) < I / 10, "interval %lld", (long long)p.interval_ns());
}

TEST(pacer_realtime_simulation_60_to_120) {
    // Game at 60 fps with jitter, frames usable 8 ms after their capture
    // timestamp, display at 120 Hz. Mirrors the Android render loop: plan(now)
    // with margin = measured latency + 2 ms.
    Pacer p;
    const int64_t I = 16'666'667, P = 8'333'333, L = 8'000'000;
    p.set_margin(L + 2'000'000);
    p.set_display_period(P);
    int64_t nextCapture = 0;
    uint64_t id = 0;
    int gen = 0, real = 0, none = 0;
    float lastT = -1;
    int evenPhase = 0;
    std::vector<std::pair<int64_t, int64_t>> pending;  // (ready time, capture ts)
    for (int64_t now = 0; now < 2'000'000'000; now += P) {
        // Deliver frames whose processing finished before `now`.
        while (nextCapture <= now) {
            const int64_t jitter = (int64_t(id * 7919) % 2'000'001) - 1'000'000;  // +-1 ms
            pending.push_back({nextCapture + L, nextCapture + jitter});
            nextCapture += I;
            ++id;
        }
        static uint64_t fid = 0;
        for (auto it = pending.begin(); it != pending.end();)
            if (it->first <= now) {
                p.on_source_frame(fid++, it->second);
                it = pending.erase(it);
            } else
                ++it;
        if (now < 200'000'000) continue;  // warm-up
        const FramePlan fp = p.plan(now);
        if (fp.kind == FramePlan::Generated) {
            ++gen;
            if (std::fabs(fp.t - 0.5f) < 1e-6f) ++evenPhase;
            lastT = fp.t;
        } else if (fp.kind == FramePlan::Real)
            ++real;
        else
            ++none;
    }
    std::printf("  lock x%d: generated %d (at t=0.5: %d), real %d, none %d\n", p.lock_factor(), gen, evenPhase, real, none);
    CHECK(none == 0);
    CHECK(p.lock_factor() == 2);
    // Phase-locked 2x: alternate real and generated frames, generated exactly at 0.5.
    CHECK_MSG(std::abs(gen - real) <= (gen + real) / 10, "gen %d real %d", gen, real);
    CHECK(evenPhase == gen);
    CHECK(std::fabs(lastT - 0.5f) < 1e-6f);
}

int main() { return afg::test::run_all(); }
