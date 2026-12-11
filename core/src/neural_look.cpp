#include "afg/neural_look.hpp"

#include <algorithm>
#include <cmath>

namespace afg::nl {

namespace {
const float kWeights[] = {
#include "neural_look_weights.inc"
};

Layout make_layout() {
    Layout L;
    int off = 0;
    auto add = [&](int cin, int cout, int k) {
        Layer l{cin, cout, k, off, 0};
        off += cout * cin * (k ? k * k : 1);
        l.b = off;
        off += cout;
        return l;
    };
    L.c1 = add(3, 8, 3), L.c2 = add(8, 16, 3), L.c3 = add(16, 32, 3), L.c4 = add(32, 64, 3);
    L.l1 = add(64, 64, 3), L.l2 = add(64, 64, 3);
    L.g1 = add(64, 64, 3), L.g2 = add(64, 64, 3);
    L.f1 = add(64, 64, 0), L.f2 = add(64, 64, 0);
    L.fuse = add(64, kCoeffs * kBins, 1);
    L.gw1 = add(3, 8, 0), L.gw2 = add(8, 1, 0);
    L.total = off;
    return L;
}

// 3x3 conv, padding 1, stride s (PyTorch semantics), CHW.
std::vector<float> conv3(const std::vector<float>& w, const Layer& l, const std::vector<float>& in, int iw, int ih, int s,
                         bool relu, int& ow, int& oh) {
    ow = (iw - 1) / s + 1, oh = (ih - 1) / s + 1;
    std::vector<float> out(size_t(l.cout) * ow * oh);
    for (int o = 0; o < l.cout; ++o)
        for (int y = 0; y < oh; ++y)
            for (int x = 0; x < ow; ++x) {
                float a = w[size_t(l.b + o)];
                for (int c = 0; c < l.cin; ++c)
                    for (int ky = 0; ky < 3; ++ky) {
                        const int yy = y * s + ky - 1;
                        if (yy < 0 || yy >= ih) continue;
                        for (int kx = 0; kx < 3; ++kx) {
                            const int xx = x * s + kx - 1;
                            if (xx < 0 || xx >= iw) continue;
                            a += w[size_t(l.w + ((o * l.cin + c) * 3 + ky) * 3 + kx)] * in[(size_t(c) * ih + yy) * iw + xx];
                        }
                    }
                out[(size_t(o) * oh + y) * ow + x] = relu ? std::max(a, 0.f) : a;
            }
    return out;
}
}  // namespace

const Layout& layout() {
    static const Layout L = make_layout();
    return L;
}

const std::vector<float>& weights() {
    static const std::vector<float> w(std::begin(kWeights), std::end(kWeights));
    return w;
}

std::vector<float> low_res(const ImageRGBA8& src, int& lw, int& lh) {
    lw = src.w >= src.h ? kLowLong : kLowShort;
    lh = src.w >= src.h ? kLowShort : kLowLong;
    std::vector<float> lo(size_t(3) * lw * lh);
    for (int y = 0; y < lh; ++y) {
        const int y0 = (y * src.h) / lh, y1 = ((y + 1) * src.h + lh - 1) / lh;
        for (int x = 0; x < lw; ++x) {
            const int x0 = (x * src.w) / lw, x1 = ((x + 1) * src.w + lw - 1) / lw;
            float s[3] = {0, 0, 0};
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx) {
                    const uint8_t* p = src.at(xx, yy);
                    for (int c = 0; c < 3; ++c) s[c] += float(p[c]) * (1.f / 255.f);
                }
            const float n = float((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 3; ++c) lo[(size_t(c) * lh + y) * lw + x] = s[c] / n;
        }
    }
    return lo;
}

Grid predict_grid(const std::vector<float>& w, const std::vector<float>& lo, int lw, int lh) {
    const Layout& L = layout();
    int w1, h1, w2, h2, w3, h3, w4, h4;
    auto x = conv3(w, L.c1, lo, lw, lh, 2, true, w1, h1);
    x = conv3(w, L.c2, x, w1, h1, 2, true, w2, h2);
    x = conv3(w, L.c3, x, w2, h2, 2, true, w3, h3);
    const auto f = conv3(w, L.c4, x, w3, h3, 2, true, w4, h4);
    int tw, th;
    auto loc = conv3(w, L.l1, f, w4, h4, 1, true, tw, th);
    loc = conv3(w, L.l2, loc, w4, h4, 1, false, tw, th);
    int gw1, gh1, gw2, gh2;
    auto g = conv3(w, L.g1, f, w4, h4, 2, true, gw1, gh1);
    g = conv3(w, L.g2, g, gw1, gh1, 2, true, gw2, gh2);
    float m[64], h[64], gl[64];
    for (int c = 0; c < 64; ++c) {
        float s = 0;
        for (int i = 0; i < gw2 * gh2; ++i) s += g[size_t(c) * gw2 * gh2 + i];
        m[c] = s / float(gw2 * gh2);
    }
    for (int o = 0; o < 64; ++o) {
        float a = w[size_t(L.f1.b + o)];
        for (int i = 0; i < 64; ++i) a += w[size_t(L.f1.w + o * 64 + i)] * m[i];
        h[o] = std::max(a, 0.f);
    }
    for (int o = 0; o < 64; ++o) {
        float a = w[size_t(L.f2.b + o)];
        for (int i = 0; i < 64; ++i) a += w[size_t(L.f2.w + o * 64 + i)] * h[i];
        gl[o] = a;
    }
    Grid G;
    G.gw = w4, G.gh = h4;
    const int n = kCoeffs * kBins, cells = w4 * h4;
    G.v.assign(size_t(n) * cells, 0.f);
    for (int o = 0; o < n; ++o)
        for (int i = 0; i < cells; ++i) {
            float a = w[size_t(L.fuse.b + o)];
            for (int c = 0; c < 64; ++c) a += w[size_t(L.fuse.w + o * 64 + c)] * std::max(loc[size_t(c) * cells + i] + gl[c], 0.f);
            G.v[size_t(o) * cells + i] = a;
        }
    return G;
}

void apply(const std::vector<float>& w, const Grid& g, float u, float v, const float in[3], float out[3]) {
    const Layout& L = layout();
    // Guide: tiny per-pixel MLP, sigmoid output in (0, 1).
    float z = w[size_t(L.gw2.b)];
    for (int i = 0; i < 8; ++i) {
        float a = w[size_t(L.gw1.b + i)];
        for (int c = 0; c < 3; ++c) a += w[size_t(L.gw1.w + i * 3 + c)] * in[c];
        z += w[size_t(L.gw2.w + i)] * std::max(a, 0.f);
    }
    const float gz = 1.f / (1.f + std::exp(-z));
    // Trilinear slice (grid_sample, align_corners = false, border padding).
    const float ix = std::clamp(u * float(g.gw) - 0.5f, 0.f, float(g.gw - 1));
    const float iy = std::clamp(v * float(g.gh) - 0.5f, 0.f, float(g.gh - 1));
    const float iz = std::clamp(gz * float(kBins) - 0.5f, 0.f, float(kBins - 1));
    const int x0 = int(std::floor(ix)), y0 = int(std::floor(iy)), z0 = int(std::floor(iz));
    const int x1 = std::min(x0 + 1, g.gw - 1), y1 = std::min(y0 + 1, g.gh - 1), z1 = std::min(z0 + 1, kBins - 1);
    const float fx = ix - float(x0), fy = iy - float(y0), fz = iz - float(z0);
    const int cells = g.gw * g.gh;
    float A[kCoeffs];
    for (int k = 0; k < kCoeffs; ++k) {
        auto at = [&](int zz, int yy, int xx) { return g.v[size_t((k * kBins + zz)) * cells + size_t(yy) * g.gw + xx]; };
        const float c00 = at(z0, y0, x0) + (at(z0, y0, x1) - at(z0, y0, x0)) * fx;
        const float c01 = at(z0, y1, x0) + (at(z0, y1, x1) - at(z0, y1, x0)) * fx;
        const float c10 = at(z1, y0, x0) + (at(z1, y0, x1) - at(z1, y0, x0)) * fx;
        const float c11 = at(z1, y1, x0) + (at(z1, y1, x1) - at(z1, y1, x0)) * fx;
        const float c0 = c00 + (c01 - c00) * fy, c1 = c10 + (c11 - c10) * fy;
        A[k] = c0 + (c1 - c0) * fz;
    }
    for (int c = 0; c < 3; ++c)
        out[c] = std::clamp(A[c * 4] * in[0] + A[c * 4 + 1] * in[1] + A[c * 4 + 2] * in[2] + A[c * 4 + 3], 0.f, 1.f);
}

}  // namespace afg::nl
