#include "afg/framegen.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>

namespace afg {

// ---------------------------------------------------------------- pyramid ---

Plane luma_half(const ImageRGBA8& img) {
    const Dims d = level_dims(img.w, img.h, 0);
    Plane out(d.w, d.h);
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x) {
            const float s = luma8(img.clamped(2 * x, 2 * y)) + luma8(img.clamped(2 * x + 1, 2 * y)) +
                            luma8(img.clamped(2 * x, 2 * y + 1)) + luma8(img.clamped(2 * x + 1, 2 * y + 1));
            out.ref(x, y) = s * 0.25f;
        }
    return out;
}

Plane downsample(const Plane& p) {
    const int w = p.w / 2 < 1 ? 1 : p.w / 2;
    const int h = p.h / 2 < 1 ? 1 : p.h / 2;
    Plane out(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float s = p.at(2 * x, 2 * y) + p.at(2 * x + 1, 2 * y) + p.at(2 * x, 2 * y + 1) +
                            p.at(2 * x + 1, 2 * y + 1);
            out.ref(x, y) = s * 0.25f;
        }
    return out;
}

std::vector<Plane> build_pyramid(const ImageRGBA8& img, int levels) {
    std::vector<Plane> pyr;
    pyr.reserve(levels);
    pyr.push_back(luma_half(img));
    for (int i = 1; i < levels; ++i) pyr.push_back(downsample(pyr.back()));
    return pyr;
}

// ------------------------------------------------------------ block costs ---

float block_cost_int(const Plane& A, const Plane& B, int bx, int by, int ux, int uy) {
    float s = 0.f;
    for (int j = 0; j < kBlock; ++j)
        for (int i = 0; i < kBlock; ++i) {
            const int qx = bx * kBlock + i, qy = by * kBlock + j;
            s += std::fabs(A.at(qx - ux, qy - uy) - B.at(qx + ux, qy + uy));
        }
    return s * (1.0f / float(kBlock * kBlock));
}

float block_cost_bilinear(const Plane& A, const Plane& B, int bx, int by, float ux, float uy) {
    float s = 0.f;
    for (int j = 0; j < kBlock; ++j)
        for (int i = 0; i < kBlock; ++i) {
            const float qx = float(bx * kBlock + i), qy = float(by * kBlock + j);
            s += std::fabs(A.bilinear(qx - ux, qy - uy) - B.bilinear(qx + ux, qy + uy));
        }
    return s * (1.0f / float(kBlock * kBlock));
}

// Median of 5 via a fixed sorting network (same comparisons as shaders/common.glsl).
static inline float median5(float v[5]) {
    auto cs = [&](int a, int b) {
        if (v[a] > v[b]) std::swap(v[a], v[b]);
    };
    cs(0, 1); cs(3, 4); cs(0, 3); cs(1, 4); cs(1, 2); cs(2, 3); cs(1, 2);
    return v[2];
}

static inline float l1(float ax, float ay, float bx, float by) { return std::fabs(ax - bx) + std::fabs(ay - by); }

// ---------------------------------------------------------- motion search ---

FlowField search_coarsest(const Plane& A, const Plane& B, const Params& p) {
    const Dims g = grid_dims({A.w, A.h});
    FlowField f(g.w, g.h);
    const int R = p.coarse_radius;
    for (int by = 0; by < g.h; ++by)
        for (int bx = 0; bx < g.w; ++bx) {
            float best = std::numeric_limits<float>::max(), bestCost = 0;
            int bux = 0, buy = 0;
            for (int uy = -R; uy <= R; ++uy)
                for (int ux = -R; ux <= R; ++ux) {
                    const float c = block_cost_int(A, B, bx, by, ux, uy);
                    const float s = c + p.mu * float(std::abs(ux) + std::abs(uy));
                    if (s < best) {
                        best = s;
                        bestCost = c;
                        bux = ux;
                        buy = uy;
                    }
                }
            f.u[size_t(by) * g.w + bx] = {float(bux), float(buy)};
            f.cost[size_t(by) * g.w + bx] = bestCost;
        }
    return f;
}

std::vector<uint32_t> project_flow(const FlowField& prev) {
    std::vector<uint32_t> keys(prev.u.size(), kNoKey);
    for (int by = 0; by < prev.gh; ++by)
        for (int bx = 0; bx < prev.gw; ++bx) {
            const size_t i = size_t(by) * prev.gw + bx;
            // 2 x half-motion in L0 px = displacement per interval; grid step is 8 L0 px.
            const int tx = bx + int(std::floor(prev.u[i].x * 0.25f + 0.5f));
            const int ty = by + int(std::floor(prev.u[i].y * 0.25f + 0.5f));
            if (tx < 0 || ty < 0 || tx >= prev.gw || ty >= prev.gh) continue;
            const uint32_t q = std::min(uint32_t(std::max(prev.cost[i], 0.f) * 4096.f), 4095u);
            uint32_t& k = keys[size_t(ty) * prev.gw + tx];
            k = std::min(k, (q << 20) | uint32_t(i));
        }
    return keys;
}

FlowField refine_level(const Plane& A, const Plane& B, const FlowField& parent, const Params& p, const TemporalPred* tp,
                       int level) {
    const Dims g = grid_dims({A.w, A.h});
    FlowField f(g.w, g.h);
    // Predictors: own parent, 4-neighbour parents, then an explicit zero vector
    // (keeps static HUD/UI blocks safe when the coarse estimate is wrong).
    static const int kPred[5][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    for (int by = 0; by < g.h; ++by)
        for (int bx = 0; bx < g.w; ++bx) {
            const int pbx = std::min(bx / 2, parent.gw - 1);
            const int pby = std::min(by / 2, parent.gh - 1);
            // Smoothness predictor: component-wise median of the 5 parent vectors,
            // so one wrong coarse vector cannot pull its children with it.
            float px5[5], py5[5];
            for (int k = 0; k < 5; ++k) {
                const Vec2 c = parent.at(pbx + kPred[k][0], pby + kPred[k][1]);
                px5[k] = 2.f * c.x;
                py5[k] = 2.f * c.y;
            }
            const float predx = median5(px5), predy = median5(py5);
            float best = std::numeric_limits<float>::max(), bestCost = 0;
            int bux = 0, buy = 0;
            // Temporal predictors (k = 6: previous field here, k = 7: projected).
            int tcx[2] = {0, 0}, tcy[2] = {0, 0};
            bool tvalid[2] = {false, false};
            if (tp && tp->prev) {
                const FlowField& pf = *tp->prev;
                const int qx = std::min((bx << level) + ((1 << level) >> 1), pf.gw - 1);
                const int qy = std::min((by << level) + ((1 << level) >> 1), pf.gh - 1);
                const float sc = 1.f / float(1 << level);
                const Vec2 v = pf.at(qx, qy);
                tcx[0] = int(std::floor(v.x * sc + 0.5f)), tcy[0] = int(std::floor(v.y * sc + 0.5f)), tvalid[0] = true;
                const uint32_t key = (*tp->keys)[size_t(qy) * pf.gw + qx];
                if (key != kNoKey) {
                    const Vec2 w = pf.u[key & 0xFFFFFu];
                    tcx[1] = int(std::floor(w.x * sc + 0.5f)), tcy[1] = int(std::floor(w.y * sc + 0.5f)), tvalid[1] = true;
                }
            }
            for (int k = 0; k < 8; ++k) {
                int cx = 0, cy = 0, r = std::max(1, p.local_radius);  // k == 5: search around zero
                if (k < 5) {
                    const Vec2 c = parent.at(pbx + kPred[k][0], pby + kPred[k][1]);
                    cx = int(2.f * c.x);
                    cy = int(2.f * c.y);
                    r = 1;
                } else if (k >= 6) {
                    if (!tvalid[k - 6]) continue;
                    cx = tcx[k - 6], cy = tcy[k - 6], r = 1;
                }
                const float cap = k >= 6 ? std::min(p.lambda_cap, p.temporal_cap) : p.lambda_cap;
                for (int dy = -r; dy <= r; ++dy)
                    for (int dx = -r; dx <= r; ++dx) {
                        const int ux = cx + dx, uy = cy + dy;
                        const float cst = block_cost_int(A, B, bx, by, ux, uy);
                        // Capped smoothness, but only where both blocks lie inside the
                        // frame: at the border clamped samples can fake a good match.
                        const bool inside = bx * kBlock - std::abs(ux) >= 0 && by * kBlock - std::abs(uy) >= 0 &&
                                            (bx + 1) * kBlock + std::abs(ux) <= A.w && (by + 1) * kBlock + std::abs(uy) <= A.h;
                        const float pen = p.lambda * l1(float(ux), float(uy), predx, predy);
                        const float zb = p.mu * float(std::abs(ux) + std::abs(uy));
                        const float s = cst + (inside ? std::min(pen, cap) : pen) + zb;
                        if (s < best) {
                            best = s;
                            bestCost = cst;
                            bux = ux;
                            buy = uy;
                        }
                    }
            }
            f.u[size_t(by) * g.w + bx] = {float(bux), float(buy)};
            f.cost[size_t(by) * g.w + bx] = bestCost;
        }
    return f;
}

FlowField subpixel_refine(const Plane& A, const Plane& B, const FlowField& in, const Params& p, float step) {
    FlowField f = in;
    for (int by = 0; by < in.gh; ++by)
        for (int bx = 0; bx < in.gw; ++bx) {
            const size_t i = size_t(by) * in.gw + bx;
            const Vec2 c = in.u[i];
            float best = in.cost[i], bestCost = in.cost[i];
            Vec2 bu = c;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const float ux = c.x + step * float(dx), uy = c.y + step * float(dy);
                    const float cst = block_cost_bilinear(A, B, bx, by, ux, uy);
                    const float s = cst + p.lambda * step * float(std::abs(dx) + std::abs(dy));
                    if (s < best) {
                        best = s;
                        bestCost = cst;
                        bu = {ux, uy};
                    }
                }
            f.u[i] = bu;
            f.cost[i] = bestCost;
        }
    return f;
}

FlowField vector_median(const Plane& A, const Plane& B, const FlowField& in, const Params& p) {
    FlowField f = in;
    for (int by = 0; by < in.gh; ++by)
        for (int bx = 0; bx < in.gw; ++bx) {
            const size_t idx = size_t(by) * in.gw + bx;
            Vec2 n[9];
            int k = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) n[k++] = in.at(bx + dx, by + dy);
            float best = std::numeric_limits<float>::max();
            Vec2 med = n[4];
            for (int a = 0; a < 9; ++a) {
                float d = 0;
                for (int b = 0; b < 9; ++b) d += l1(n[a].x, n[a].y, n[b].x, n[b].y);
                if (d < best) {
                    best = d;
                    med = n[a];
                }
            }
            const Vec2 own = n[4];
            const float ownCost = in.cost[idx];
            // Verify: adopt the median only if it explains this block about as
            // well as its own vector. Outliers on ambiguous texture get fixed,
            // genuine small objects (HUD, thin geometry) keep their motion.
            if (med.x != own.x || med.y != own.y) {
                const float cm = block_cost_bilinear(A, B, bx, by, med.x, med.y);
                if (cm <= ownCost + p.median_slack) {
                    f.u[idx] = med;
                    f.cost[idx] = cm;
                }
            }
            f.zcost[idx] = block_cost_int(A, B, bx, by, 0, 0);
        }
    return f;
}

float mean_cost(const FlowField& f) {
    if (f.cost.empty()) return 0.f;
    double s = 0;
    for (float c : f.cost) s += c;
    return float(s / double(f.cost.size()));
}

float scene_score(const FlowField& f) {
    if (f.cost.empty()) return 0.f;
    double s = 0;
    for (size_t i = 0; i < f.cost.size(); ++i) s += std::min(f.cost[i] / (f.zcost[i] + kSceneEps), kSceneRatioMax);
    return float(s / double(f.cost.size()));
}

bool is_scene_cut(const FlowField& f, const Params& p) {
    return mean_cost(f) > p.scene_floor && scene_score(f) > p.scene_cut;
}

// -------------------------------------------------------------- synthesis ---

static inline float rgb_err(const RGBf& a, const RGBf& b) {
    return (std::fabs(a.r - b.r) + std::fabs(a.g - b.g) + std::fabs(a.b - b.b)) * (1.f / 765.f);
}

static inline float smoothstep(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3.f - 2.f * t);
}

ImageRGBA8 synthesize(const ImageRGBA8& A, const ImageRGBA8& B, const FlowField& fl, float t, const Params& p,
                      SynthStats* stats, const SynthHook* hook) {
    const AiModel& model = ai_model();
    assert(A.w == B.w && A.h == B.h);
    ImageRGBA8 out(A.w, A.h);
    const bool cut = is_scene_cut(fl, p);
    size_t fallback = 0;
    for (int y = 0; y < A.h; ++y)
        for (int x = 0; x < A.w; ++x) {
            uint8_t* o = out.at(x, y);
            if (cut) {
                const uint8_t* s = (t < 0.5f ? A : B).at(x, y);
                o[0] = s[0], o[1] = s[1], o[2] = s[2], o[3] = 255;
                continue;
            }
            // Position on the L0 block grid (block centres at 8k + 3.5 in L0 px).
            const float p0x = (float(x) + 0.5f) * 0.5f - 0.5f;
            const float p0y = (float(y) + 0.5f) * 0.5f - 0.5f;
            const float gx = (p0x - 3.5f) * 0.125f, gy = (p0y - 3.5f) * 0.125f;
            const float fgx = std::floor(gx), fgy = std::floor(gy);
            const int ix = int(fgx), iy = int(fgy);
            const float fx = gx - fgx, fy = gy - fgy;
            const Vec2 v00 = fl.at(ix, iy), v10 = fl.at(ix + 1, iy);
            const Vec2 v01 = fl.at(ix, iy + 1), v11 = fl.at(ix + 1, iy + 1);
            const float top_x = v00.x + (v10.x - v00.x) * fx, bot_x = v01.x + (v11.x - v01.x) * fx;
            const float top_y = v00.y + (v10.y - v00.y) * fx, bot_y = v01.y + (v11.y - v01.y) * fx;
            const float vbx = top_x + (bot_x - top_x) * fy, vby = top_y + (bot_y - top_y) * fy;
            // Candidates: smooth (bilinear) vector + 3x3 blocks around the nearest
            // block. Full-res full motion = 4 * L0 half-motion.
            const int nx = int(std::floor(gx + 0.5f)), ny = int(std::floor(gy + 0.5f));
            const int sr = std::clamp(p.synth_radius, 1, 2), sd = 2 * sr + 1, nc = 1 + sd * sd;
            Vec2 cand[26];
            cand[0] = {4.f * vbx, 4.f * vby};
            for (int k = 0; k < sd * sd; ++k) {
                const Vec2 v = fl.at(nx + k % sd - sr, ny + k / sd - sr);
                cand[k + 1] = {4.f * v.x, 4.f * v.y};
            }
            float bestScore = std::numeric_limits<float>::max(), bestErr = 0;
            RGBf ba, bb;
            Vec2 bestV = cand[0];
            for (int ci = 0; ci < nc; ++ci) {
                const Vec2& V = cand[ci];
                const RGBf a = bilinear_rgb(A, float(x) - t * V.x, float(y) - t * V.y);
                const RGBf b = bilinear_rgb(B, float(x) + (1.f - t) * V.x, float(y) + (1.f - t) * V.y);
                const float err = rgb_err(a, b);
                const float score = err + std::min(p.kappa * l1(V.x, V.y, cand[0].x, cand[0].y), p.kappa_cap);
                if (score < bestScore) {
                    bestScore = score;
                    bestErr = err;
                    ba = a;
                    bb = b;
                    bestV = V;
                }
            }
            const float w = smoothstep(p.occ_lo, p.occ_hi, bestErr);
            bool pickB = t >= 0.5f;  // default: temporally nearest side
            // AI inputs: the other layer's vector and the side-test errors.
            const bool aiMix = p.ai && (w > 0.f || bestErr > p.ai_gate);
            const bool wantAi = aiMix || hook;
            Vec2 aiO = bestV;
            float aiEA = 0, aiEB = 0;
            RGBf altA = ba, altB = bb;
            if (wantAi) {
                float od = 0;
                for (int ci = 0; ci < nc; ++ci) {
                    const float d = l1(cand[ci].x, cand[ci].y, bestV.x, bestV.y);
                    if (d > od) od = d, aiO = cand[ci];
                }
                if (od >= p.occ_min_sep) {
                    const float ax = float(x) - t * bestV.x, ay = float(y) - t * bestV.y;
                    const float bx = float(x) + (1.f - t) * bestV.x, by = float(y) + (1.f - t) * bestV.y;
                    aiEA = rgb_err(ba, bilinear_rgb(B, ax + aiO.x, ay + aiO.y));
                    aiEB = rgb_err(bb, bilinear_rgb(A, bx - aiO.x, by - aiO.y));
                    altA = bilinear_rgb(A, float(x) - t * aiO.x, float(y) - t * aiO.y);
                    altB = bilinear_rgb(B, float(x) + (1.f - t) * aiO.x, float(y) + (1.f - t) * aiO.y);
                }
            }
            if (w > 0.f) {
                ++fallback;
                // Occlusion side test. O = candidate most unlike the chosen vector
                // (the "other" layer at this boundary). If A's sample reappears in B
                // displaced by O, A's sample is the occluder -> show B's sample.
                Vec2 O = bestV;
                float od = 0;
                for (int ci = 0; ci < nc; ++ci) {
                    const Vec2& V = cand[ci];
                    const float d = l1(V.x, V.y, bestV.x, bestV.y);
                    if (d > od) od = d, O = V;
                }
                if (od >= p.occ_min_sep) {
                    const float ax = float(x) - t * bestV.x, ay = float(y) - t * bestV.y;
                    const float bx = float(x) + (1.f - t) * bestV.x, by = float(y) + (1.f - t) * bestV.y;
                    const float eA = rgb_err(ba, bilinear_rgb(B, ax + O.x, ay + O.y));
                    const float eB = rgb_err(bb, bilinear_rgb(A, bx - O.x, by - O.y));
                    if (eA + p.occ_margin < eB) pickB = true;
                    else if (eB + p.occ_margin < eA) pickB = false;
                }
            }
            if (p.sharp) {  // same decisions, sharper samples
                ba = bicubic_rgb(A, float(x) - t * bestV.x, float(y) - t * bestV.y);
                bb = bicubic_rgb(B, float(x) + (1.f - t) * bestV.x, float(y) + (1.f - t) * bestV.y);
            }
            const RGBf& nearest = pickB ? bb : ba;
            auto mixf = [&](float av, float bv, float nv) {
                const float blend = av + (bv - av) * t;
                return blend + (nv - blend) * w;
            };
            float col[3] = {mixf(ba.r, bb.r, nearest.r), mixf(ba.g, bb.g, nearest.g), mixf(ba.b, bb.b, nearest.b)};
            if (wantAi) {
                AiSample s;
                const uint8_t *pa = A.clamped(x, y), *pb = B.clamped(x, y);
                const RGBf ca{float(pa[0]), float(pa[1]), float(pa[2])}, cb{float(pb[0]), float(pb[1]), float(pb[2])};
                const RGBf cs[kAiCand] = {ba, bb, ca, cb, altA, altB, RGBf{col[0], col[1], col[2]}};
                for (int k = 0; k < kAiCand; ++k) s.cand[k][0] = cs[k].r, s.cand[k][1] = cs[k].g, s.cand[k][2] = cs[k].b;
                s.t = t, s.w = w, s.err = bestErr, s.eA = aiEA, s.eB = aiEB;
                if (hook) (*hook)(x, y, s);
                if (aiMix) ai_blend(model, s, col);
            }
            o[0] = uint8_t(std::clamp(std::lround(col[0]), 0L, 255L));
            o[1] = uint8_t(std::clamp(std::lround(col[1]), 0L, 255L));
            o[2] = uint8_t(std::clamp(std::lround(col[2]), 0L, 255L));
            o[3] = 255;
        }
    if (stats) {
        stats->scene_cut = cut;
        stats->fallback_fraction = double(fallback) / double(size_t(A.w) * A.h);
    }
    return out;
}

// ---------------------------------------------------------------- wrapper ---

void CpuFrameGen::estimate(const ImageRGBA8& A, const ImageRGBA8& B, const FlowField* prev) {
    A_ = &A;
    B_ = &B;
    const int levels = p_.levels > 0 ? p_.levels : auto_levels(A.w, A.h);
    const auto pa = build_pyramid(A, levels);
    const auto pb = build_pyramid(B, levels);
    const int c = levels - 1;
    const Dims g0 = grid_dims({pa[0].w, pa[0].h});
    const bool useT = p_.temporal && prev && prev->gw == g0.w && prev->gh == g0.h;
    std::vector<uint32_t> keys;
    TemporalPred tp;
    if (useT) {
        keys = project_flow(*prev);
        tp = {prev, &keys};
    }
    FlowField f = vector_median(pa[c], pb[c], search_coarsest(pa[c], pb[c], p_), p_);
    for (int l = levels - 2; l >= 0; --l)
        f = vector_median(pa[l], pb[l], refine_level(pa[l], pb[l], f, p_, useT ? &tp : nullptr, l), p_);
    f = subpixel_refine(pa[0], pb[0], f, p_);
    if (p_.qpel) f = subpixel_refine(pa[0], pb[0], f, p_, 0.25f);
    flow_ = vector_median(pa[0], pb[0], f, p_);
    mean_cost_ = afg::mean_cost(flow_);
}

ImageRGBA8 CpuFrameGen::generate(float t, SynthStats* stats) const {
    assert(A_ && B_);
    return synthesize(*A_, *B_, flow_, t, p_, stats);
}

// ---------------------------------------------------------------- metrics ---

double psnr(const ImageRGBA8& a, const ImageRGBA8& b, int border) {
    double se = 0;
    size_t n = 0;
    for (int y = border; y < a.h - border; ++y)
        for (int x = border; x < a.w - border; ++x)
            for (int c = 0; c < 3; ++c) {
                const double d = double(a.at(x, y)[c]) - double(b.at(x, y)[c]);
                se += d * d;
                ++n;
            }
    if (n == 0 || se == 0) return 99.0;
    return 10.0 * std::log10(255.0 * 255.0 / (se / double(n)));
}

ImageRGBA8 linear_blend(const ImageRGBA8& A, const ImageRGBA8& B, float t) {
    ImageRGBA8 o(A.w, A.h);
    for (size_t i = 0; i < A.px.size(); ++i)
        o.px[i] = uint8_t(std::clamp(std::lround(float(A.px[i]) + (float(B.px[i]) - float(A.px[i])) * t), 0L, 255L));
    return o;
}

}  // namespace afg
