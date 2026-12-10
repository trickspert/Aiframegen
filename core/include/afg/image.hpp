// Aero Frame Gen (AFG) - image containers and sampling helpers.
// Pixel-centre convention: integer coordinates address texel centres.
// All out-of-range reads clamp to the edge, identically on CPU and GPU.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace afg {

struct ImageRGBA8 {
    int w = 0, h = 0;
    std::vector<uint8_t> px;  // w*h*4, row-major, tightly packed

    ImageRGBA8() = default;
    ImageRGBA8(int width, int height) : w(width), h(height), px(size_t(width) * height * 4, 0) {}

    uint8_t* at(int x, int y) { return &px[(size_t(y) * w + x) * 4]; }
    const uint8_t* at(int x, int y) const { return &px[(size_t(y) * w + x) * 4]; }

    const uint8_t* clamped(int x, int y) const {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        return at(x, y);
    }
};

// Single-channel float plane (luma pyramid level).
struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;

    Plane() = default;
    Plane(int width, int height) : w(width), h(height), v(size_t(width) * height, 0.f) {}

    float at(int x, int y) const {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        return v[size_t(y) * w + x];
    }
    float& ref(int x, int y) { return v[size_t(y) * w + x]; }

    // Bilinear sample with clamp-to-edge. Matches shaders/common.glsl sample_plane().
    float bilinear(float x, float y) const {
        const float fx0 = std::floor(x), fy0 = std::floor(y);
        const int x0 = int(fx0), y0 = int(fy0);
        const float fx = x - fx0, fy = y - fy0;
        const float a = at(x0, y0), b = at(x0 + 1, y0);
        const float c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
        const float top = a + (b - a) * fx;
        const float bot = c + (d - c) * fx;
        return top + (bot - top) * fy;
    }
};

struct RGBf {
    float r = 0, g = 0, b = 0;
};

// Bilinear RGB fetch in 0..255 units. Matches shaders/synth.comp fetch_rgb().
inline RGBf bilinear_rgb(const ImageRGBA8& img, float x, float y) {
    const float fx0 = std::floor(x), fy0 = std::floor(y);
    const int x0 = int(fx0), y0 = int(fy0);
    const float fx = x - fx0, fy = y - fy0;
    const uint8_t* p00 = img.clamped(x0, y0);
    const uint8_t* p10 = img.clamped(x0 + 1, y0);
    const uint8_t* p01 = img.clamped(x0, y0 + 1);
    const uint8_t* p11 = img.clamped(x0 + 1, y0 + 1);
    RGBf o;
    float* dst[3] = {&o.r, &o.g, &o.b};
    for (int c = 0; c < 3; ++c) {
        const float top = float(p00[c]) + (float(p10[c]) - float(p00[c])) * fx;
        const float bot = float(p01[c]) + (float(p11[c]) - float(p01[c])) * fx;
        *dst[c] = top + (bot - top) * fy;
    }
    return o;
}

inline float luma8(const uint8_t* p) {
    return (0.299f * float(p[0]) + 0.587f * float(p[1]) + 0.114f * float(p[2])) * (1.0f / 255.0f);
}

}  // namespace afg
