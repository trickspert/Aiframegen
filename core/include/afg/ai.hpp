// "AI" refinement for generated frames: a tiny per-pixel MLP that decides how
// to mix candidate colours that already exist in the two real frames (the
// motion-compensated samples, the alternative-layer samples of the occlusion
// test, the co-located pixels, and the classic result). Output is a convex
// combination of real samples, so it cannot hallucinate colours; it can only
// choose better than the hand-tuned occlusion rules. Trained offline on
// procedural scenes (tools/afg_aidata.cpp + tools/train_ai.py).
#pragma once
#include <cstdint>

namespace afg {

constexpr int kAiFeat = 26;    // 7 candidates x 3 + 5 scalars (see AiSample)
constexpr int kAiHidden = 32;
constexpr int kAiCand = 7;

struct AiSample {
    // Candidates (0..255): 0 A at -tV, 1 B at +(1-t)V (the chosen motion), 2 A at the
    // pixel, 3 B at the pixel, 4 A along the other layer's vector O, 5 B along O,
    // 6 the classic result.
    float cand[kAiCand][3];
    // Scalars: t, occlusion weight w, best colour mismatch, side-test errors eA/eB.
    float t, w, err, eA, eB;
};

struct AiModel {
    float w1[kAiHidden][kAiFeat], b1[kAiHidden];
    float w2[kAiHidden][kAiHidden], b2[kAiHidden];
    float w3[kAiCand][kAiHidden], b3[kAiCand];
};

// Compiled-in weights (core/src/ai_weights.inc, written by tools/train_ai.py).
const AiModel& ai_model();

// Feature vector the MLP sees (colours scaled to 0..1).
void ai_features(const AiSample& s, float f[kAiFeat]);
// Mixes the candidates; out in 0..255.
void ai_blend(const AiModel& m, const AiSample& s, float out[3]);

}  // namespace afg
