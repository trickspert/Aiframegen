#include "afg_vk/engine.hpp"

#include <algorithm>
#include <cstring>

namespace vkx {

namespace {
const uint32_t kIngest[] = {
#include "ingest.spv.inc"
};
const uint32_t kDown[] = {
#include "down.spv.inc"
};
const uint32_t kSearch[] = {
#include "search.spv.inc"
};
const uint32_t kMedian[] = {
#include "median.spv.inc"
};
const uint32_t kSynth[] = {
#include "synth.spv.inc"
};

// Push-constant blocks; field order must match the shaders exactly.
struct PcIngest {
    int W, H, l0w, l0h, l0off, slot;
};
struct PcDown {
    int iw, ih, ioff, ow, oh, ooff;
};
struct PcSearch {
    int mode, lw, lh, gw, gh, offA, offB, inOff, pgw, pgh, outOff, radius;
    float lambda, mu, lambdaCap;
};
struct PcMedian {
    int lw, lh, gw, gh, offA, offB, inOff, outOff;
    float slack;
    int accumulate;
    int statsBase;
};
struct PcSynth {
    int W, H, gw, gh, flowOff, slotA, slotB;
    float t, kappa, kappaCap, occLo, occHi, occMinSep, occMargin, sceneCut, sceneFloor;
    int debugTint;
    int statsBase;
    int sharp;
};
static_assert(sizeof(PcSynth) <= 128 && sizeof(PcSearch) <= 128, "push constants exceed guaranteed 128 bytes");

constexpr VkPipelineStageFlags kCS = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr VkAccessFlags kRW = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;

void cs_barrier(VkCommandBuffer cb) { barrier(cb, kCS, VK_ACCESS_SHADER_WRITE_BIT, kCS, kRW); }
uint32_t groups(int n) { return uint32_t((n + 7) / 8); }
}  // namespace

bool FrameGenEngine::make_pipeline(Context& ctx, const uint32_t* code, size_t bytes, Pipe& out) {
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = bytes;
    smci.pCode = code;
    VkShaderModule mod;
    if (vkCreateShaderModule(ctx.device, &smci, nullptr, &mod) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = mod;
    cpci.stage.pName = "main";
    cpci.layout = layout_;
    const VkResult r = vkCreateComputePipelines(ctx.device, VK_NULL_HANDLE, 1, &cpci, nullptr, &out.p);
    vkDestroyShaderModule(ctx.device, mod, nullptr);
    return r == VK_SUCCESS;
}

bool FrameGenEngine::init(Context& ctx, int width, int height, const afg::Params& p, std::string* err) {
    auto fail = [&](const char* m) {
        if (err) *err = m;
        destroy(ctx);
        return false;
    };
    if (width < 16 || height < 16) return fail("frame too small");
    W_ = width;
    H_ = height;
    p_ = p;
    levels_ = p.levels > 0 ? std::min(p.levels, afg::kMaxLevels) : afg::auto_levels(W_, H_);

    ldims_.clear();
    gdims_.clear();
    pyrOff_.clear();
    flowOff_.clear();
    int pyrTotal = 0, flowTotal = 0;
    for (int l = 0; l < levels_; ++l) {
        ldims_.push_back(afg::level_dims(W_, H_, l));
        gdims_.push_back(afg::grid_dims(ldims_.back()));
        pyrOff_.push_back(pyrTotal);
        pyrTotal += ldims_.back().w * ldims_.back().h;
    }
    pyrSlot_ = pyrTotal;
    for (int l = 0; l < levels_; ++l)
        for (int k = 0; k < 2; ++k) {
            flowOff_.push_back(flowTotal);
            flowTotal += gdims_[l].w * gdims_[l].h;
        }
    for (int k = 0; k < 2; ++k) {  // subpel + final, both on the L0 grid
        flowOff_.push_back(flowTotal);
        flowTotal += gdims_[0].w * gdims_[0].h;
    }
    flowTotal_ = flowTotal;

    const VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    if (!ctx.create_image(W_, H_, kRing, fmt,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, ring_))
        return fail("ring image");
    if (!ctx.create_image(W_, H_, 1, fmt,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, out_))
        return fail("output image");
    const VkMemoryPropertyFlags dl = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (!ctx.create_buffer(VkDeviceSize(pyrSlot_) * kRing * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, dl, pyr_))
        return fail("pyramid buffer");
    if (!ctx.create_buffer(VkDeviceSize(flowTotal) * 16 * kPairs,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, dl, flow_))
        return fail("flow buffer");
    if (!ctx.create_buffer(VkDeviceSize(kStatsWords) * 4 * kPairs, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT, dl, stats_))
        return fail("stats buffer");
    if (!ctx.create_buffer(VkDeviceSize(kStatsWords) * 4 * kPairs, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, statsHost_))
        return fail("stats readback buffer");

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(ctx.device, &sci, nullptr, &sampler_) != VK_SUCCESS) return fail("sampler");

    const VkShaderStageFlags cs = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding b0[6] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, cs, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, cs, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, cs, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo dl0{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl0.bindingCount = 6;
    dl0.pBindings = b0;
    if (vkCreateDescriptorSetLayout(ctx.device, &dl0, nullptr, &set0Layout_) != VK_SUCCESS) return fail("set0 layout");
    VkDescriptorSetLayoutBinding b1 = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, cs, nullptr};
    VkDescriptorSetLayoutCreateInfo dl1{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl1.bindingCount = 1;
    dl1.pBindings = &b1;
    if (vkCreateDescriptorSetLayout(ctx.device, &dl1, nullptr, &set1Layout_) != VK_SUCCESS) return fail("set1 layout");

    VkDescriptorSetLayout sets[2] = {set0Layout_, set1Layout_};
    VkPushConstantRange pcr{cs, 0, 128};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 2;
    plci.pSetLayouts = sets;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(ctx.device, &plci, nullptr, &layout_) != VK_SUCCESS) return fail("pipeline layout");

    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 + 64},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2}};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpci.maxSets = 1 + 64;
    dpci.poolSizeCount = 3;
    dpci.pPoolSizes = ps;
    if (vkCreateDescriptorPool(ctx.device, &dpci, nullptr, &pool_) != VK_SUCCESS) return fail("descriptor pool");
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &set0Layout_;
    if (vkAllocateDescriptorSets(ctx.device, &dsai, &set0_) != VK_SUCCESS) return fail("set0 alloc");

    VkDescriptorImageInfo ringSampled{sampler_, ring_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo bufs[3] = {{pyr_.buf, 0, VK_WHOLE_SIZE}, {flow_.buf, 0, VK_WHOLE_SIZE}, {stats_.buf, 0, VK_WHOLE_SIZE}};
    VkDescriptorImageInfo outStore{VK_NULL_HANDLE, out_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo ringStore{VK_NULL_HANDLE, ring_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[6] = {};
    for (int i = 0; i < 6; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set0_;
        w[i].dstBinding = uint32_t(i);
        w[i].descriptorCount = 1;
    }
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo = &ringSampled;
    for (int i = 1; i <= 3; ++i) {
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bufs[i - 1];
    }
    w[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[4].pImageInfo = &outStore;
    w[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[5].pImageInfo = &ringStore;
    vkUpdateDescriptorSets(ctx.device, 6, w, 0, nullptr);

    if (!make_pipeline(ctx, kIngest, sizeof(kIngest), ingest_) || !make_pipeline(ctx, kDown, sizeof(kDown), down_) ||
        !make_pipeline(ctx, kSearch, sizeof(kSearch), search_) || !make_pipeline(ctx, kMedian, sizeof(kMedian), median_) ||
        !make_pipeline(ctx, kSynth, sizeof(kSynth), synth_))
        return fail("compute pipeline creation");

    VkCommandBuffer cb = ctx.begin_once();
    image_layout(cb, ring_.img, kRing, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                 0, kCS, kRW);
    image_layout(cb, out_.img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                 kCS, kRW);
    vkCmdFillBuffer(cb, stats_.buf, 0, VK_WHOLE_SIZE, 0);
    if (!ctx.submit_once(cb)) return fail("initial layout transition");
    return true;
}

void FrameGenEngine::destroy(Context& ctx) {
    if (!ctx.device) return;
    vkDeviceWaitIdle(ctx.device);
    for (Pipe* p : {&ingest_, &down_, &search_, &median_, &synth_})
        if (p->p) vkDestroyPipeline(ctx.device, p->p, nullptr), p->p = VK_NULL_HANDLE;
    if (pool_) vkDestroyDescriptorPool(ctx.device, pool_, nullptr);
    if (layout_) vkDestroyPipelineLayout(ctx.device, layout_, nullptr);
    if (set0Layout_) vkDestroyDescriptorSetLayout(ctx.device, set0Layout_, nullptr);
    if (set1Layout_) vkDestroyDescriptorSetLayout(ctx.device, set1Layout_, nullptr);
    if (sampler_) vkDestroySampler(ctx.device, sampler_, nullptr);
    pool_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    set0Layout_ = set1Layout_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE;
    set0_ = uploadSet_ = VK_NULL_HANDLE;
    ctx.destroy_image(ring_);
    ctx.destroy_image(out_);
    ctx.destroy_image(upload_);
    ctx.destroy_buffer(pyr_);
    ctx.destroy_buffer(flow_);
    ctx.destroy_buffer(stats_);
    ctx.destroy_buffer(statsHost_);
    ctx.destroy_buffer(staging_);
    uploadReady_ = false;
}

VkDescriptorSet FrameGenEngine::make_src_set(Context& ctx, VkImageView view) {
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &set1Layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(ctx.device, &dsai, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkDescriptorImageInfo ii{sampler_, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = 0;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(ctx.device, 1, &w, 0, nullptr);
    return set;
}

void FrameGenEngine::free_src_set(Context& ctx, VkDescriptorSet set) {
    if (set) vkFreeDescriptorSets(ctx.device, pool_, 1, &set);
}

void FrameGenEngine::dispatch(VkCommandBuffer cb, const Pipe& p, const void* pc, uint32_t pcSize, int nx, int ny) {
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p.p);
    vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, pcSize, pc);
    vkCmdDispatch(cb, groups(nx), groups(ny), 1);
}

void FrameGenEngine::cmd_ingest(VkCommandBuffer cb, VkDescriptorSet src_set, int slot) {
    // Previous readers of this slot (synth) must finish before we overwrite it.
    barrier(cb, kCS | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, kCS, kRW);
    VkDescriptorSet sets[2] = {set0_, src_set};
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 2, sets, 0, nullptr);
    PcIngest pi{W_, H_, ldims_[0].w, ldims_[0].h, pyr(slot, 0), slot};
    dispatch(cb, ingest_, &pi, sizeof(pi), (W_ + 1) / 2, (H_ + 1) / 2);
    for (int l = 1; l < levels_; ++l) {
        cs_barrier(cb);
        PcDown pd{ldims_[l - 1].w, ldims_[l - 1].h, pyr(slot, l - 1), ldims_[l].w, ldims_[l].h, pyr(slot, l)};
        dispatch(cb, down_, &pd, sizeof(pd), ldims_[l].w, ldims_[l].h);
    }
    cs_barrier(cb);
}

void FrameGenEngine::cmd_estimate(VkCommandBuffer cb, int a, int b, int pair) {
    // Earlier submissions may still read this pair's field/stats (synth): WAR.
    barrier(cb, kCS | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
            kCS | VK_PIPELINE_STAGE_TRANSFER_BIT, kRW | VK_ACCESS_TRANSFER_WRITE_BIT);
    const int sb = pair * kStatsWords;
    vkCmdFillBuffer(cb, stats_.buf, VkDeviceSize(sb) * 4, VkDeviceSize(kStatsWords) * 4, 0);
    barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kCS, kRW);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set0_, 0, nullptr);
    const int n = levels_, c = n - 1;

    auto median = [&](int l, int in, int out, int acc) {
        PcMedian pm{ldims_[l].w, ldims_[l].h, gdims_[l].w, gdims_[l].h, pyr(a, l), pyr(b, l), in, out, p_.median_slack, acc, sb};
        dispatch(cb, median_, &pm, sizeof(pm), gdims_[l].w, gdims_[l].h);
        cs_barrier(cb);
    };
    PcSearch s{};
    s.lambda = p_.lambda;
    s.mu = p_.mu;
    s.radius = p_.coarse_radius;
    s.lambdaCap = p_.lambda_cap;

    s.mode = 0;
    s.lw = ldims_[c].w, s.lh = ldims_[c].h, s.gw = gdims_[c].w, s.gh = gdims_[c].h;
    s.offA = pyr(a, c), s.offB = pyr(b, c), s.outOff = fl(pair, 2 * c);
    dispatch(cb, search_, &s, sizeof(s), s.gw, s.gh);
    cs_barrier(cb);
    median(c, fl(pair, 2 * c), fl(pair, 2 * c + 1), 0);

    for (int l = c - 1; l >= 0; --l) {
        s.mode = 1;
        s.radius = std::max(1, p_.local_radius);
        s.lw = ldims_[l].w, s.lh = ldims_[l].h, s.gw = gdims_[l].w, s.gh = gdims_[l].h;
        s.offA = pyr(a, l), s.offB = pyr(b, l);
        s.inOff = fl(pair, 2 * (l + 1) + 1), s.pgw = gdims_[l + 1].w, s.pgh = gdims_[l + 1].h;
        s.outOff = fl(pair, 2 * l);
        dispatch(cb, search_, &s, sizeof(s), s.gw, s.gh);
        cs_barrier(cb);
        median(l, fl(pair, 2 * l), fl(pair, 2 * l + 1), 0);
    }
    s.mode = 2;
    s.lw = ldims_[0].w, s.lh = ldims_[0].h, s.gw = gdims_[0].w, s.gh = gdims_[0].h;
    s.offA = pyr(a, 0), s.offB = pyr(b, 0), s.inOff = fl(pair, 1), s.outOff = fl(pair, 2 * n);
    dispatch(cb, search_, &s, sizeof(s), s.gw, s.gh);
    cs_barrier(cb);
    median(0, fl(pair, 2 * n), fl(pair, 2 * n + 1), 1);
}

void FrameGenEngine::cmd_synth(VkCommandBuffer cb, int a, int b, float t, bool tint, int pair) {
    // The previous consumer of `out` (blit/copy) must finish before we overwrite it.
    barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT | kCS, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT, kCS,
            VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set0_, 0, nullptr);
    PcSynth ps{W_, H_, gdims_[0].w, gdims_[0].h, fl(pair, 2 * levels_ + 1), a, b, t,
               p_.kappa, p_.kappa_cap, p_.occ_lo, p_.occ_hi, p_.occ_min_sep, p_.occ_margin, p_.scene_cut, p_.scene_floor, tint ? 1 : 0,
               pair * kStatsWords, p_.sharp};
    dispatch(cb, synth_, &ps, sizeof(ps), W_, H_);
    barrier(cb, kCS, VK_ACCESS_SHADER_WRITE_BIT, kCS | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}

void FrameGenEngine::cmd_readback_stats(VkCommandBuffer cb, int pair) {
    barrier(cb, kCS, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    const VkDeviceSize off = VkDeviceSize(pair) * kStatsWords * 4;
    VkBufferCopy bc{off, off, VkDeviceSize(kStatsWords) * 4};
    vkCmdCopyBuffer(cb, stats_.buf, statsHost_.buf, 1, &bc);
    barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
}

FrameGenEngine::EstimateStats FrameGenEngine::read_stats(int pair) const {
    EstimateStats s;
    if (!statsHost_.mapped) return s;
    const uint32_t* w = static_cast<const uint32_t*>(statsHost_.mapped) + pair * kStatsWords;
    s.blocks = w[2];
    const float nb = float(w[2] ? w[2] : 1);
    s.mean_cost = float(w[0]) * 1e-5f / nb;
    s.scene_score = float(w[1]) * 1e-4f / nb;
    s.mean_zcost = float(w[3]) * 1e-5f / nb;
    s.max_zcost = float(w[4]) * 1e-5f;
    return s;
}

// ----------------------------------------------------------- sync helpers ---

bool FrameGenEngine::upload(Context& ctx, int slot, const afg::ImageRGBA8& img) {
    if (img.w != W_ || img.h != H_ || slot < 0 || slot >= kRing) return false;
    const VkDeviceSize bytes = VkDeviceSize(W_) * H_ * 4;
    if (!staging_.buf && !ctx.create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                            staging_))
        return false;
    if (!upload_.img) {
        if (!ctx.create_image(W_, H_, 1, VK_FORMAT_R8G8B8A8_UNORM,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, upload_))
            return false;
        uploadSet_ = make_src_set(ctx, upload_.view);
        if (!uploadSet_) return false;
    }
    std::memcpy(staging_.mapped, img.px.data(), size_t(bytes));
    VkCommandBuffer cb = ctx.begin_once();
    image_layout(cb, upload_.img, 1, uploadReady_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kCS, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy reg{};
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {uint32_t(W_), uint32_t(H_), 1};
    vkCmdCopyBufferToImage(cb, staging_.buf, upload_.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    image_layout(cb, upload_.img, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kCS, VK_ACCESS_SHADER_READ_BIT);
    uploadReady_ = true;
    cmd_ingest(cb, uploadSet_, slot);
    return ctx.submit_once(cb);
}

bool FrameGenEngine::run(Context& ctx, int a, int b, float t, afg::ImageRGBA8& out, bool readback) {
    VkCommandBuffer cb = ctx.begin_once();
    cmd_estimate(cb, a, b);
    cmd_synth(cb, a, b, t);
    if (readback) {
        if (!staging_.buf && !ctx.create_buffer(VkDeviceSize(W_) * H_ * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                                staging_))
            return false;
        VkBufferImageCopy reg{};
        reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        reg.imageExtent = {uint32_t(W_), uint32_t(H_), 1};
        vkCmdCopyImageToBuffer(cb, out_.img, VK_IMAGE_LAYOUT_GENERAL, staging_.buf, 1, &reg);
    }
    if (!ctx.submit_once(cb)) return false;
    if (readback) {
        out = afg::ImageRGBA8(W_, H_);
        std::memcpy(out.px.data(), staging_.mapped, out.px.size());
    }
    return true;
}

bool FrameGenEngine::download_output(Context& ctx, afg::ImageRGBA8& out) {
    Buffer tmp;
    if (!ctx.create_buffer(VkDeviceSize(W_) * H_ * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, tmp))
        return false;
    VkCommandBuffer cb = ctx.begin_once();
    VkBufferImageCopy reg{};
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {uint32_t(W_), uint32_t(H_), 1};
    vkCmdCopyImageToBuffer(cb, out_.img, VK_IMAGE_LAYOUT_GENERAL, tmp.buf, 1, &reg);
    const bool ok = ctx.submit_once(cb);
    if (ok) {
        out = afg::ImageRGBA8(W_, H_);
        std::memcpy(out.px.data(), tmp.mapped, out.px.size());
    }
    ctx.destroy_buffer(tmp);
    return ok;
}

bool FrameGenEngine::download_flow(Context& ctx, afg::FlowField& f) {
    const int gw = gdims_[0].w, gh = gdims_[0].h;
    Buffer tmp;
    if (!ctx.create_buffer(VkDeviceSize(gw) * gh * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, tmp))
        return false;
    VkCommandBuffer cb = ctx.begin_once();
    VkBufferCopy bc{VkDeviceSize(fl(0, 2 * levels_ + 1)) * 16, 0, VkDeviceSize(gw) * gh * 16};
    vkCmdCopyBuffer(cb, flow_.buf, tmp.buf, 1, &bc);
    const bool ok = ctx.submit_once(cb);
    if (ok) {
        f = afg::FlowField(gw, gh);
        const float* v = static_cast<const float*>(tmp.mapped);
        for (int i = 0; i < gw * gh; ++i) {
            f.u[i] = {v[4 * i], v[4 * i + 1]};
            f.cost[i] = v[4 * i + 2];
            f.zcost[i] = v[4 * i + 3];
        }
    }
    ctx.destroy_buffer(tmp);
    return ok;
}

}  // namespace vkx
