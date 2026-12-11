// GPU frame generation engine (Vulkan compute). Same algorithm as the CPU
// reference in core/; tests/test_vk.cpp checks they agree.
//
// Resources:
//   ring   : RGBA8 2D-array image, kRing layers, captured frames (GENERAL)
//   out    : RGBA8 image, generated frame (GENERAL)
//   pyr    : SSBO, luma pyramids for every ring slot
//   flow   : SSBO, motion fields for every level/stage
//   stats  : SSBO, scene statistics of the last estimate
//
// Recording API (caller owns command buffers and synchronisation):
//   cmd_ingest(cb, srcSet, slot)  copy a sampled source image into slot + pyramid
//   cmd_estimate(cb, a, b, pair)  motion between slots a (earlier) and b (later)
//   cmd_synth(cb, a, b, t, ...)   write the frame at phase t into `out`
// Two independent "pairs" (motion field + stats) let the next estimate run
// while the display thread still synthesises from the current one.
#pragma once
#include <string>
#include <vector>

#include "afg/framegen.hpp"
#include "afg/params.hpp"
#include "afg/neural_look.hpp"
#include "afg/post.hpp"
#include "afg_vk/context.hpp"

namespace vkx {

class FrameGenEngine {
public:
    static constexpr int kRing = 4;   // must match afg::FrameStore::kSlots
    static constexpr int kPairs = 3;  // must match afg::FrameStore::kPairs

    struct EstimateStats {
        float mean_cost = 0, scene_score = 0, mean_zcost = 0;
        float max_zcost = 0;  // 0 => bit-identical capture (game did not render a new frame)
        uint32_t blocks = 0;
    };

    bool init(Context& ctx, int width, int height, const afg::Params& p, std::string* err);
    void destroy(Context& ctx);
    ~FrameGenEngine() = default;

    // Descriptor set (set = 1) wrapping a sampled source image view in
    // SHADER_READ_ONLY_OPTIMAL. Cache one per imported buffer on Android.
    VkDescriptorSet make_src_set(Context& ctx, VkImageView view);
    void free_src_set(Context& ctx, VkDescriptorSet set);

    void cmd_ingest(VkCommandBuffer cb, VkDescriptorSet src_set, int slot);
    // prevPair: pair holding the motion that ends at slotA (temporal predictors
    // when params().temporal is set), or -1.
    void cmd_estimate(VkCommandBuffer cb, int slotA, int slotB, int pair = 0, int prevPair = -1);
    void cmd_synth(VkCommandBuffer cb, int slotA, int slotB, float t, bool debug_tint = false, int pair = 0);
    // Post passes (Aero SR upscale + look) from a ring layer, or from `out` when
    // srcLayer < 0, into final_image() at the size set by ensure_final().
    // history > 0 blends the look grid with the previous frame's (steadier look, no flicker).
    void cmd_post(VkCommandBuffer cb, int srcLayer, const afg::PostParams& p, float history = 0.f);
    // (Re)creates the post output at w x h. Waits for the device when it changes.
    bool ensure_final(Context& ctx, int w, int h);
    // Swap the AI realism network (e.g. the PC "XL" model file). The model must outlive the engine.
    bool load_neural(Context& ctx, const afg::nl::Model& m);
    VkImage final_image() const { return final_.img; }
    // Copy the RGBA8 texel (x, y) of a ring slot to host memory (capture checks);
    // read it with read_probe() after the submission completed.
    void cmd_probe(VkCommandBuffer cb, int slot, int x, int y);
    uint32_t read_probe() const { return probe_.mapped ? *static_cast<const uint32_t*>(probe_.mapped) : 0; }
    int final_width() const { return finalW_; }
    int final_height() const { return finalH_; }
    // Copy a pair's stats to host-visible memory; read after the submit completes.
    void cmd_readback_stats(VkCommandBuffer cb, int pair);
    EstimateStats read_stats(int pair) const;

    VkImage output_image() const { return out_.img; }
    VkImage ring_image() const { return ring_.img; }
    int width() const { return W_; }
    int height() const { return H_; }
    void set_params(const afg::Params& p) { p_ = p; }
    const afg::Params& params() const { return p_; }
    // Mismatch range over which synthesis switches from blending both frames to
    // showing one (lower = less ghosting, slightly more judder). Next cmd_synth.
    void set_occlusion(float lo, float hi) { p_.occ_lo = lo, p_.occ_hi = hi; }

    // --- Synchronous helpers for desktop tools and tests ---------------------
    bool upload(Context& ctx, int slot, const afg::ImageRGBA8& img);
    bool run(Context& ctx, int slotA, int slotB, float t, afg::ImageRGBA8& out, bool readback = true, int pair = 0,
             int prevPair = -1);
    bool download_flow(Context& ctx, afg::FlowField& f, int pair = 0);  // final L0 field of a pair
    bool download_output(Context& ctx, afg::ImageRGBA8& out);
    bool post(Context& ctx, int srcLayer, const afg::PostParams& p, int dw, int dh, afg::ImageRGBA8& out);

private:
    struct Pipe {
        VkPipeline p = VK_NULL_HANDLE;
    };
    int W_ = 0, H_ = 0, levels_ = 0;
    afg::Params p_;
    std::vector<afg::Dims> ldims_, gdims_;
    std::vector<int> pyrOff_;   // per level, within one slot
    int pyrSlot_ = 0;           // floats per slot
    int flowTotal_ = 0;         // vec4 entries per pair
    std::vector<int> flowOff_;  // regions: 2l, 2l+1 per level, then 2n (subpel), 2n+1 (final), 2n+2 (temporal)

    Image ring_, out_, upload_;
    Buffer pyr_, flow_, stats_, statsHost_, staging_;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set0Layout_ = VK_NULL_HANDLE, set1Layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set0_ = VK_NULL_HANDLE, uploadSet_ = VK_NULL_HANDLE;
    Pipe ingest_, down_, search_, median_, synth_, tproj_, postReduce_, post_p_;
    Image final_;
    Buffer post_, probe_, nl_;
    Pipe nlInput_, nlConv_, nlFc_;
    int nlScratch_ = 0, nlTotal_ = 0, nlGridOff_ = 0, nlGw_ = 1, nlGh_ = 1;
    void cmd_neural(VkCommandBuffer cb, int srcLayer, float history);
    bool alloc_neural(Context& ctx, const afg::nl::Model& m);
    const afg::nl::Model* nlModel_ = nullptr;
    int finalW_ = 0, finalH_ = 0, postGw_ = 0, postGh_ = 0;
    void write_post_descriptors(Context& ctx);
    bool uploadReady_ = false;

    bool make_pipeline(Context& ctx, const uint32_t* code, size_t bytes, Pipe& out);
    void dispatch(VkCommandBuffer cb, const Pipe& p, const void* pc, uint32_t pcSize, int nx, int ny);
    int pyr(int slot, int level) const { return slot * pyrSlot_ + pyrOff_[level]; }
    int fl(int pair, int region) const { return pair * flowTotal_ + flowOff_[region]; }
    static constexpr int kStatsWords = 16;  // per pair
};

}  // namespace vkx
