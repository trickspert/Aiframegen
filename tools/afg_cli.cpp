// afg_cli - offline frame interpolation for testing on real captures.
//
//   afg_cli A.ppm B.ppm out_prefix [--n 2|3|4] [--gpu] [--bench N]
//   afg_cli --demo out_prefix [--gpu]      (synthetic scene incl. ground truth)
//
// Writes out_prefix_<k>.ppm for k = 1..n-1 (phases k/n between A and B),
// plus out_prefix_flow.ppm, a colour visualisation of the motion field.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "../tools/ppm.hpp"
#include "afg/framegen.hpp"
#include "scene.hpp"
#ifdef AFG_HAVE_VK
#include "afg_vk/context.hpp"
#include "afg_vk/engine.hpp"
#endif

using namespace afg;

static ImageRGBA8 flow_vis(const FlowField& f, int scale) {
    ImageRGBA8 o(f.gw * scale, f.gh * scale);
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x) {
            const Vec2 u = f.at(x / scale, y / scale);
            uint8_t* p = o.at(x, y);
            p[0] = uint8_t(std::clamp(128 + int(u.x * 12), 0, 255));
            p[1] = uint8_t(std::clamp(128 + int(u.y * 12), 0, 255));
            p[2] = uint8_t(std::clamp(int(f.cost[size_t(y / scale) * f.gw + x / scale] * 2000), 0, 255));
            p[3] = 255;
        }
    return o;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s A.ppm B.ppm out_prefix [--n N] [--gpu] [--bench K]\n       %s --demo out_prefix [--gpu]\n",
                     argv[0], argv[0]);
        return 2;
    }
    ImageRGBA8 A, B, truth;
    std::string prefix;
    int argi;
    const bool demo = std::strcmp(argv[1], "--demo") == 0;
    if (demo) {
        test::Scene s;
        s.w = 640;
        s.h = 360;
        s.fg_x0 = 260;
        s.fg_y0 = 120;
        s.fg_size = 110;
        s.bg_vx = 18;
        s.bg_vy = 6;
        A = test::render(s, 0.f);
        B = test::render(s, 1.f);
        truth = test::render(s, 0.5f);
        prefix = argv[2];
        argi = 3;
        write_ppm(prefix + "_A.ppm", A);
        write_ppm(prefix + "_B.ppm", B);
        write_ppm(prefix + "_truth.ppm", truth);
    } else {
        if (argc < 4 || !read_ppm(argv[1], A) || !read_ppm(argv[2], B) || A.w != B.w || A.h != B.h) {
            std::fprintf(stderr, "failed to read inputs (P6 PPM, same size)\n");
            return 1;
        }
        prefix = argv[3];
        argi = 4;
    }
    int n = 2, bench = 0;
    bool gpu = false;
    for (int i = argi; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--n") && i + 1 < argc) n = std::clamp(std::atoi(argv[++i]), 2, 8);
        else if (!std::strcmp(argv[i], "--gpu")) gpu = true;
        else if (!std::strcmp(argv[i], "--bench") && i + 1 < argc) bench = std::atoi(argv[++i]);
    }

    using clk = std::chrono::steady_clock;
    if (!gpu) {
        CpuFrameGen fg;
        const auto t0 = clk::now();
        fg.estimate(A, B);
        const auto t1 = clk::now();
        std::printf("cpu estimate: %.1f ms, mean cost %.4f\n", std::chrono::duration<double, std::milli>(t1 - t0).count(),
                    fg.mean_cost());
        write_ppm(prefix + "_flow.ppm", flow_vis(fg.flow(), 8));
        for (int k = 1; k < n; ++k) {
            SynthStats st;
            const auto img = fg.generate(float(k) / float(n), &st);
            write_ppm(prefix + "_" + std::to_string(k) + ".ppm", img);
            std::printf("phase %d/%d: fallback %.1f%%%s\n", k, n, st.fallback_fraction * 100, st.scene_cut ? " (scene cut)" : "");
            if (demo && 2 * k == n)
                std::printf("PSNR vs truth: framegen %.2f dB, blend %.2f dB\n", psnr(img, truth, 4),
                            psnr(linear_blend(A, B, 0.5f), truth, 4));
        }
        return 0;
    }
#ifdef AFG_HAVE_VK
    vkx::Context ctx;
    std::string err;
    if (!ctx.init_headless(&err)) {
        std::fprintf(stderr, "vulkan: %s\n", err.c_str());
        return 1;
    }
    std::printf("device: %s\n", ctx.device_name().c_str());
    vkx::FrameGenEngine eng;
    if (!eng.init(ctx, A.w, A.h, Params{}, &err)) {
        std::fprintf(stderr, "engine: %s\n", err.c_str());
        return 1;
    }
    eng.upload(ctx, 0, A);
    eng.upload(ctx, 1, B);
    for (int k = 1; k < n; ++k) {
        ImageRGBA8 out;
        eng.run(ctx, 0, 1, float(k) / float(n), out);
        write_ppm(prefix + "_" + std::to_string(k) + ".ppm", out);
        if (demo && 2 * k == n) std::printf("PSNR vs truth (gpu): %.2f dB\n", psnr(out, truth, 4));
    }
    if (bench > 0) {
        ImageRGBA8 out;
        const auto t0 = clk::now();
        for (int i = 0; i < bench; ++i) eng.run(ctx, 0, 1, 0.5f, out, /*readback=*/false);
        const auto t1 = clk::now();
        std::printf("gpu: %.2f ms per estimate+synth (%d runs, %s)\n",
                    std::chrono::duration<double, std::milli>(t1 - t0).count() / bench, bench, ctx.device_name().c_str());
    }
    return 0;
#else
    std::fprintf(stderr, "built without Vulkan\n");
    return 1;
#endif
}
