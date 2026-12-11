// Tunables shared by the CPU reference and the Vulkan engine.
// Every field here is mirrored in shader push constants; keep them in sync.
#pragma once

namespace afg {

constexpr int kBlock = 8;      // motion block edge in level pixels (shaders hardcode 8)
constexpr int kMaxLevels = 6;  // pyramid levels incl. L0 (half resolution)

struct Params {
    int levels = 0;              // 0 = auto (coarsest min side >= 24 px, at most kMaxLevels)
    int coarse_radius = 4;       // full search radius at coarsest level, in half-motion units
    int local_radius = 1;        // finer levels: search +-r around zero motion (1 = zero +-1;
                                 // larger radii measured noisier on smooth textures)
    float lambda = 0.004f;       // smoothness: cost per level-px deviation from parent predictor
    float lambda_cap = 1.0f;     // optional cap on that penalty (1 = off). 0.015 lets a small
                                 // object moving against the background be tracked, but also
                                 // admits spurious matches at occlusion edges (-1.2 dB on the
                                 // demo scene), so it is off by default. Ignored at frame borders.
    float mu = 0.0005f;          // zero-motion bias per level-px
    float kappa = 0.002f;        // synth: candidate penalty per full-res px from bilinear vector
    float kappa_cap = 0.004f;     // ...capped, so pixels of a fast object can take its vector
    float occ_lo = 0.06f;        // synth: per-pixel mismatch where occlusion fallback starts
    float occ_hi = 0.18f;        // synth: per-pixel mismatch where fallback is complete
    float occ_min_sep = 2.0f;    // synth: min full-res px between layers to run the side test
    float occ_margin = 0.02f;    // synth: side test must win by this much, else nearest frame
    float median_slack = 0.004f; // median vector adopted if its block SAD <= own SAD + slack
    float scene_cut = 0.35f;     // scene_score above which we duplicate instead of blend
    float scene_floor = 0.015f;  // ...and mean SAD must exceed this (static grain is not a cut)
    int sharp = 1;               // synth: final colours with clamped Catmull-Rom instead of bilinear

    // --- Quality passes ("Hyper" frame generation). Defaults = classic pipeline. ---
    int temporal = 0;             // previous pair's motion (as-is and projected forward one
                                  // interval) as extra predictors on every refinement level
    float temporal_cap = 0.01f;   // smoothness penalty cap for those temporal predictors
    int qpel = 0;                 // extra quarter-pixel refinement after the half-pixel pass
    int synth_radius = 1;         // synth candidates: bilinear + (2r+1)^2 nearest blocks (r = 1 or 2)
    int ai = 0;                   // final mix by the learned per-pixel model (afg/ai.hpp)
    float ai_gate = 0.03f;        // ...only where the classic result is uncertain (occlusion weight > 0
                                  // or mismatch above this): measured to keep the whole gain (+0.58 dB)
};

// Named presets for the UI: 0 Fast, 1 Balanced (classic), 2 Quality, 3 Hyper, 4 AI.
inline Params preset_params(int quality_level) {
    Params p;
    if (quality_level <= 0) p.sharp = 0;  // Fast: bilinear final samples (cheaper synth)
    if (quality_level >= 2) {  // Quality
        p.qpel = 1;
        p.synth_radius = 2;
    }
    if (quality_level >= 3) p.temporal = 1;  // Hyper
    if (quality_level >= 4) p.ai = 1;        // AI: Hyper + learned blend
    // (A wide "rescue" search for badly matched blocks was measured too: +3 dB on a
    // fast object but -1 to -1.8 dB on ordinary scenes, with or without temporal
    // predictors, so it is not part of any preset.)
    return p;
}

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
