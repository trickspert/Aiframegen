// Aero Neural Look: learned photoreal enhancement (HDRNet-style bilateral grid of
// affine colour transforms). Network definition and training:
// tools/neural_look/{model.py,train.py}. This is the CPU reference of the forward
// pass; shaders/nl_*.comp and post.comp implement the same arithmetic on the GPU.
#pragma once
#include <cstddef>
#include <vector>

#include "afg/image.hpp"

namespace afg::nl {

constexpr int kCoeffs = 12;   // 3x4 affine per bin

// Network size (tools/neural_look/model.py CONFIGS). Phone: compiled in. XL: PC model file.
struct Config {
    int ch[4] = {8, 16, 32, 64};  // strided encoder widths
    int feat = 64;                 // local / global path width
    int nb = 8;                    // luma bins of the grid
    int lw = 256, lh = 128;        // low-res input, landscape (portrait swaps)
};
// Phone defaults, kept for the shaders' documentation.
constexpr int kBins = 8;
constexpr int kLowLong = 256, kLowShort = 128;
constexpr int kMaxFeat = 128;  // shaders size their shared memory for this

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
Layout make_layout(const Config& c);

struct Model {
    Config cfg;
    Layout L;
    std::vector<float> w;
    // PC model file: int32 'NLK2' magic, c1 c2 c3 c4 feat nb lw lh, then float32 weights.
    bool load_file(const char* path);
    bool load_memory(const void* data, size_t bytes);  // same format, e.g. an embedded resource
};
// The compiled-in phone model (core/src/neural_look_weights.inc).
const Model& phone_model();
// Back-compat accessors for the phone model.
const Layout& layout();
const std::vector<float>& weights();

struct Grid {
    int gw = 0, gh = 0, nb = 8;
    std::vector<float> v;  // [kCoeffs * nb][gh][gw], channel = coeff * nb + bin
};

// Low-res input: adaptive average pool of src (0..1 floats, CHW).
std::vector<float> low_res(const ImageRGBA8& src, const Config& c, int& lw, int& lh);
Grid predict_grid(const Model& m, const std::vector<float>& lo, int lw, int lh);
// Transform one colour (0..1) at normalised position (u, v) in [0, 1).
void apply(const Model& m, const Grid& g, float u, float v, const float in[3], float out[3]);

}  // namespace afg::nl
