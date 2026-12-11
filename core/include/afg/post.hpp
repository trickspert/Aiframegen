// Post passes applied to every frame the overlay shows (real or generated):
//   * Aero SR: upscaling from the capture resolution to the display with a
//     clamped Catmull-Rom kernel plus contrast-limited sharpening. Spatial only:
//     an external overlay has no jittered render history, so this is closer to
//     FSR 1 than to DLSS Super Resolution.
//   * Look: local tone mapping ("HDR look"), clarity (local contrast), filmic
//     contrast, vibrance, warmth, bloom and vignette.
// CPU reference here; shaders/post_reduce.comp + shaders/post.comp must match.
#pragma once
#include "afg/image.hpp"

namespace afg {

struct PostParams {
    int upscale = 0;          // 0 bilinear, 1 Aero SR (clamped bicubic)
    float sharpen = 0.f;      // 0..1 contrast-limited sharpening
    float clarity = 0.f;      // local contrast against the blurred local mean
    float hdr = 0.f;          // local tone mapping: lift dark areas, compress bright ones
    float contrast = 0.f;     // filmic S-curve blend
    float vibrance = 0.f;     // saturation boost for muted colours
    float warmth = 0.f;       // -1 cool .. +1 warm
    float bloom = 0.f;        // glow from highlights
    float bloom_thr = 0.75f;  // highlight threshold for bloom
    float vignette = 0.f;
    float shadows = 0.f;      // deepen pixels darker than their surroundings (contact-shadow look)
    float shine = 0.f;        // lift pixels brighter than their surroundings (specular look)
    float neural = 0.f;       // Aero Neural Look strength (learned photoreal transform), 0..1
    const void* neural_model = nullptr;  // afg::nl::Model*, nullptr = compiled-in phone model
    bool needs_grid() const { return clarity != 0.f || hdr != 0.f || bloom != 0.f || shadows != 0.f || shine != 0.f; }
    bool identity() const {
        return upscale == 0 && sharpen == 0.f && !needs_grid() && contrast == 0.f && vibrance == 0.f && warmth == 0.f &&
               vignette == 0.f && neural == 0.f;
    }
};

// UI presets. 0 Off, 1 Natural, 2 Vivid, 3 Cinematic, 4 Photoreal, 5 Neural (learned).
PostParams look_preset(int look, bool aero_sr);

constexpr int kPostCell = 16;  // grid cell edge in source pixels (local mean, bloom)
constexpr float kPostRangeSigma = 0.1f;  // luma range for the edge-aware local mean

// Grid of (bloom r, g, b, mean luma) per 16x16 source cell, then a 5x5 binomial blur.
struct PostGrid {
    int gw = 0, gh = 0;
    std::vector<float> v;  // 4 floats per cell
};
PostGrid post_grid(const ImageRGBA8& src, const PostParams& p);

ImageRGBA8 post_process(const ImageRGBA8& src, int dst_w, int dst_h, const PostParams& p);

}  // namespace afg
