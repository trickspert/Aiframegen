// GPU vs CPU parity: the Vulkan engine must produce the same motion field and
// (near) the same pixels as the CPU reference, on the same inputs.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>

#include "afg/framegen.hpp"
#include "afg/pacer.hpp"
#include "afg/neural_look.hpp"
#include "afg/post.hpp"
#include "afg_vk/context.hpp"
#include "afg_vk/engine.hpp"
#include "check.hpp"
#include "scene.hpp"

using namespace afg;
using namespace afg::test;

static vkx::Context* g_ctx = nullptr;

static void parity(const Scene& s, float t, double min_gpu_vs_cpu_psnr, const Params& prm = Params{}) {
    const auto A = render(s, 0.f), B = render(s, 1.f), gt = render(s, t);
    CpuFrameGen cpu(prm);
    cpu.estimate(A, B);
    const auto cpuOut = cpu.generate(t);

    vkx::FrameGenEngine eng;
    std::string err;
    CHECK_MSG(eng.init(*g_ctx, s.w, s.h, prm, &err), "%s", err.c_str());
    // Use non-trivial slots to exercise ring indexing.
    CHECK(eng.upload(*g_ctx, 2, A));
    CHECK(eng.upload(*g_ctx, 0, B));
    ImageRGBA8 gpuOut;
    CHECK(eng.run(*g_ctx, 2, 0, t, gpuOut));
    FlowField gf;
    CHECK(eng.download_flow(*g_ctx, gf));

    const FlowField& cf = cpu.flow();
    int same = 0;
    for (size_t i = 0; i < cf.u.size(); ++i)
        if (std::fabs(cf.u[i].x - gf.u[i].x) < 1e-4f && std::fabs(cf.u[i].y - gf.u[i].y) < 1e-4f) ++same;
    const double agree = double(same) / double(cf.u.size());
    const double pg = psnr(gpuOut, cpuOut), pgt = psnr(gpuOut, gt, 4), pct = psnr(cpuOut, gt, 4);
    std::printf("  %dx%d t=%.2f: vectors agree %.1f%%, gpu-vs-cpu %.2f dB, gpu-vs-truth %.2f dB (cpu %.2f dB)\n", s.w, s.h,
                t, agree * 100, pg, pgt, pct);
    CHECK_MSG(agree > 0.97, "agreement %.3f", agree);
    CHECK_MSG(pg > min_gpu_vs_cpu_psnr, "gpu vs cpu %.2f", pg);
    CHECK_MSG(pgt > pct - 0.5, "gpu %.2f cpu %.2f", pgt, pct);
    eng.destroy(*g_ctx);
}

TEST(gpu_matches_cpu_default_scene) { parity(Scene{}, 0.5f, 45.0); }

TEST(gpu_matches_cpu_fast_object) {
    Scene s;
    s.bg_vx = 15, s.bg_vy = -7, s.fg_vx = -30, s.fg_vy = 14;
    parity(s, 0.5f, 45.0);
    Params capped;  // the optional smoothness cap must match too
    capped.lambda_cap = 0.015f;
    parity(s, 0.5f, 45.0, capped);
}

TEST(gpu_matches_cpu_odd_size_multi_phase) {
    Scene s;
    s.w = 301;  // odd sizes exercise edge clamping in ingest/down
    s.h = 173;
    s.bg_vx = -20;
    s.bg_vy = 9;
    parity(s, 0.25f, 45.0);
}

// Quality presets (quarter-pel + 5x5 synth candidates) on GPU == CPU.
TEST(gpu_matches_cpu_quality_preset) {
    Scene s;
    s.bg_vx = 0.6f, s.bg_vy = 0.3f, s.fg_vx = 1.3f, s.fg_vy = -0.7f;  // sub-pixel motion: qpel matters
    parity(s, 0.5f, 45.0, preset_params(2));
    parity(Scene{}, 0.5f, 45.0, preset_params(2));
}

// Hyper: temporal predictors from the previous pair (projected on the GPU with
// atomics) must give the CPU's field exactly, over a 3-frame sequence.
TEST(gpu_matches_cpu_hyper_temporal_sequence) {
    for (int which = 0; which < 2; ++which) {
        Scene s;
        if (which == 0) s.bg_vx = 0, s.bg_vy = 0, s.fg_vx = 20, s.fg_vy = 0;  // object over a still background
        else s.bg_vx = 15, s.bg_vy = -7, s.fg_vx = -30, s.fg_vy = 14;         // fast object against moving bg
        const Params prm = preset_params(3);
        const auto Z = render(s, -1.f), A = render(s, 0.f), B = render(s, 1.f), gt = render(s, 0.5f);
        CpuFrameGen cpu(prm);
        cpu.estimate(Z, A);
        const FlowField prev = cpu.flow();
        cpu.estimate(A, B, &prev);
        const auto cpuOut = cpu.generate(0.5f);
        CpuFrameGen classic;
        classic.estimate(A, B);
        const double classicDb = psnr(classic.generate(0.5f), gt, 4);

        vkx::FrameGenEngine eng;
        std::string err;
        CHECK_MSG(eng.init(*g_ctx, s.w, s.h, prm, &err), "%s", err.c_str());
        CHECK(eng.upload(*g_ctx, 3, Z));
        CHECK(eng.upload(*g_ctx, 1, A));
        CHECK(eng.upload(*g_ctx, 2, B));
        ImageRGBA8 tmp, gpuOut;
        CHECK(eng.run(*g_ctx, 3, 1, 0.5f, tmp, false, 2, -1));  // pair 2: Z->A
        CHECK(eng.run(*g_ctx, 1, 2, 0.5f, gpuOut, true, 0, 2));  // pair 0: A->B, temporal from pair 2
        FlowField gf;
        CHECK(eng.download_flow(*g_ctx, gf, 0));
        int same = 0;
        const FlowField& cf = cpu.flow();
        for (size_t i = 0; i < cf.u.size(); ++i)
            if (std::fabs(cf.u[i].x - gf.u[i].x) < 1e-4f && std::fabs(cf.u[i].y - gf.u[i].y) < 1e-4f) ++same;
        const double agree = double(same) / double(cf.u.size());
        const double gvc = psnr(gpuOut, cpuOut), gvt = psnr(gpuOut, gt, 4);
        std::printf("  %s: vectors agree %.1f%%, gpu-vs-cpu %.2f dB, hyper %.2f dB vs classic %.2f dB\n",
                    which == 0 ? "still bg" : "fast obj", 100.0 * agree, gvc, gvt, classicDb);
        CHECK(agree > 0.999);
        CHECK(gvc > 45.0);
        CHECK(gvt > classicDb + 0.5);
        eng.destroy(*g_ctx);
    }
}

// Post passes (Aero SR upscale + every look preset) on GPU == CPU, from a ring
// layer and from the generated frame.
TEST(gpu_post_matches_cpu) {
    Scene s;
    s.w = 200, s.h = 120;
    const auto A = render(s, 0.f), B = render(s, 1.f);
    vkx::FrameGenEngine eng;
    std::string err;
    CHECK_MSG(eng.init(*g_ctx, s.w, s.h, Params{}, &err), "%s", err.c_str());
    CHECK(eng.upload(*g_ctx, 1, A));
    CHECK(eng.upload(*g_ctx, 2, B));
    ImageRGBA8 gen;
    CHECK(eng.run(*g_ctx, 1, 2, 0.5f, gen));
    struct Case {
        int look;
        bool sr;
        int dw, dh;
        int layer;
    } cases[] = {{0, false, 200, 120, 1}, {0, true, 300, 180, 1}, {1, false, 200, 120, -1}, {2, true, 333, 201, 2},
                 {3, true, 300, 180, -1}, {4, true, 400, 240, 1}, {5, false, 200, 120, 1}, {5, true, 300, 180, -1}};
    for (const Case& c : cases) {
        const PostParams pp = look_preset(c.look, c.sr);
        const ImageRGBA8& src = c.layer < 0 ? gen : (c.layer == 1 ? A : B);
        const ImageRGBA8 cpu = post_process(src, c.dw, c.dh, pp);
        ImageRGBA8 gpu;
        CHECK(eng.post(*g_ctx, c.layer, pp, c.dw, c.dh, gpu));
        int maxd = 0;
        for (size_t i = 0; i < cpu.px.size(); ++i) maxd = std::max(maxd, std::abs(int(cpu.px[i]) - int(gpu.px[i])));
        const double db = psnr(gpu, cpu);
        std::printf("  look %d sr %d %dx%d from %s: gpu-vs-cpu %.2f dB, max diff %d (changed %.2f dB from source)\n", c.look,
                    c.sr ? 1 : 0, c.dw, c.dh, c.layer < 0 ? "generated" : "ring", db, maxd,
                    c.dw == src.w ? psnr(cpu, src) : 0.0);
        CHECK(db > 50.0);
        CHECK(maxd <= 2);
    }
    eng.destroy(*g_ctx);
}

// AI preset: the learned blend in synth.comp must match afg::ai_blend.
TEST(gpu_matches_cpu_ai_preset) {
    Scene s;
    s.bg_vx = 15, s.bg_vy = -7, s.fg_vx = -30, s.fg_vy = 14;
    Params prm = preset_params(4);
    prm.temporal = 0;  // single pair here; temporal is covered by the hyper sequence test
    parity(s, 0.5f, 45.0, prm);
    parity(Scene{}, 0.5f, 45.0, prm);
}

// PC "XL" network size (wider, 16 bins, 512x256 input): GPU == CPU with any weights.
TEST(gpu_neural_xl_matches_cpu) {
    static nl::Model m;
    m.cfg.ch[0] = 16, m.cfg.ch[1] = 32, m.cfg.ch[2] = 64, m.cfg.ch[3] = 128;
    m.cfg.feat = 128, m.cfg.nb = 16, m.cfg.lw = 512, m.cfg.lh = 256;
    m.L = nl::make_layout(m.cfg);
    m.w.assign(size_t(m.L.total), 0.f);
    uint32_t r = 12345;
    for (float& v : m.w) {
        r = r * 1664525u + 1013904223u;
        v = (float((r >> 8) & 0xFFFF) / 65535.f - 0.5f) * 0.08f;
    }
    for (int k = 0; k < 12; ++k)  // fuse bias ~ identity affine so the output is a picture
        for (int z = 0; z < 16; ++z) m.w[size_t(m.L.fuse.b + k * 16 + z)] = (k == 0 || k == 5 || k == 10) ? 1.f : 0.f;
    Scene s;
    s.w = 320, s.h = 180;
    const auto A = render(s, 0.f);
    vkx::FrameGenEngine eng;
    std::string err;
    CHECK_MSG(eng.init(*g_ctx, s.w, s.h, Params{}, &err), "%s", err.c_str());
    CHECK(eng.load_neural(*g_ctx, m));
    CHECK(eng.upload(*g_ctx, 1, A));
    PostParams pp;
    pp.neural = 1.f;
    pp.neural_model = &m;
    const ImageRGBA8 cpu = post_process(A, s.w, s.h, pp);
    ImageRGBA8 gpu;
    CHECK(eng.post(*g_ctx, 1, pp, s.w, s.h, gpu));
    int maxd = 0;
    for (size_t i = 0; i < cpu.px.size(); ++i) maxd = std::max(maxd, std::abs(int(cpu.px[i]) - int(gpu.px[i])));
    std::printf("  xl: gpu-vs-cpu %.2f dB, max diff %d, changed %.2f dB from source\n", psnr(gpu, cpu), maxd, psnr(cpu, A));
    CHECK(maxd <= 2);
    eng.destroy(*g_ctx);
}

TEST(gpu_pairs_and_stats_readback) {
    Scene s;
    const auto A = render(s, 0.f), B = render(s, 1.f);
    vkx::FrameGenEngine eng;
    std::string err;
    CHECK(eng.init(*g_ctx, s.w, s.h, Params{}, &err));
    CHECK(eng.upload(*g_ctx, 0, A));
    CHECK(eng.upload(*g_ctx, 1, B));
    CHECK(eng.upload(*g_ctx, 2, B));  // duplicate capture
    VkCommandBuffer cb = g_ctx->begin_once();
    eng.cmd_estimate(cb, 0, 1, 0);
    eng.cmd_readback_stats(cb, 0);
    eng.cmd_estimate(cb, 1, 2, 1);
    eng.cmd_readback_stats(cb, 1);
    CHECK(g_ctx->submit_once(cb));
    const auto real = eng.read_stats(0), dup = eng.read_stats(1);
    CpuFrameGen cpu;
    cpu.estimate(A, B);
    std::printf("  real pair: cost %.4f zcost %.4f max %.4f score %.3f (cpu cost %.4f) | dup pair: max zcost %.5f\n",
                real.mean_cost, real.mean_zcost, real.max_zcost, real.scene_score, cpu.mean_cost(), dup.max_zcost);
    CHECK(std::fabs(real.mean_cost - cpu.mean_cost()) < 1e-3f);
    CHECK(!is_duplicate(real.max_zcost));
    CHECK(is_duplicate(dup.max_zcost));
    // Pair 1 must not have clobbered pair 0: synth from pair 0 still matches CPU.
    cb = g_ctx->begin_once();
    eng.cmd_synth(cb, 0, 1, 0.5f, false, 0);
    CHECK(g_ctx->submit_once(cb));
    ImageRGBA8 o;
    CHECK(eng.download_output(*g_ctx, o));
    CHECK_MSG(psnr(o, cpu.generate(0.5f)) > 60.0, "psnr %.2f", psnr(o, cpu.generate(0.5f)));
    eng.destroy(*g_ctx);
}

TEST(gpu_small_change_is_not_a_duplicate) {
    // Static scene where only a 6x6 px "cursor" changes: must count as a new frame.
    Scene s;
    s.fg = false;
    s.bg_vx = s.bg_vy = 0;
    auto A = render(s, 0.f), B = A;
    for (int y = 100; y < 106; ++y)
        for (int x = 150; x < 156; ++x) B.at(x, y)[0] = B.at(x, y)[1] = B.at(x, y)[2] = 255;
    vkx::FrameGenEngine eng;
    std::string err;
    CHECK(eng.init(*g_ctx, s.w, s.h, Params{}, &err));
    CHECK(eng.upload(*g_ctx, 0, A));
    CHECK(eng.upload(*g_ctx, 1, B));
    VkCommandBuffer cb = g_ctx->begin_once();
    eng.cmd_estimate(cb, 0, 1, 0);
    eng.cmd_readback_stats(cb, 0);
    CHECK(g_ctx->submit_once(cb));
    const auto st = eng.read_stats(0);
    std::printf("  cursor-only change: mean zcost %.6f max zcost %.5f\n", st.mean_zcost, st.max_zcost);
    CHECK(!is_duplicate(st.max_zcost));
    eng.destroy(*g_ctx);
}

TEST(gpu_scene_cut) {
    Scene s1, s2;
    s2.bg_seed = 5;
    s2.fg = false;
    s2.hud = false;
    const auto A = render(s1, 0.f), B = render(s2, 0.f);
    vkx::FrameGenEngine eng;
    std::string err;
    CHECK(eng.init(*g_ctx, s1.w, s1.h, Params{}, &err));
    CHECK(eng.upload(*g_ctx, 0, A));
    CHECK(eng.upload(*g_ctx, 1, B));
    ImageRGBA8 o;
    CHECK(eng.run(*g_ctx, 0, 1, 0.3f, o));
    CHECK(o.px == A.px);
    eng.destroy(*g_ctx);
}

int main() {
    vkx::Context ctx;
    std::string err;
    if (!ctx.init_headless(&err)) {
        std::printf("SKIP: no Vulkan device (%s)\n", err.c_str());
        return 0;
    }
    std::printf("device: %s\n", ctx.device_name().c_str());
    g_ctx = &ctx;
    return afg::test::run_all();
}
