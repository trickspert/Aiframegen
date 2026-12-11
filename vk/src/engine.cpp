#include "afg_vk/engine.hpp"

#include <algorithm>
#include <cstring>

#include "afg/neural_look.hpp"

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
const uint32_t kTproj[] = {
#include "tproj.spv.inc"
};
const uint32_t kPostReduce[] = {
#include "post_reduce.spv.inc"
};
const uint32_t kPost[] = {
#include "post.spv.inc"
};
const uint32_t kNlInput[] = {
#include "nl_input.spv.inc"
};
const uint32_t kNlConv[] = {
#include "nl_conv.spv.inc"
};
const uint32_t kNlFc[] = {
#include "nl_fc.spv.inc"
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
    float lambda, mu, lambdaCap, step;
    int prevOff, keyOff, g0w, g0h, level, temporal;
    float temporalCap;
};
struct PcTproj {
    int mode, g0w, g0h, prevOff, keyOff;
};
struct PcPostReduce {
    int mode, W, H, srcLayer, gw, gh, rawOff, outOff;
    float bloomThr, history;
};
struct PcPost {
    int W, H, DW, DH, srcLayer, upscale, grid, gw, gh, gridOff;
    float sharpen, clarity, hdr, contrast, vibrance, warmth, bloom, vignette;
    float shadows, shine;
    float neural;
    int nlGridOff, nlGw, nlGh, nlGw1, nlGb1, nlGw2, nlGb2, nlNb;
};
static_assert(sizeof(PcPost) <= 128, "post push constants");
struct PcNlInput {
    int W, H, srcLayer, lw, lh, outOff;
};
struct PcNlConv {
    int inOff, outOff, wOff, bOff, cin, cout, iw, ih, ow, oh, stride, relu, k, addOff;
    float history;
};
struct PcNlFc {
    int inOff, n, w1, b1, w2, b2, outOff, feat;
};
int cdiv(int a, int b) { return (a + b - 1) / b; }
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
    int synthRadius;
    int ai;
    float aiGate;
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
    for (int k = 0; k < 3; ++k) {  // subpel + final + temporal projection, all on the L0 grid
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
    postGw_ = (W_ + afg::kPostCell - 1) / afg::kPostCell;
    postGh_ = (H_ + afg::kPostCell - 1) / afg::kPostCell;
    if (!ctx.create_buffer(VkDeviceSize(postGw_) * postGh_ * 16 * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, dl, post_))
        return fail("post buffer");
    if (!ctx.create_buffer(16, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, probe_))
        return fail("probe buffer");
    finalW_ = W_, finalH_ = H_;
    if (!ctx.create_image(W_, H_, 1, fmt, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, final_))
        return fail("final image");
    if (!alloc_neural(ctx, afg::nl::phone_model())) return fail("neural look buffer");

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(ctx.device, &sci, nullptr, &sampler_) != VK_SUCCESS) return fail("sampler");

    const VkShaderStageFlags cs = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding b0[10] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, cs, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, cs, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, cs, nullptr},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, cs, nullptr},   // final (post output)
        {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},  // post grid
        {8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, cs, nullptr},  // out, sampled by post
        {9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, cs, nullptr},          // neural look weights + scratch
    };
    VkDescriptorSetLayoutCreateInfo dl0{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl0.bindingCount = 10;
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

    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 + 64},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3}};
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
    write_post_descriptors(ctx);

    if (!make_pipeline(ctx, kIngest, sizeof(kIngest), ingest_) || !make_pipeline(ctx, kDown, sizeof(kDown), down_) ||
        !make_pipeline(ctx, kSearch, sizeof(kSearch), search_) || !make_pipeline(ctx, kMedian, sizeof(kMedian), median_) ||
        !make_pipeline(ctx, kSynth, sizeof(kSynth), synth_) || !make_pipeline(ctx, kTproj, sizeof(kTproj), tproj_) ||
        !make_pipeline(ctx, kPostReduce, sizeof(kPostReduce), postReduce_) || !make_pipeline(ctx, kPost, sizeof(kPost), post_p_) ||
        !make_pipeline(ctx, kNlInput, sizeof(kNlInput), nlInput_) || !make_pipeline(ctx, kNlConv, sizeof(kNlConv), nlConv_) ||
        !make_pipeline(ctx, kNlFc, sizeof(kNlFc), nlFc_))
        return fail("compute pipeline creation");

    VkCommandBuffer cb = ctx.begin_once();
    image_layout(cb, ring_.img, kRing, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                 0, kCS, kRW);
    image_layout(cb, out_.img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                 kCS, kRW);
    image_layout(cb, final_.img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                 kCS, kRW);
    vkCmdFillBuffer(cb, stats_.buf, 0, VK_WHOLE_SIZE, 0);
    if (!ctx.submit_once(cb)) return fail("initial layout transition");
    return true;
}

void FrameGenEngine::destroy(Context& ctx) {
    if (!ctx.device) return;
    vkDeviceWaitIdle(ctx.device);
    for (Pipe* p : {&ingest_, &down_, &search_, &median_, &synth_, &tproj_, &postReduce_, &post_p_, &nlInput_, &nlConv_, &nlFc_})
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
    ctx.destroy_image(final_);
    ctx.destroy_buffer(post_);
    ctx.destroy_buffer(probe_);
    ctx.destroy_buffer(nl_);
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

void FrameGenEngine::cmd_estimate(VkCommandBuffer cb, int a, int b, int pair, int prevPair) {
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
    s.step = 0.5f;
    s.g0w = gdims_[0].w, s.g0h = gdims_[0].h;
    s.temporalCap = p_.temporal_cap;
    const bool temporal = p_.temporal && prevPair >= 0 && prevPair < kPairs && prevPair != pair && n > 1;
    if (temporal) {  // project the previous pair's motion one interval forward
        PcTproj t{0, s.g0w, s.g0h, fl(prevPair, 2 * n + 1), fl(pair, 2 * n + 2)};
        const int cnt = s.g0w * s.g0h;
        for (int m = 0; m < 3; ++m) {
            t.mode = m;
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, tproj_.p);
            vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(t), &t);
            vkCmdDispatch(cb, uint32_t((cnt + 63) / 64), 1, 1);
            cs_barrier(cb);
        }
        s.temporal = 1;
        s.prevOff = t.prevOff;
        s.keyOff = t.keyOff;
    }

    s.mode = 0;
    s.lw = ldims_[c].w, s.lh = ldims_[c].h, s.gw = gdims_[c].w, s.gh = gdims_[c].h;
    s.offA = pyr(a, c), s.offB = pyr(b, c), s.outOff = fl(pair, 2 * c);
    dispatch(cb, search_, &s, sizeof(s), s.gw, s.gh);
    cs_barrier(cb);
    median(c, fl(pair, 2 * c), fl(pair, 2 * c + 1), 0);

    for (int l = c - 1; l >= 0; --l) {
        s.mode = 1;
        s.level = l;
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
    s.temporal = 0;
    dispatch(cb, search_, &s, sizeof(s), s.gw, s.gh);
    cs_barrier(cb);
    int last = fl(pair, 2 * n);
    if (p_.qpel) {  // quarter-pixel pass; region 0 (L0 raw search) is free by now
        s.step = 0.25f;
        s.inOff = last, s.outOff = fl(pair, 0);
        dispatch(cb, search_, &s, sizeof(s), s.gw, s.gh);
        cs_barrier(cb);
        last = s.outOff;
    }
    median(0, last, fl(pair, 2 * n + 1), 1);
}

void FrameGenEngine::cmd_synth(VkCommandBuffer cb, int a, int b, float t, bool tint, int pair) {
    // The previous consumer of `out` (blit/copy) must finish before we overwrite it.
    barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT | kCS, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT, kCS,
            VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set0_, 0, nullptr);
    PcSynth ps{W_, H_, gdims_[0].w, gdims_[0].h, fl(pair, 2 * levels_ + 1), a, b, t,
               p_.kappa, p_.kappa_cap, p_.occ_lo, p_.occ_hi, p_.occ_min_sep, p_.occ_margin, p_.scene_cut, p_.scene_floor, tint ? 1 : 0,
               pair * kStatsWords, p_.sharp, p_.synth_radius, p_.ai, p_.ai_gate};
    dispatch(cb, synth_, &ps, sizeof(ps), W_, H_);
    barrier(cb, kCS, VK_ACCESS_SHADER_WRITE_BIT, kCS | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}

void FrameGenEngine::write_post_descriptors(Context& ctx) {
    VkDescriptorImageInfo fin{VK_NULL_HANDLE, final_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo pb{post_.buf, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo outS{sampler_, out_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo nb{nl_.buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[4] = {};
    for (int i = 0; i < 4; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set0_;
        w[i].dstBinding = uint32_t(6 + i);
        w[i].descriptorCount = 1;
    }
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[0].pImageInfo = &fin;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[1].pBufferInfo = &pb;
    w[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[2].pImageInfo = &outS;
    w[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[3].pBufferInfo = &nb;
    vkUpdateDescriptorSets(ctx.device, 4, w, 0, nullptr);
}

void FrameGenEngine::cmd_probe(VkCommandBuffer cb, int slot, int x, int y) {
    barrier(cb, kCS, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy reg{};
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(slot), 1};
    reg.imageOffset = {std::clamp(x, 0, W_ - 1), std::clamp(y, 0, H_ - 1), 0};
    reg.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(cb, ring_.img, VK_IMAGE_LAYOUT_GENERAL, probe_.buf, 1, &reg);
    barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
}

bool FrameGenEngine::alloc_neural(Context& ctx, const afg::nl::Model& m) {
    if (int(m.w.size()) != m.L.total) return false;
    const auto& c = m.cfg;
    const int lw = c.lw, lh = c.lh, a = lw * lh, F = c.feat;
    const int s16 = cdiv(lw, 16) * cdiv(lh, 16);
    nlScratch_ = m.L.total;
    nlTotal_ = nlScratch_ + 3 * a + c.ch[0] * cdiv(lw, 2) * cdiv(lh, 2) + c.ch[1] * cdiv(lw, 4) * cdiv(lh, 4) +
               c.ch[2] * cdiv(lw, 8) * cdiv(lh, 8) + c.ch[3] * s16 + 2 * F * s16 + F * cdiv(lw, 32) * cdiv(lh, 32) +
               F * cdiv(lw, 64) * cdiv(lh, 64) + F + afg::nl::kCoeffs * c.nb * s16 + 64;
    ctx.destroy_buffer(nl_);
    if (!ctx.create_buffer(VkDeviceSize(nlTotal_) * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, nl_))
        return false;
    Buffer st;
    if (!ctx.create_buffer(VkDeviceSize(m.w.size()) * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, st))
        return false;
    std::memcpy(st.mapped, m.w.data(), m.w.size() * 4);
    VkCommandBuffer cb = ctx.begin_once();
    VkBufferCopy bc{0, 0, VkDeviceSize(m.w.size()) * 4};
    vkCmdCopyBuffer(cb, st.buf, nl_.buf, 1, &bc);
    vkCmdFillBuffer(cb, nl_.buf, VkDeviceSize(nlScratch_) * 4, VkDeviceSize(nlTotal_ - nlScratch_) * 4, 0);
    const bool ok = ctx.submit_once(cb);
    ctx.destroy_buffer(st);
    nlModel_ = &m;
    return ok;
}

bool FrameGenEngine::load_neural(Context& ctx, const afg::nl::Model& m) {
    vkDeviceWaitIdle(ctx.device);
    if (!alloc_neural(ctx, m)) return false;
    write_post_descriptors(ctx);
    return true;
}

bool FrameGenEngine::ensure_final(Context& ctx, int w, int h) {
    if (w == finalW_ && h == finalH_ && final_.img) return true;
    vkDeviceWaitIdle(ctx.device);  // the descriptor set may be referenced by pending work
    ctx.destroy_image(final_);
    if (!ctx.create_image(w, h, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                          final_))
        return false;
    finalW_ = w, finalH_ = h;
    VkCommandBuffer cb = ctx.begin_once();
    image_layout(cb, final_.img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                 kCS, kRW);
    if (!ctx.submit_once(cb)) return false;
    write_post_descriptors(ctx);
    return true;
}

void FrameGenEngine::cmd_neural(VkCommandBuffer cb, int srcLayer, float history) {
    const auto& L = nlModel_->L;
    const auto& cfg = nlModel_->cfg;
    const int lw = W_ >= H_ ? cfg.lw : cfg.lh, lh = W_ >= H_ ? cfg.lh : cfg.lw;
    int off = nlScratch_;
    auto take = [&](int n) {
        const int o = off;
        off += n;
        return o;
    };
    const int lo = take(3 * lw * lh);
    PcNlInput in{W_, H_, srcLayer, lw, lh, lo};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, nlInput_.p);
    vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(in), &in);
    vkCmdDispatch(cb, groups(lw), groups(lh), 1);
    cs_barrier(cb);
    auto conv = [&](const afg::nl::Layer& l, int inOff, int iw, int ih, int s, bool relu, int& ow, int& oh, int addOff = -1,
                    int outOff = -1, float hist = 0.f) {
        ow = (iw - 1) / s + 1, oh = (ih - 1) / s + 1;
        if (outOff < 0) outOff = take(l.cout * ow * oh);
        PcNlConv c{inOff, outOff, l.w, l.b, l.cin, l.cout, iw, ih, ow, oh, s, relu ? 1 : 0, l.k, addOff, hist};
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, nlConv_.p);
        vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c);
        vkCmdDispatch(cb, groups(ow), groups(oh), uint32_t(l.cout));
        cs_barrier(cb);
        return outOff;
    };
    int w1, h1, w2, h2, w3, h3, w4, h4, t1, t2, g1w, g1h, g2w, g2h;
    const int a1 = conv(L.c1, lo, lw, lh, 2, true, w1, h1);
    const int a2 = conv(L.c2, a1, w1, h1, 2, true, w2, h2);
    const int a3 = conv(L.c3, a2, w2, h2, 2, true, w3, h3);
    const int f = conv(L.c4, a3, w3, h3, 2, true, w4, h4);
    const int l1 = conv(L.l1, f, w4, h4, 1, true, t1, t2);
    const int loc = conv(L.l2, l1, w4, h4, 1, false, t1, t2);
    const int g1 = conv(L.g1, f, w4, h4, 2, true, g1w, g1h);
    const int g2 = conv(L.g2, g1, g1w, g1h, 2, true, g2w, g2h);
    const int glo = take(cfg.feat);
    PcNlFc fc{g2, g2w * g2h, L.f1.w, L.f1.b, L.f2.w, L.f2.b, glo, cfg.feat};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, nlFc_.p);
    vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fc), &fc);
    vkCmdDispatch(cb, 1, 1, 1);
    cs_barrier(cb);
    // The grid lives at a fixed offset (end of the buffer) so its history survives frames.
    nlGridOff_ = nlTotal_ - afg::nl::kCoeffs * cfg.nb * w4 * h4;
    conv(L.fuse, loc, w4, h4, 1, false, t1, t2, glo, nlGridOff_, history);
    nlGw_ = w4, nlGh_ = h4;
}

void FrameGenEngine::cmd_post(VkCommandBuffer cb, int srcLayer, const afg::PostParams& p, float history) {
    // Sources were written by compute (ingest/synth); the previous frame's final
    // image may still be read by the transfer that copied it to the swapchain.
    barrier(cb, kCS | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT, kCS, kRW);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set0_, 0, nullptr);
    const bool grid = p.needs_grid();
    const int cells = postGw_ * postGh_;
    if (p.neural > 0.f) cmd_neural(cb, srcLayer, history);
    if (grid) {
        PcPostReduce r{0, W_, H_, srcLayer, postGw_, postGh_, 0, cells, p.bloom_thr, std::clamp(history, 0.f, 0.95f)};
        dispatch(cb, postReduce_, &r, sizeof(r), postGw_, postGh_);
        cs_barrier(cb);
        r.mode = 1;
        dispatch(cb, postReduce_, &r, sizeof(r), postGw_, postGh_);
        cs_barrier(cb);
    }
    PcPost pp{W_, H_, finalW_, finalH_, srcLayer, p.upscale, grid ? 1 : 0, postGw_, postGh_, cells,
              p.sharpen, p.clarity, p.hdr, p.contrast, p.vibrance, p.warmth, p.bloom, p.vignette, p.shadows, p.shine,
              p.neural, nlGridOff_, nlGw_, nlGh_, nlModel_->L.gw1.w, nlModel_->L.gw1.b, nlModel_->L.gw2.w,
              nlModel_->L.gw2.b, nlModel_->cfg.nb};
    dispatch(cb, post_p_, &pp, sizeof(pp), finalW_, finalH_);
    barrier(cb, kCS, VK_ACCESS_SHADER_WRITE_BIT, kCS | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}

bool FrameGenEngine::post(Context& ctx, int srcLayer, const afg::PostParams& p, int dw, int dh, afg::ImageRGBA8& out) {
    if (!ensure_final(ctx, dw, dh)) return false;
    VkCommandBuffer cb = ctx.begin_once();
    cmd_post(cb, srcLayer, p);
    if (!ctx.submit_once(cb)) return false;
    Buffer tmp;
    if (!ctx.create_buffer(VkDeviceSize(dw) * dh * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, tmp))
        return false;
    cb = ctx.begin_once();
    VkBufferImageCopy reg{};
    reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    reg.imageExtent = {uint32_t(dw), uint32_t(dh), 1};
    vkCmdCopyImageToBuffer(cb, final_.img, VK_IMAGE_LAYOUT_GENERAL, tmp.buf, 1, &reg);
    const bool ok = ctx.submit_once(cb);
    if (ok) {
        out = afg::ImageRGBA8(dw, dh);
        std::memcpy(out.px.data(), tmp.mapped, out.px.size());
    }
    ctx.destroy_buffer(tmp);
    return ok;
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

bool FrameGenEngine::run(Context& ctx, int a, int b, float t, afg::ImageRGBA8& out, bool readback, int pair, int prevPair) {
    VkCommandBuffer cb = ctx.begin_once();
    cmd_estimate(cb, a, b, pair, prevPair);
    cmd_synth(cb, a, b, t, false, pair);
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

bool FrameGenEngine::download_flow(Context& ctx, afg::FlowField& f, int pair) {
    const int gw = gdims_[0].w, gh = gdims_[0].h;
    Buffer tmp;
    if (!ctx.create_buffer(VkDeviceSize(gw) * gh * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, tmp))
        return false;
    VkCommandBuffer cb = ctx.begin_once();
    VkBufferCopy bc{VkDeviceSize(fl(pair, 2 * levels_ + 1)) * 16, 0, VkDeviceSize(gw) * gh * 16};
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
