#include "afg/ai.hpp"

#include <algorithm>
#include <cmath>

namespace afg {

namespace {
const AiModel kModel = {
#include "ai_weights.inc"
};
}  // namespace

const AiModel& ai_model() { return kModel; }

void ai_features(const AiSample& s, float f[kAiFeat]) {
    int k = 0;
    for (int c = 0; c < kAiCand; ++c)
        for (int ch = 0; ch < 3; ++ch) f[k++] = s.cand[c][ch] * (1.f / 255.f);
    f[k++] = s.t;
    f[k++] = s.w;
    f[k++] = std::min(s.err * 4.f, 1.f);
    f[k++] = std::min(s.eA * 4.f, 1.f);
    f[k++] = std::min(s.eB * 4.f, 1.f);
}

void ai_blend(const AiModel& m, const AiSample& s, float out[3]) {
    float f[kAiFeat], h1[kAiHidden], h2[kAiHidden], z[kAiCand];
    ai_features(s, f);
    for (int i = 0; i < kAiHidden; ++i) {
        float a = m.b1[i];
        for (int j = 0; j < kAiFeat; ++j) a += m.w1[i][j] * f[j];
        h1[i] = a > 0.f ? a : 0.f;
    }
    for (int i = 0; i < kAiHidden; ++i) {
        float a = m.b2[i];
        for (int j = 0; j < kAiHidden; ++j) a += m.w2[i][j] * h1[j];
        h2[i] = a > 0.f ? a : 0.f;
    }
    float zmax = -1e30f;
    for (int i = 0; i < kAiCand; ++i) {
        float a = m.b3[i];
        for (int j = 0; j < kAiHidden; ++j) a += m.w3[i][j] * h2[j];
        z[i] = a;
        zmax = std::max(zmax, a);
    }
    float sum = 0.f;
    for (int i = 0; i < kAiCand; ++i) sum += (z[i] = std::exp(z[i] - zmax));
    out[0] = out[1] = out[2] = 0.f;
    for (int i = 0; i < kAiCand; ++i) {
        const float w = z[i] / sum;
        for (int ch = 0; ch < 3; ++ch) out[ch] += w * s.cand[i][ch];
    }
}

}  // namespace afg
