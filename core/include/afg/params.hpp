// Tunables shared by the CPU reference and the Vulkan engine.
// Every field here is mirrored in shader push constants; keep them in sync.
#pragma once

namespace afg {

constexpr int kBlock = 8;      // motion block edge in level pixels (shaders hardcode 8)
constexpr int kMaxLevels = 6;  // pyramid levels incl. L0 (half resolution)

struct Params {
    int levels = 0;              // 0 = auto (coarsest min side >= 24 px, at most kMaxLevels)
    int coarse_radius = 4;       // full search radius at coarsest level, in half-motion units
    float lambda = 0.004f;       // smoothness: cost per level-px deviation from parent predictor
    float mu = 0.0005f;          // zero-motion bias per level-px
    float kappa = 0.002f;        // synth: candidate penalty per full-res px from bilinear vector
    float occ_lo = 0.06f;        // synth: per-pixel mismatch where occlusion fallback starts
    float occ_hi = 0.18f;        // synth: per-pixel mismatch where fallback is complete
    float occ_min_sep = 2.0f;    // synth: min full-res px between layers to run the side test
    float occ_margin = 0.02f;    // synth: side test must win by this much, else nearest frame
    float median_slack = 0.004f; // median vector adopted if its block SAD <= own SAD + slack
    float scene_cut = 0.35f;     // scene_score above which we duplicate instead of blend
    float scene_floor = 0.015f;  // ...and mean SAD must exceed this (static grain is not a cut)
};

// Level dimensions. L0 is half the input resolution.
struct Dims {
    int w = 0, h = 0;
};

inline Dims level_dims(int full_w, int full_h, int level) {
    int w = full_w / 2, h = full_h / 2;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    for (int i = 0; i < level; ++i) {
        w = w / 2 < 1 ? 1 : w / 2;
        h = h / 2 < 1 ? 1 : h / 2;
    }
    return {w, h};
}

inline int auto_levels(int full_w, int full_h) {
    int n = 1;
    while (n < kMaxLevels) {
        Dims d = level_dims(full_w, full_h, n);
        if ((d.w < d.h ? d.w : d.h) < 24) break;
        ++n;
    }
    return n;
}

inline Dims grid_dims(Dims level) { return {(level.w + kBlock - 1) / kBlock, (level.h + kBlock - 1) / kBlock}; }

}  // namespace afg
