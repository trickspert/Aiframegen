// CPU reference tests: motion recovery, interpolation quality vs. naive blend,
// HUD preservation, scene-cut fallback and frame pacing.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "afg/frame_store.hpp"
#include "afg/framegen.hpp"
#include "afg/pacer.hpp"
#include "afg/post.hpp"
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

TEST(fast_object_moving_against_background) {
    // A 56 px object moving 33 px/frame against a background moving the other
    // way. Default settings: better than blending, not yet clean (known limit).
    // With the optional smoothness cap the object itself is tracked exactly.
    Scene s;
    s.bg_vx = 15, s.bg_vy = -7, s.fg_vx = -30, s.fg_vy = 14;
    const ImageRGBA8 A = render(s, 0.f), B = render(s, 1.f), gt = render(s, 0.5f);
    const int x0 = int(s.fg_x0 + s.fg_vx * 0.5f) + 6, y0 = int(s.fg_y0 + s.fg_vy * 0.5f) + 6;
    const int x1 = x0 + int(s.fg_size) - 12, y1 = y0 + int(s.fg_size) - 12;
    const double blend = psnr(linear_blend(A, B, 0.5f), gt, 4);
    CpuFrameGen def;
    def.estimate(A, B);
    const ImageRGBA8 o1 = def.generate(0.5f);
    Params capped;
    capped.lambda_cap = 0.015f;
    CpuFrameGen cap(capped);
    cap.estimate(A, B);
    const ImageRGBA8 o2 = cap.generate(0.5f);
    std::printf("  default: frame %.2f dB | lambda_cap 0.015: frame %.2f dB, object interior %.2f dB | blend %.2f\n",
                psnr(o1, gt, 4), psnr(o2, gt, 4), psnr_region(o2, gt, x0, y0, x1, y1), blend);
    CHECK(psnr(o1, gt, 4) > blend + 2.5);
    CHECK(psnr_region(o2, gt, x0, y0, x1, y1) > 40.0);
    CHECK(psnr(o2, gt, 4) > 27.5);
}

TEST(hyper_preset_improves_hard_motion) {
    // Hyper = quarter-pel + 5x5 synth candidates + temporal predictors from the
    // previous pair. Must not lose on the default scene, must win on hard motion.
    struct C {
        const char* name;
        Scene s;
        double min_gain;
    } cases[3];
    cases[0] = {"default", Scene{}, -0.1};
    cases[1] = {"fast object", Scene{}, 2.0};
    cases[1].s.bg_vx = 15, cases[1].s.bg_vy = -7, cases[1].s.fg_vx = -30, cases[1].s.fg_vy = 14;
    cases[2] = {"still background", Scene{}, 5.0};
    cases[2].s.bg_vx = 0, cases[2].s.bg_vy = 0, cases[2].s.fg_vx = 20, cases[2].s.fg_vy = 0;
    for (const C& c : cases) {
        const auto Z = render(c.s, -1.f), A = render(c.s, 0.f), B = render(c.s, 1.f), gt = render(c.s, 0.5f);
        CpuFrameGen classic;
        classic.estimate(A, B);
        CpuFrameGen hyper(preset_params(3));
        hyper.estimate(Z, A);
        const FlowField prev = hyper.flow();
        hyper.estimate(A, B, &prev);
        const double a = psnr(classic.generate(0.5f), gt, 4), b = psnr(hyper.generate(0.5f), gt, 4);
        std::printf("  %-16s classic %.2f dB  hyper %.2f dB\n", c.name, a, b);
        CHECK(b >= a + c.min_gain);
    }
}

TEST(ai_preset_beats_hyper_on_unseen_scenes) {
    // The learned blend was trained on random layered scenes with texture seeds
    // >= 5000; these test scenes (seeds 0/3, square object) were never seen.
    Scene a, b, c;
    b.bg_vx = 15, b.bg_vy = -7, b.fg_vx = -30, b.fg_vy = 14;
    c.bg_vx = 0, c.bg_vy = 0, c.fg_vx = 20, c.fg_vy = 0;
    for (const Scene& s : {a, b, c}) {
        const auto Z = render(s, -1.f), A = render(s, 0.f), B = render(s, 1.f), gt = render(s, 0.5f);
        double db[2];
        for (int k = 0; k < 2; ++k) {
            CpuFrameGen g(preset_params(3 + k));
            g.estimate(Z, A);
            const FlowField prev = g.flow();
            g.estimate(A, B, &prev);
            db[k] = psnr(g.generate(0.5f), gt, 4);
        }
        std::printf("  hyper %.2f dB  ai %.2f dB  (%+.2f)\n", db[0], db[1], db[1] - db[0]);
        CHECK(db[1] > db[0] + 0.1);
    }
}

TEST(post_off_is_identity) {
    const ImageRGBA8 a = render(Scene{}, 0.3f);
    const ImageRGBA8 o = post_process(a, a.w, a.h, look_preset(0, false));
    CHECK(o.px == a.px);
}

TEST(aero_sr_beats_bilinear_upscale) {
    // Render a "native" frame, box-downscale it 2x (what reduced-resolution
    // capture sees), upscale back and compare with the native frame.
    Scene s;
    s.w = 384, s.h = 256;
    const ImageRGBA8 native = render(s, 0.f);
    ImageRGBA8 small(s.w / 2, s.h / 2);
    for (int y = 0; y < small.h; ++y)
        for (int x = 0; x < small.w; ++x)
            for (int k = 0; k < 4; ++k)
                small.at(x, y)[k] = uint8_t((native.at(2 * x, 2 * y)[k] + native.at(2 * x + 1, 2 * y)[k] +
                                             native.at(2 * x, 2 * y + 1)[k] + native.at(2 * x + 1, 2 * y + 1)[k] + 2) / 4);
    const double bil = psnr(post_process(small, s.w, s.h, look_preset(0, false)), native, 4);
    const double sr = psnr(post_process(small, s.w, s.h, look_preset(0, true)), native, 4);
    std::printf("  2x upscale vs native: bilinear %.2f dB, Aero SR %.2f dB\n", bil, sr);
    CHECK(sr > bil + 0.5);
}

TEST(look_presets_change_the_image_but_keep_it_sane) {
    const ImageRGBA8 a = render(Scene{}, 0.f);
    for (int look = 1; look <= 4; ++look) {
        const ImageRGBA8 o = post_process(a, a.w, a.h, look_preset(look, false));
        double mean_in = 0, mean_out = 0;
        for (size_t i = 0; i < a.px.size(); i += 4)
            mean_in += a.px[i] + a.px[i + 1] + a.px[i + 2], mean_out += o.px[i] + o.px[i + 1] + o.px[i + 2];
        const double d = psnr(o, a);
        std::printf("  look %d: %.2f dB from source, brightness %+.1f%%\n", look, d, 100.0 * (mean_out / mean_in - 1.0));
        CHECK(d < 45.0);                                  // visibly different
        CHECK(std::fabs(mean_out / mean_in - 1.0) < 0.2);  // no wild exposure shift
    }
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

// ---------------------------------------------------------------------------
// End-to-end pacing simulation that mirrors the Android presenter: a game
// renders at `game_fps`, the virtual display composes at `vd_hz` (repeats are
// duplicates), a serial ingest worker takes `ingest_ms` per capture and only
// ever grabs the newest one, and a `display_hz` render loop shows whatever
// FrameStore/resolve() allow. Capture timestamps can carry an offset (some
// producers stamp the expected present time, i.e. the future).
struct SimResult {
    int gen = 0, real = 0, none = 0, degraded = 0, backwards = 0, lock = 0;
    int old_policy_gen = 0;  // what the first APK did: only the newest pair
    double gen_pct() const { return 100.0 * gen / std::max(1, gen + real + none); }
};

static SimResult simulate(double game_fps, double vd_hz, double ingest_ms, double display_hz, double ts_offset_ms,
                          double seconds = 4.0) {
    const int64_t ms = 1'000'000;
    const int64_t P = int64_t(1e9 / display_hz), VD = int64_t(1e9 / vd_hz), G = int64_t(1e9 / game_fps);
    const int64_t cost = int64_t(ingest_ms * ms), off = int64_t(ts_offset_ms * ms), end = int64_t(seconds * 1e9);
    Pacer pacer;
    pacer.set_display_period(P);
    FrameStore fs;
    std::vector<int64_t> ts_of(1, 0);  // id -> pacer timestamp
    SimResult r;
    double lat_ema = 0;
    // Virtual display compositions: one per VD vsync, content = newest game frame.
    struct Cap { int64_t avail, ts; int64_t frame; };
    std::vector<Cap> caps;
    for (int64_t t = 0; t < end; t += VD) {
        const int64_t frame = t / G;  // newest game frame finished by t
        caps.push_back({t + 2 * ms, frame * G + off, frame});
    }
    size_t next_cap = 0;
    int64_t busy_until = 0, last_frame = -1;
    bool in_flight = false;
    Cap cur{};
    uint64_t next_id = 1;
    double last_content = -1e30;
    for (int64_t now = 0; now < end; now += P / 4) {
        // Ingest worker.
        if (in_flight && now >= busy_until) {
            in_flight = false;
            const double lat = double(busy_until - cur.ts);
            lat_ema = lat_ema == 0 ? lat : lat_ema + 0.1 * (lat - lat_ema);
            pacer.set_margin(int64_t(lat_ema) + 2 * ms);
            if (cur.frame == last_frame) {
                fs.discard();
            } else {
                last_frame = cur.frame;
                const uint64_t id = next_id++;
                fs.commit(id);
                ts_of.push_back(cur.ts);
                if (!pacer.on_source_frame(id, cur.ts)) { pacer.reset(); fs.reset(); pacer.on_source_frame(id, cur.ts); }
            }
        }
        if (!in_flight) {
            size_t pick = SIZE_MAX;
            while (next_cap < caps.size() && caps[next_cap].avail <= now) pick = next_cap++;  // acquireLatest
            if (pick != SIZE_MAX) {
                cur = caps[pick];
                fs.begin();
                in_flight = true;
                busy_until = now + cost;
            }
        }
        // Display refresh.
        if (now % P >= P / 4 || now < 300 * ms) continue;
        const FramePlan plan = pacer.plan(now);
        const Resolved rs = resolve(plan, fs);
        if (plan.kind == FramePlan::Generated) {
            // First APK: 3 slots / 2 pairs, generate only from the newest pair.
            if (plan.b_id == fs.newest_id() && fs.pair_of(plan.a_id, plan.b_id) >= 0) r.old_policy_gen++;
        }
        r.degraded += rs.degraded;
        double content;
        if (rs.kind == Resolved::Generated) {
            ++r.gen;
            content = double(ts_of[rs.id_a]) + rs.t * double(ts_of[rs.id_b] - ts_of[rs.id_a]);
        } else if (rs.kind == Resolved::Real) {
            ++r.real;
            content = double(ts_of[rs.id_a]);
        } else {
            ++r.none;
            continue;
        }
        if (content < last_content - 1.0) ++r.backwards;
        last_content = std::max(last_content, content);
    }
    r.lock = pacer.lock_factor();
    std::printf("  game %.0f fps, ingest %.1f ms, display %.0f Hz, ts %+.0f ms: gen %.1f%% (first APK policy %.1f%%), "
                "degraded %d, backwards %d, lock x%d\n",
                game_fps, ingest_ms, display_hz, ts_offset_ms, r.gen_pct(),
                100.0 * r.old_policy_gen / std::max(1, r.gen + r.real + r.none), r.degraded, r.backwards, r.lock);
    return r;
}

TEST(frame_store_keeps_previous_pair) {
    FrameStore fs;
    for (uint64_t id = 1; id <= 3; ++id) {
        fs.begin();
        fs.commit(id);
    }
    CHECK(fs.pair_of(1, 2) >= 0 && fs.pair_of(2, 3) >= 0);
    CHECK(fs.slot_of(1) >= 0 && fs.slot_of(2) >= 0 && fs.slot_of(3) >= 0);
    fs.begin();    // a duplicate uses the spare slot/pair: nothing visible is lost
    fs.discard();
    CHECK(fs.pair_of(1, 2) >= 0 && fs.pair_of(2, 3) >= 0 && fs.slot_of(1) >= 0);
    fs.begin();
    fs.commit(4);  // spare slot
    CHECK(fs.pair_of(1, 2) >= 0 && fs.pair_of(2, 3) >= 0 && fs.pair_of(3, 4) >= 0);
    fs.begin();    // frame 5 takes frame 1's slot and the (1,2) pair
    CHECK(fs.slot_of(1) < 0 && fs.pair_of(1, 2) < 0);
    CHECK(fs.pair_of(2, 3) >= 0 && fs.pair_of(3, 4) >= 0);  // usable while 5 is processed
    fs.commit(5);
    const auto& p = fs.pair(fs.pair_of(4, 5));
    CHECK(p.slot_a == fs.slot_of(4) && p.slot_b == fs.slot_of(5));
    CHECK(fs.slot_or_nearest(1) == fs.slot_of(2));  // too old: oldest held
}

TEST(pipeline_sim_60fps_game_120hz) {
    const SimResult r = simulate(60, 120, 3.0, 120, 0);
    CHECK(r.backwards == 0);
    CHECK(r.none == 0);
    CHECK_MSG(r.gen_pct() > 45.0, "gen %.1f%%", r.gen_pct());
    CHECK(r.lock == 2);
}

TEST(pipeline_sim_slow_ingest_drops_frames) {
    // The first on-device run: ingest ~19.5 ms, so captures get dropped.
    const SimResult r = simulate(60, 120, 19.5, 120, 0);
    CHECK(r.backwards == 0);
    CHECK_MSG(r.gen_pct() > 40.0, "gen %.1f%%", r.gen_pct());
}

TEST(pipeline_sim_40fps_game_with_duplicates) {
    const SimResult r = simulate(40, 120, 3.0, 120, 0);
    CHECK(r.backwards == 0);
    CHECK_MSG(r.gen_pct() > 55.0, "gen %.1f%%", r.gen_pct());
    CHECK(r.lock == 3);
}

TEST(pipeline_sim_future_timestamps) {
    const SimResult r = simulate(60, 120, 3.0, 120, 12.0);
    CHECK(r.backwards == 0);
    CHECK_MSG(r.gen_pct() > 45.0, "gen %.1f%%", r.gen_pct());
}

int main() { return afg::test::run_all(); }
