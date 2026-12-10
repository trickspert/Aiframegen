// Analytic test scenes: band-limited procedural textures, so sub-pixel motion
// has an exact ground truth at any time t.
#pragma once
#include <cmath>
#include <cstdint>

#include "afg/image.hpp"

namespace afg::test {

struct Wave {
    float fx, fy, ph, amp;
};

// Sum of plane waves with a natural-image-like 1/f spectrum (most energy at
// low frequency, highest component 0.15 cycles/px => no aliasing at L0).
inline float texture(float x, float y, int seed, int channel) {
    static const Wave waves[10] = {
        {0.004f, 0.003f, 0.3f, 34.f},   {-0.006f, 0.009f, 1.1f, 30.f}, {0.013f, -0.008f, 1.9f, 24.f},
        {0.019f, 0.021f, 2.6f, 18.f},   {-0.031f, 0.017f, 0.7f, 14.f}, {0.012f, -0.043f, 4.1f, 11.f},
        {0.061f, 0.037f, 5.3f, 8.f},    {-0.072f, 0.081f, 3.3f, 6.f},  {0.118f, -0.052f, 2.2f, 4.f},
        {-0.097f, -0.113f, 0.9f, 3.f}};
    float v = 128.f;
    const float k = 6.2831853f;
    for (int i = 0; i < 10; ++i) {
        const Wave& w = waves[i];
        // Rotate/flip per seed so different textures are decorrelated.
        const float fx = (seed % 2) ? w.fy : w.fx, fy = (seed % 2) ? -w.fx : w.fy;
        const float ph = w.ph * float(1 + seed) + 1.7f * float(channel) * float(i % 3 + 1);
        v += w.amp * std::sin(k * (fx * x + fy * y) + ph);
    }
    return v;
}

struct Scene {
    int w = 256, h = 192;
    float bg_vx = 6.f, bg_vy = 2.f;        // background velocity, px per unit time
    bool fg = true;
    float fg_x0 = 70.f, fg_y0 = 60.f;      // foreground square position at t=0
    float fg_vx = -14.f, fg_vy = 8.f;
    float fg_size = 56.f;
    bool hud = true;                       // static HUD box (top-left), must stay crisp
    int bg_seed = 0, fg_seed = 3;
};

inline uint8_t to8(float v) { return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : std::lround(v))); }

// Renders the scene at time t with 4x4 supersampling for smooth edges.
inline ImageRGBA8 render(const Scene& s, float t) {
    ImageRGBA8 img(s.w, s.h);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            float acc[3] = {0, 0, 0};
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const float px = float(x) + (float(sx) + 0.5f) * 0.25f - 0.5f;
                    const float py = float(y) + (float(sy) + 0.5f) * 0.25f - 0.5f;
                    float c[3];
                    const float fx = s.fg_x0 + s.fg_vx * t, fy = s.fg_y0 + s.fg_vy * t;
                    const bool inHud = s.hud && px < 48.f && py < 20.f;
                    const bool inFg = s.fg && px >= fx && px < fx + s.fg_size && py >= fy && py < fy + s.fg_size;
                    for (int ch = 0; ch < 3; ++ch) {
                        if (inHud)
                            c[ch] = (int(px) / 4 + int(py) / 4) % 2 ? 240.f : 20.f;
                        else if (inFg)
                            c[ch] = texture(px - fx, py - fy, s.fg_seed, ch);
                        else
                            c[ch] = texture(px - s.bg_vx * t, py - s.bg_vy * t, s.bg_seed, ch);
                        acc[ch] += c[ch];
                    }
                }
            uint8_t* o = img.at(x, y);
            o[0] = to8(acc[0] / 16.f);
            o[1] = to8(acc[1] / 16.f);
            o[2] = to8(acc[2] / 16.f);
            o[3] = 255;
        }
    return img;
}

}  // namespace afg::test
