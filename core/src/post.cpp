#include "afg/post.hpp"

#include <algorithm>
#include <cmath>

#include "afg/neural_look.hpp"

namespace afg {

PostParams look_preset(int look, bool aero_sr) {
    PostParams p;
    p.upscale = aero_sr ? 1 : 0;
    p.sharpen = aero_sr ? 0.25f : 0.f;
    switch (look) {
        case 1:  // Natural
            p.clarity = 0.25f, p.hdr = 0.2f, p.contrast = 0.1f, p.vibrance = 0.15f, p.sharpen = std::max(p.sharpen, 0.2f);
            break;
        case 2:  // Vivid
            p.clarity = 0.35f, p.hdr = 0.25f, p.contrast = 0.25f, p.vibrance = 0.4f, p.sharpen = std::max(p.sharpen, 0.3f);
            break;
        case 3:  // Cinematic
            p.clarity = 0.2f, p.hdr = 0.35f, p.contrast = 0.3f, p.vibrance = 0.1f, p.warmth = 0.5f, p.bloom = 0.25f,
            p.vignette = 0.25f;
            break;
        case 4:  // Photoreal: local tone mapping + contact-shadow depth + highlight shine, gentle grade
            p.clarity = 0.2f, p.hdr = 0.4f, p.shadows = 0.5f, p.shine = 0.35f, p.contrast = 0.12f, p.vibrance = 0.2f,
            p.warmth = 0.15f, p.bloom = 0.1f, p.vignette = 0.08f, p.sharpen = std::max(p.sharpen, 0.3f);
            break;
        case 5:  // Neural: the learned photoreal transform, plus a little shadow depth
            p.neural = 1.f, p.shadows = 0.2f, p.sharpen = std::max(p.sharpen, 0.25f);
            break;
        default: break;
    }
    return p;
}

namespace {
struct C3 {
    float r, g, b;
};
inline C3 px(const ImageRGBA8& s, int x, int y) {
    const uint8_t* q = s.clamped(x, y);
    return {float(q[0]) / 255.f, float(q[1]) / 255.f, float(q[2]) / 255.f};
}
inline C3 bilinear(const ImageRGBA8& s, float x, float y) {
    const float fx0 = std::floor(x), fy0 = std::floor(y);
    const int x0 = int(fx0), y0 = int(fy0);
    const float fx = x - fx0, fy = y - fy0;
    const C3 a = px(s, x0, y0), b = px(s, x0 + 1, y0), c = px(s, x0, y0 + 1), d = px(s, x0 + 1, y0 + 1);
    auto l = [&](float A, float B, float C, float D) {
        const float top = A + (B - A) * fx, bot = C + (D - C) * fx;
        return top + (bot - top) * fy;
    };
    return {l(a.r, b.r, c.r, d.r), l(a.g, b.g, c.g, d.g), l(a.b, b.b, c.b, d.b)};
}
inline void crw(float f, float w[4]) {
    w[0] = f * (-0.5f + f * (1.f - 0.5f * f));
    w[1] = 1.f + f * f * (-2.5f + 1.5f * f);
    w[2] = f * (0.5f + f * (2.f - 1.5f * f));
    w[3] = f * f * (-0.5f + 0.5f * f);
}
inline C3 bicubic(const ImageRGBA8& s, float x, float y) {
    const float fx0 = std::floor(x), fy0 = std::floor(y);
    const int x0 = int(fx0), y0 = int(fy0);
    float wx[4], wy[4];
    crw(x - fx0, wx);
    crw(y - fy0, wy);
    float acc[3] = {0, 0, 0}, lo[3] = {1, 1, 1}, hi[3] = {0, 0, 0};
    for (int j = 0; j < 4; ++j) {
        float row[3] = {0, 0, 0};
        for (int i = 0; i < 4; ++i) {
            const C3 q = px(s, x0 - 1 + i, y0 - 1 + j);
            row[0] += q.r * wx[i], row[1] += q.g * wx[i], row[2] += q.b * wx[i];
            if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
                lo[0] = std::min(lo[0], q.r), lo[1] = std::min(lo[1], q.g), lo[2] = std::min(lo[2], q.b);
                hi[0] = std::max(hi[0], q.r), hi[1] = std::max(hi[1], q.g), hi[2] = std::max(hi[2], q.b);
            }
        }
        for (int k = 0; k < 3; ++k) acc[k] += row[k] * wy[j];
    }
    return {std::clamp(acc[0], lo[0], hi[0]), std::clamp(acc[1], lo[1], hi[1]), std::clamp(acc[2], lo[2], hi[2])};
}
inline float lum(const C3& c) { return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b; }
inline float sat01(float v) { return std::clamp(v, 0.f, 1.f); }
}  // namespace

PostGrid post_grid(const ImageRGBA8& src, const PostParams& p) {
    PostGrid g;
    g.gw = (src.w + kPostCell - 1) / kPostCell;
    g.gh = (src.h + kPostCell - 1) / kPostCell;
    std::vector<float> raw(size_t(g.gw) * g.gh * 4, 0.f);
    const float inv = 1.f / std::max(1.f - p.bloom_thr, 1e-3f);
    for (int cy = 0; cy < g.gh; ++cy)
        for (int cx = 0; cx < g.gw; ++cx) {
            float s[4] = {0, 0, 0, 0};
            for (int j = 0; j < kPostCell; ++j)
                for (int i = 0; i < kPostCell; ++i) {
                    const C3 c = px(src, cx * kPostCell + i, cy * kPostCell + j);
                    s[0] += std::max(c.r - p.bloom_thr, 0.f) * inv;
                    s[1] += std::max(c.g - p.bloom_thr, 0.f) * inv;
                    s[2] += std::max(c.b - p.bloom_thr, 0.f) * inv;
                    s[3] += lum(c);
                }
            for (int k = 0; k < 4; ++k) raw[(size_t(cy) * g.gw + cx) * 4 + k] = s[k] * (1.f / float(kPostCell * kPostCell));
        }
    static const float kW[5] = {1.f / 16, 4.f / 16, 6.f / 16, 4.f / 16, 1.f / 16};
    g.v.assign(raw.size(), 0.f);
    for (int cy = 0; cy < g.gh; ++cy)
        for (int cx = 0; cx < g.gw; ++cx) {
            float s[4] = {0, 0, 0, 0};
            for (int j = 0; j < 5; ++j)
                for (int i = 0; i < 5; ++i) {
                    const int x = std::clamp(cx + i - 2, 0, g.gw - 1), y = std::clamp(cy + j - 2, 0, g.gh - 1);
                    const float w = kW[i] * kW[j];
                    for (int k = 0; k < 4; ++k) s[k] += raw[(size_t(y) * g.gw + x) * 4 + k] * w;
                }
            for (int k = 0; k < 4; ++k) g.v[(size_t(cy) * g.gw + cx) * 4 + k] = s[k];
        }
    return g;
}

ImageRGBA8 post_process(const ImageRGBA8& src, int dw, int dh, const PostParams& p) {
    ImageRGBA8 out(dw, dh);
    const bool grid = p.needs_grid();
    PostGrid g;
    if (grid) g = post_grid(src, p);
    nl::Grid ng;
    const nl::Model& nm = p.neural_model ? *static_cast<const nl::Model*>(p.neural_model) : nl::phone_model();
    if (p.neural > 0.f) {
        int lw, lh;
        const auto lo = nl::low_res(src, nm.cfg, lw, lh);
        ng = nl::predict_grid(nm, lo, lw, lh);
    }
    const float kx = float(src.w) / float(dw), ky = float(src.h) / float(dh);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            const float sx = (float(x) + 0.5f) * kx - 0.5f, sy = (float(y) + 0.5f) * ky - 0.5f;
            C3 c = p.upscale ? bicubic(src, sx, sy) : bilinear(src, sx, sy);
            if (p.sharpen > 0.f) {
                const C3 n = bilinear(src, sx, sy - 1.f), s = bilinear(src, sx, sy + 1.f);
                const C3 e = bilinear(src, sx + 1.f, sy), w = bilinear(src, sx - 1.f, sy);
                auto sh = [&](float cc, float a, float b, float d, float f) {
                    const float mn = std::min({cc, a, b, d, f}), mx = std::max({cc, a, b, d, f});
                    return std::clamp(cc + p.sharpen * (4.f * cc - a - b - d - f) * 0.25f, mn, mx);
                };
                c = {sh(c.r, n.r, s.r, e.r, w.r), sh(c.g, n.g, s.g, e.g, w.g), sh(c.b, n.b, s.b, e.b, w.b)};
            }
            if (p.neural > 0.f) {
                const float in[3] = {c.r, c.g, c.b};
                float o[3];
                nl::apply(nm, ng, (float(x) + 0.5f) / float(dw), (float(y) + 0.5f) / float(dh), in, o);
                c = {c.r + (o[0] - c.r) * p.neural, c.g + (o[1] - c.g) * p.neural, c.b + (o[2] - c.b) * p.neural};
            }
            float G[4] = {0, 0, 0, 0.5f};
            if (grid) {
                const float gx = (sx + 0.5f) / float(kPostCell) - 0.5f, gy = (sy + 0.5f) / float(kPostCell) - 0.5f;
                const float fgx = std::floor(gx), fgy = std::floor(gy);
                const int ix = int(fgx), iy = int(fgy);
                const float fx = gx - fgx, fy = gy - fgy;
                auto at = [&](int xx, int yy, int k) {
                    xx = std::clamp(xx, 0, g.gw - 1), yy = std::clamp(yy, 0, g.gh - 1);
                    return g.v[(size_t(yy) * g.gw + xx) * 4 + k];
                };
                for (int k = 0; k < 3; ++k) {  // bloom: plain bilinear (glow is meant to spread)
                    const float top = at(ix, iy, k) + (at(ix + 1, iy, k) - at(ix, iy, k)) * fx;
                    const float bot = at(ix, iy + 1, k) + (at(ix + 1, iy + 1, k) - at(ix, iy + 1, k)) * fx;
                    G[k] = top + (bot - top) * fy;
                }
                // Local mean: joint-bilateral upsampling. Cells whose mean is far from this
                // pixel's luma (the other side of a strong edge) get little weight, so
                // clarity / local tone mapping do not paint halos around dark objects on sky.
                const float L = lum(c);
                const float wb[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
                const float m[4] = {at(ix, iy, 3), at(ix + 1, iy, 3), at(ix, iy + 1, 3), at(ix + 1, iy + 1, 3)};
                float ws = 0, acc = 0;
                for (int k = 0; k < 4; ++k) {
                    const float d = (m[k] - L) * (1.f / kPostRangeSigma);
                    const float w = wb[k] * std::exp(-0.5f * d * d) + 1e-6f * wb[k];
                    ws += w, acc += w * m[k];
                }
                G[3] = acc / ws;
            }
            if (p.clarity != 0.f) {
                const float d = p.clarity * (lum(c) - G[3]);
                c = {c.r + d, c.g + d, c.b + d};
            }
            if (p.hdr != 0.f) {
                const float gain = std::clamp(1.f + p.hdr * (0.5f - G[3]), 0.6f, 1.6f);
                c = {c.r * gain, c.g * gain, c.b * gain};
            }
            if (p.shadows != 0.f || p.shine != 0.f) {
                const float L = lum(c), d = L - G[3];
                const float k = 1.f - p.shadows * std::clamp(-2.f * d, 0.f, 0.6f);
                const float s = p.shine * std::max(d, 0.f) * L;
                c = {c.r * k + s, c.g * k + s, c.b * k + s};
            }
            c = {sat01(c.r), sat01(c.g), sat01(c.b)};
            if (p.contrast != 0.f) {
                auto s = [&](float v) { return v + (v * v * (3.f - 2.f * v) - v) * p.contrast; };
                c = {s(c.r), s(c.g), s(c.b)};
            }
            if (p.vibrance != 0.f) {
                const float l = lum(c);
                const float sat = std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b});
                const float k = 1.f + p.vibrance * (1.f - sat);
                c = {l + (c.r - l) * k, l + (c.g - l) * k, l + (c.b - l) * k};
            }
            if (p.warmth != 0.f) c = {c.r * (1.f + 0.08f * p.warmth), c.g, c.b * (1.f - 0.08f * p.warmth)};
            if (p.bloom != 0.f) c = {c.r + p.bloom * G[0], c.g + p.bloom * G[1], c.b + p.bloom * G[2]};
            if (p.vignette != 0.f) {
                const float u = (float(x) + 0.5f) / float(dw) * 2.f - 1.f, v = (float(y) + 0.5f) / float(dh) * 2.f - 1.f;
                const float k = 1.f - p.vignette * 0.5f * (u * u + v * v);
                c = {c.r * k, c.g * k, c.b * k};
            }
            uint8_t* o = out.at(x, y);
            o[0] = uint8_t(std::clamp(std::floor(c.r * 255.f + 0.5f), 0.f, 255.f));
            o[1] = uint8_t(std::clamp(std::floor(c.g * 255.f + 0.5f), 0.f, 255.f));
            o[2] = uint8_t(std::clamp(std::floor(c.b * 255.f + 0.5f), 0.f, 255.f));
            o[3] = 255;
        }
    return out;
}

}  // namespace afg
