// Aero Neural Look: learned photoreal enhancement (HDRNet-style bilateral grid of
// affine colour transforms). Network definition and training:
// tools/neural_look/{model.py,train.py}. This is the CPU reference of the forward
// pass; shaders/nl_*.comp and post.comp implement the same arithmetic on the GPU.
#pragma once
#include <cstddef>
#include <vector>

#include "afg/image.hpp"

namespace afg::nl {

constexpr int kBins = 8;      // luma bins of the grid
constexpr int kCoeffs = 12;   // 3x4 affine per bin
constexpr int kLowLong = 256, kLowShort = 128;  // low-res input (landscape 256x128, portrait 128x256)

// Offsets (floats) of each layer's weights and bias in the flat weight array,
// in tools/neural_look/model.py ORDER.
struct Layer {
    int cin, cout, k;  // k: kernel size (3, 1) or 0 for fully connected
    int w, b;          // offsets
};
struct Layout {
    Layer c1, c2, c3, c4, l1, l2, g1, g2, f1, f2, fuse, gw1, gw2;
    int total = 0;
};
const Layout& layout();

// Compiled-in trained weights (core/src/neural_look_weights.inc).
const std::vector<float>& weights();

struct Grid {
    int gw = 0, gh = 0;
    std::vector<float> v;  // [kCoeffs * kBins][gh][gw], channel = coeff * kBins + bin
};

// Low-res input: adaptive average pool of src (0..1 floats, CHW).
std::vector<float> low_res(const ImageRGBA8& src, int& lw, int& lh);
Grid predict_grid(const std::vector<float>& w, const std::vector<float>& lo, int lw, int lh);
// Transform one colour (0..1) at normalised position (u, v) in [0, 1).
void apply(const std::vector<float>& w, const Grid& g, float u, float v, const float in[3], float out[3]);

}  // namespace afg::nl
