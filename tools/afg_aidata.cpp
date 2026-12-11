// Dataset + evaluation tool for the AI blend model (afg/ai.hpp).
//
//   afg_aidata gen <out.bin> <scenes> <seed>   random layered scenes -> per-pixel samples
//   afg_aidata eval <model.bin>                classic vs AI PSNR on held-out scenes
//
// Scenes are procedural (no game assets): a moving background and 1-3 moving
// shapes with band-limited, blocky, striped or smooth textures, optional static
// HUD, rendered with 4x4 supersampling at any time t, so the true in-between
// frame is known exactly. Samples: 26 floats of model input (candidates and
// scalars, see AiSample) + the true colour.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "afg/ai.hpp"
#include "afg/framegen.hpp"
#include "scene.hpp"

using namespace afg;

namespace {

struct Layer {
    int shape;  // 0 full frame, 1 rectangle, 2 disc
    float cx, cy, hw, hh, vx, vy;
    int tex, seed;
    float cell;
};
struct RScene {
    int w, h;
    std::vector<Layer> layers;  // back to front
    bool hud;
    int hudSeed;
};

uint32_t hash3(int x, int y, int s) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u ^ uint32_t(s) * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    return h ^ (h >> 15);
}

float tex(const Layer& L, float x, float y, int ch) {
    switch (L.tex) {
        case 0: return test::texture(x, y, L.seed, ch);
        case 1: {  // blocky (voxel-game-like): flat cells with per-cell colour + slight noise
            const int cx = int(std::floor(x / L.cell)), cy = int(std::floor(y / L.cell));
            const uint32_t h = hash3(cx, cy, L.seed);
            const float base = float((h >> (8 * ch)) & 0xFF);
            const float n = float(hash3(int(std::floor(x / 2)), int(std::floor(y / 2)), L.seed + 7) & 31) - 16.f;
            return 40.f + base * 0.7f + n * 0.5f;
        }
        case 2: {  // stripes / fine pattern
            const float f = 0.08f + 0.05f * float(L.seed % 5);
            return 128.f + 90.f * std::sin(f * (x * (1 + ch * 0.2f) + y * 0.6f) + float(L.seed));
        }
        default: {  // smooth gradient + soft noise
            return 60.f + 120.f * (0.5f + 0.5f * std::sin(x * 0.01f + y * 0.013f + float(L.seed + ch))) +
                   float(hash3(int(x) / 4, int(y) / 4, L.seed) & 15);
        }
    }
}

bool inside(const Layer& L, float x, float y, float t) {
    if (L.shape == 0) return true;
    const float dx = x - (L.cx + L.vx * t), dy = y - (L.cy + L.vy * t);
    if (L.shape == 1) return std::fabs(dx) <= L.hw && std::fabs(dy) <= L.hh;
    return dx * dx / (L.hw * L.hw) + dy * dy / (L.hh * L.hh) <= 1.f;
}

ImageRGBA8 render(const RScene& s, float t) {
    ImageRGBA8 img(s.w, s.h);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            float acc[3] = {0, 0, 0};
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const float px = float(x) + (float(sx) + 0.5f) * 0.25f - 0.5f;
                    const float py = float(y) + (float(sy) + 0.5f) * 0.25f - 0.5f;
                    float c[3] = {0, 0, 0};
                    if (s.hud && px < 64 && py < 24) {
                        for (int ch = 0; ch < 3; ++ch) c[ch] = (int(px / 6) + int(py / 6)) % 2 ? 230.f : 30.f + 20.f * float(ch + s.hudSeed % 3);
                    } else {
                        for (int li = int(s.layers.size()) - 1; li >= 0; --li) {
                            const Layer& L = s.layers[size_t(li)];
                            if (!inside(L, px, py, t)) continue;
                            for (int ch = 0; ch < 3; ++ch) c[ch] = tex(L, px - L.vx * t, py - L.vy * t, ch);
                            break;
                        }
                    }
                    for (int ch = 0; ch < 3; ++ch) acc[ch] += c[ch];
                }
            uint8_t* o = img.at(x, y);
            for (int ch = 0; ch < 3; ++ch) o[ch] = test::to8(acc[ch] / 16.f);
            o[3] = 255;
        }
    return img;
}

RScene random_scene(std::mt19937& rng, int seedBase) {
    std::uniform_real_distribution<float> U(0.f, 1.f);
    RScene s;
    s.w = 320, s.h = 192;
    auto vel = [&](float maxv) {
        // mostly moderate motion, sometimes fast, sometimes static
        const float r = U(rng);
        const float m = r < 0.15f ? 0.f : (r < 0.8f ? maxv * 0.4f : maxv) * U(rng);
        const float a = U(rng) * 6.2831853f;
        return std::pair<float, float>{m * std::cos(a), m * std::sin(a)};
    };
    Layer bg{0, 0, 0, 0, 0, 0, 0, int(rng() % 4), seedBase + int(rng() % 1000), 6.f + U(rng) * 14.f};
    auto [bvx, bvy] = vel(24.f);
    bg.vx = bvx, bg.vy = bvy;
    s.layers.push_back(bg);
    const int n = 1 + int(rng() % 3);
    for (int i = 0; i < n; ++i) {
        Layer L{1 + int(rng() % 2), 30 + U(rng) * 260, 20 + U(rng) * 150, 8 + U(rng) * 40, 8 + U(rng) * 40, 0, 0,
                int(rng() % 4), seedBase + int(rng() % 1000), 4.f + U(rng) * 12.f};
        auto [vx, vy] = vel(40.f);
        L.vx = vx, L.vy = vy;
        s.layers.push_back(L);
    }
    s.hud = U(rng) < 0.3f;
    s.hudSeed = int(rng() % 7);
    return s;
}

struct Rec {
    float f[kAiCand * 3 + 5];
    float gt[3];
};

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 5 && std::string(argv[1]) == "gen") {
        const int scenes = std::atoi(argv[3]);
        std::mt19937 rng(uint32_t(std::atoi(argv[4])));
        std::uniform_real_distribution<float> U(0.f, 1.f);
        FILE* out = std::fopen(argv[2], "wb");
        if (!out) return 1;
        size_t total = 0, occl = 0;
        const Params prm = preset_params(3);
        for (int i = 0; i < scenes; ++i) {
            const RScene s = random_scene(rng, 5000);  // texture seeds >= 5000: disjoint from the tests
            const float t = U(rng) < 0.7f ? 0.5f : (U(rng) < 0.5f ? 0.25f : 0.75f);
            const ImageRGBA8 Z = render(s, -1.f), A = render(s, 0.f), B = render(s, 1.f), gt = render(s, t);
            CpuFrameGen g(prm);
            g.estimate(Z, A);
            const FlowField prev = g.flow();
            g.estimate(A, B, &prev);
            std::vector<Rec> recs;
            SynthHook hook = [&](int x, int y, const AiSample& smp) {
                if (x < 2 || y < 2 || x >= s.w - 2 || y >= s.h - 2) return;
                const bool hard = smp.w > 0.f || smp.err > 0.03f;
                if (U(rng) > (hard ? 0.5f : 0.03f)) return;
                Rec r;
                int k = 0;
                for (int c = 0; c < kAiCand; ++c)
                    for (int ch = 0; ch < 3; ++ch) r.f[k++] = smp.cand[c][ch];
                r.f[k++] = smp.t, r.f[k++] = smp.w, r.f[k++] = smp.err, r.f[k++] = smp.eA, r.f[k++] = smp.eB;
                const uint8_t* q = gt.at(x, y);
                r.gt[0] = q[0], r.gt[1] = q[1], r.gt[2] = q[2];
                recs.push_back(r);
                occl += hard;
            };
            synthesize(A, B, g.flow(), t, prm, nullptr, &hook);
            std::fwrite(recs.data(), sizeof(Rec), recs.size(), out);
            total += recs.size();
            if (i % 50 == 0) std::fprintf(stderr, "scene %d/%d, %zu samples (%zu hard)\n", i, scenes, total, occl);
        }
        std::fclose(out);
        std::printf("%zu samples, %zu hard\n", total, occl);
        return 0;
    }
    if (argc >= 3 && std::string(argv[1]) == "eval") {
        // Load a model file (raw floats in AiModel order) and compare with classic.
        static AiModel m;
        FILE* f = std::fopen(argv[2], "rb");
        if (!f || std::fread(&m, sizeof m, 1, f) != 1) return std::printf("bad model\n"), 1;
        std::fclose(f);
        Params classic = preset_params(3);
        auto run = [&](const ImageRGBA8& Z, const ImageRGBA8& A, const ImageRGBA8& B, const ImageRGBA8& gt, float t,
                       bool ai) {
            CpuFrameGen g(classic);
            g.estimate(Z, A);
            const FlowField prev = g.flow();
            g.estimate(A, B, &prev);
            if (!ai) return psnr(synthesize(A, B, g.flow(), t, classic), gt, 4);
            // Same pipeline, model from file instead of the compiled-in one.
            ImageRGBA8 out = synthesize(A, B, g.flow(), t, classic);
            static const float gate = std::getenv("AI_GATE") ? float(std::atof(std::getenv("AI_GATE"))) : -1.f;
            SynthHook hook = [&](int x, int y, const AiSample& s) {
                if (!(s.w > 0.f || s.err > gate)) return;
                float c[3];
                ai_blend(m, s, c);
                uint8_t* o = out.at(x, y);
                for (int k = 0; k < 3; ++k) o[k] = uint8_t(std::clamp(std::lround(c[k]), 0L, 255L));
            };
            synthesize(A, B, g.flow(), t, classic, nullptr, &hook);
            return psnr(out, gt, 4);
        };
        double sc = 0, sa = 0;
        int n = 0;
        auto report = [&](const char* name, double c, double a) {
            std::printf("  %-26s Hyper %6.2f dB   Hyper+AI %6.2f dB   %+5.2f\n", name, c, a, a - c);
            sc += c, sa += a, ++n;
        };
        // 1) the unit-test scenes (texture seeds 0/3, square object): never trained on
        struct TS {
            const char* name;
            test::Scene s;
        };
        std::vector<TS> ts;
        ts.push_back({"test: default", test::Scene{}});
        TS f2{"test: fast object", test::Scene{}};
        f2.s.bg_vx = 15, f2.s.bg_vy = -7, f2.s.fg_vx = -30, f2.s.fg_vy = 14;
        ts.push_back(f2);
        TS f3{"test: still background", test::Scene{}};
        f3.s.bg_vx = 0, f3.s.bg_vy = 0, f3.s.fg_vx = 20, f3.s.fg_vy = 0;
        ts.push_back(f3);
        TS f4{"test: faster object", f2.s};
        f4.s.fg_vx = -44, f4.s.fg_vy = 20, f4.s.fg_size = 40;
        ts.push_back(f4);
        TS f5{"test: 640x360", test::Scene{}};
        f5.s.w = 640, f5.s.h = 360, f5.s.bg_vx = 12, f5.s.bg_vy = 4, f5.s.fg_vx = -26, f5.s.fg_vy = 10, f5.s.fg_size = 90,
        f5.s.fg_x0 = 260, f5.s.fg_y0 = 120;
        ts.push_back(f5);
        for (auto& c : ts) {
            const auto Z = test::render(c.s, -1.f), A = test::render(c.s, 0.f), B = test::render(c.s, 1.f),
                       gt = test::render(c.s, 0.5f);
            report(c.name, run(Z, A, B, gt, 0.5f, false), run(Z, A, B, gt, 0.5f, true));
        }
        // 2) random scenes from a different seed range than training
        std::mt19937 rng(424242);
        double hc = 0, ha = 0;
        const int H = 40;
        for (int i = 0; i < H; ++i) {
            const RScene s = random_scene(rng, 90000);
            const auto Z = render(s, -1.f), A = render(s, 0.f), B = render(s, 1.f), gt = render(s, 0.5f);
            hc += run(Z, A, B, gt, 0.5f, false), ha += run(Z, A, B, gt, 0.5f, true);
        }
        report("held-out random (mean of 40)", hc / H, ha / H);
        std::printf("  mean over all: %+.2f dB\n", (sa - sc) / n);
        return 0;
    }
    std::printf("usage: afg_aidata gen <out.bin> <scenes> <seed> | eval <model.bin>\n");
    return 1;
}
