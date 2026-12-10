// GPU vs CPU parity: the Vulkan engine must produce the same motion field and
// (near) the same pixels as the CPU reference, on the same inputs.
#include <cmath>
#include <cstdio>
#include <string>

#include "afg/framegen.hpp"
#include "afg_vk/context.hpp"
#include "afg_vk/engine.hpp"
#include "check.hpp"
#include "scene.hpp"

using namespace afg;
using namespace afg::test;

static vkx::Context* g_ctx = nullptr;

static void parity(const Scene& s, float t, double min_gpu_vs_cpu_psnr) {
    const auto A = render(s, 0.f), B = render(s, 1.f), gt = render(s, t);
    CpuFrameGen cpu;
    cpu.estimate(A, B);
    const auto cpuOut = cpu.generate(t);

    vkx::FrameGenEngine eng;
    std::string err;
    CHECK_MSG(eng.init(*g_ctx, s.w, s.h, Params{}, &err), "%s", err.c_str());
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

TEST(gpu_matches_cpu_odd_size_multi_phase) {
    Scene s;
    s.w = 301;  // odd sizes exercise edge clamping in ingest/down
    s.h = 173;
    s.bg_vx = -20;
    s.bg_vy = 9;
    parity(s, 0.25f, 45.0);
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
