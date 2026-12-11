// CPU reference implementation of the AFG interpolator.
//
// Algorithm (identical on GPU, see shaders/):
//  1. Luma pyramid: L0 = 2x2 box of full-res luma, Lk+1 = 2x2 box of Lk.
//  2. Symmetric (bilateral) block motion search on the *intermediate* grid:
//     for an 8x8 block at q we look for u minimising |A(q-u) - B(q+u)|.
//     The vector field therefore lives on the in-between frame, so warping is
//     a gather with no holes (no forward splatting needed).
//     Coarsest level: full search +-R. Finer levels: 5 parent predictors + zero, each x 3x3.
//  3. Half-pixel refinement at L0 with bilinear sampling.
//  4. Cost-verified 3x3 vector-median filter after every level.
//  5. Synthesis per full-res pixel: 10 candidate vectors (bilinear + 3x3 nearest
//     blocks), pick lowest bilateral colour mismatch, blend A/B by t,
//     fall back toward the temporally nearest frame where mismatch stays high
//     (occlusion), and duplicate the nearest frame on scene cuts.
#pragma once
#include <functional>
#include <vector>

#include "afg/ai.hpp"
#include "afg/image.hpp"
#include "afg/params.hpp"

namespace afg {

struct Vec2 {
    float x = 0, y = 0;
};

struct FlowField {
    int gw = 0, gh = 0;
    std::vector<Vec2> u;      // half-motion in level pixels at block centres
    std::vector<float> cost;   // mean abs luma difference of the chosen vector (0..1)
    std::vector<float> zcost;  // same for the zero vector (scene-cut normaliser)

    FlowField() = default;
    FlowField(int w, int h) : gw(w), gh(h), u(size_t(w) * h), cost(size_t(w) * h, 0.f), zcost(size_t(w) * h, 0.f) {}
    Vec2 at(int x, int y) const {
        x = x < 0 ? 0 : (x >= gw ? gw - 1 : x);
        y = y < 0 ? 0 : (y >= gh ? gh - 1 : y);
        return u[size_t(y) * gw + x];
    }
};

// --- Pure building blocks (unit-testable) ---------------------------------
Plane luma_half(const ImageRGBA8& img);
Plane downsample(const Plane& p);
std::vector<Plane> build_pyramid(const ImageRGBA8& img, int levels);

float block_cost_int(const Plane& A, const Plane& B, int bx, int by, int ux, int uy);
float block_cost_bilinear(const Plane& A, const Plane& B, int bx, int by, float ux, float uy);

FlowField search_coarsest(const Plane& A, const Plane& B, const Params& p);
// Temporal predictors: the previous pair's final L0 field and its forward
// projection (project_flow), both sampled at the block's L0 position.
struct TemporalPred {
    const FlowField* prev = nullptr;          // L0 grid, same size as this pair's L0 grid
    const std::vector<uint32_t>* keys = nullptr;
};
constexpr uint32_t kNoKey = 0xFFFFFFFFu;
// Splat every block of `prev` to where its motion carries it one source interval
// later (2 x half-motion). Collisions keep the better-matched (lower SAD) block;
// key = quantised cost << 20 | block index, so CPU and GPU agree bit for bit.
std::vector<uint32_t> project_flow(const FlowField& prev);
FlowField refine_level(const Plane& A, const Plane& B, const FlowField& parent, const Params& p,
                       const TemporalPred* tp = nullptr, int level = 0);
FlowField subpixel_refine(const Plane& A, const Plane& B, const FlowField& f, const Params& p, float step = 0.5f);
FlowField vector_median(const Plane& A, const Plane& B, const FlowField& f, const Params& p);
float mean_cost(const FlowField& f);
constexpr float kSceneEps = 0.002f;
constexpr float kSceneRatioMax = 4.0f;  // per-block clamp (GPU sums in fixed point)
// Mean of cost/zero-motion-cost over blocks: ~0 when motion explains the
// change, ~1 when nothing explains it better than "no motion" (scene cut).
float scene_score(const FlowField& f);
bool is_scene_cut(const FlowField& f, const Params& p);

struct SynthStats {
    bool scene_cut = false;
    double fallback_fraction = 0;  // share of pixels with any occlusion fallback weight
};

// hook (optional): called for every pixel with the AI model's inputs (dataset tool).
using SynthHook = std::function<void(int x, int y, const AiSample& s)>;
ImageRGBA8 synthesize(const ImageRGBA8& A, const ImageRGBA8& B, const FlowField& flowL0, float t,
                      const Params& p, SynthStats* stats = nullptr, const SynthHook* hook = nullptr);

// --- Convenience wrapper ----------------------------------------------------
class CpuFrameGen {
public:
    explicit CpuFrameGen(Params p = {}) : p_(p) {}

    // Estimate motion between A (earlier) and B (later). `prev`: final field of the
    // previous pair (ending at A), used when p.temporal is set.
    void estimate(const ImageRGBA8& A, const ImageRGBA8& B, const FlowField* prev = nullptr);
    // Generate the frame at 0 < t < 1 between A and B.
    ImageRGBA8 generate(float t, SynthStats* stats = nullptr) const;

    const FlowField& flow() const { return flow_; }
    float mean_cost() const { return mean_cost_; }
    const Params& params() const { return p_; }

private:
    Params p_;
    const ImageRGBA8* A_ = nullptr;
    const ImageRGBA8* B_ = nullptr;
    FlowField flow_;
    float mean_cost_ = 0;
};

// --- Metrics ----------------------------------------------------------------
double psnr(const ImageRGBA8& a, const ImageRGBA8& b, int border = 0);
ImageRGBA8 linear_blend(const ImageRGBA8& A, const ImageRGBA8& B, float t);

}  // namespace afg
