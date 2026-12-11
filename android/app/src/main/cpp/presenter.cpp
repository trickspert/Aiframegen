#include "presenter.hpp"

#include <android/log.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "AeroFG", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "AeroFG", __VA_ARGS__)

namespace aero {

namespace {
constexpr uint64_t kProbePresents = 180;  // ~1.5 s at 120 Hz
// Two dark, unusual colours: unlikely in a game, not too bright to look at.
constexpr int kCodeA[3] = {37, 0, 61};
constexpr int kCodeB[3] = {0, 61, 37};
}  // namespace

static int64_t now_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

static bool has_ext(const std::vector<VkExtensionProperties>& v, const char* name) {
    for (auto& e : v)
        if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
}

// ------------------------------------------------------------------ setup ---

bool Presenter::create_device(std::string* err) {
    const char* instExt[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "AeroFrameGen";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = instExt;
    if (vkCreateInstance(&ici, nullptr, &inst_) != VK_SUCCESS) return *err = "vkCreateInstance failed (Vulkan 1.1 needed)", false;

    uint32_t n = 0;
    vkEnumeratePhysicalDevices(inst_, &n, nullptr);
    if (!n) return *err = "no Vulkan GPU", false;
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(inst_, &n, devs.data());
    phys_ = devs[0];

    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys_, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(phys_, &qn, qf.data());
    qfam_ = UINT32_MAX;
    for (uint32_t i = 0; i < qn; ++i)
        if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
            qfam_ = i;
            break;
        }
    if (qfam_ == UINT32_MAX) return *err = "no graphics+compute queue", false;

    uint32_t en = 0;
    vkEnumerateDeviceExtensionProperties(phys_, nullptr, &en, nullptr);
    std::vector<VkExtensionProperties> avail(en);
    vkEnumerateDeviceExtensionProperties(phys_, nullptr, &en, avail.data());
    std::vector<const char*> ext = {VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                                    VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME};
    for (const char* e : ext)
        if (!has_ext(avail, e)) return *err = std::string("missing device extension ") + e, false;
    // Required by the AHB extension (promoted to core in 1.1, but list if exposed).
    for (const char* e : {VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME, VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,
                          VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME})
        if (has_ext(avail, e)) ext.push_back(e);
    hasForeign_ = has_ext(avail, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);

    float prio = 1.f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = qfam_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = uint32_t(ext.size());
    dci.ppEnabledExtensionNames = ext.data();
    if (vkCreateDevice(phys_, &dci, nullptr, &dev_) != VK_SUCCESS) return *err = "vkCreateDevice failed", false;
    vkGetDeviceQueue(dev_, qfam_, 0, &queue_);
    getAhbProps_ = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        vkGetDeviceProcAddr(dev_, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (!getAhbProps_) return *err = "vkGetAndroidHardwareBufferPropertiesANDROID unavailable", false;
    if (!ctx_.adopt(inst_, phys_, dev_, qfam_, queue_, err)) return false;
    LOGI("GPU: %s", ctx_.device_name().c_str());
    return true;
}

bool Presenter::init(int capW, int capH, std::string* err) {
    capW_ = capW;
    capH_ = capH;
    if (!create_device(err)) return false;
    afg::Params params;
    if (!eng_.init(ctx_, capW, capH, params, err)) return false;
    {
        const VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!ctx_.create_image(1, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, u, markerA_) ||
            !ctx_.create_image(1, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, u, markerB_))
            return *err = "marker images", false;
        VkCommandBuffer cb = ctx_.begin_once();
        VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        const VkClearColorValue ca{{kCodeA[0] / 255.f, kCodeA[1] / 255.f, kCodeA[2] / 255.f, 1.f}};
        const VkClearColorValue cb2{{kCodeB[0] / 255.f, kCodeB[1] / 255.f, kCodeB[2] / 255.f, 1.f}};
        const std::pair<VkImage, const VkClearColorValue*> mk[2] = {{markerA_.img, &ca}, {markerB_.img, &cb2}};
        for (const auto& [img, col] : mk) {
            vkx::image_layout(cb, img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
            vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_GENERAL, col, 1, &r);
        }
        if (!ctx_.submit_once(cb)) return *err = "marker clear", false;
    }

    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = ctx_.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    vkAllocateCommandBuffers(dev_, &ai, &ingestCb_);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(dev_, &fci, nullptr, &ingestFence_);
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (Frame& f : frames_) {
        vkAllocateCommandBuffers(dev_, &ai, &f.cb);
        vkCreateFence(dev_, &fci, nullptr, &f.fence);
        VkFenceCreateInfo afci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        vkCreateFence(dev_, &afci, nullptr, &f.acquired);
    }

    pacer_ = afg::Pacer(afg::PacerConfig{});

    media_status_t st = AImageReader_newWithUsage(capW, capH, AIMAGE_FORMAT_RGBA_8888,
                                                  AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 4, &reader_);
    if (st != AMEDIA_OK) return *err = "AImageReader_newWithUsage failed " + std::to_string(int(st)), false;
    AImageReader_ImageListener l{this, &Presenter::on_image};
    AImageReader_setImageListener(reader_, &l);
    AImageReader_getWindow(reader_, &inputWindow_);
    LOGI("capture %dx%d ready", capW, capH);
    return true;
}

void Presenter::shutdown() {
    set_output(nullptr, nullptr);
    if (reader_) {
        AImageReader_setImageListener(reader_, nullptr);
        AImageReader_delete(reader_);  // also releases inputWindow_
        reader_ = nullptr;
        inputWindow_ = nullptr;
    }
    if (dev_) {
        std::lock_guard<std::mutex> lk(mu_);
        vkDeviceWaitIdle(dev_);
        release_imports();
        for (Frame& f : frames_) {
            if (f.fence) vkDestroyFence(dev_, f.fence, nullptr);
            if (f.acquired) vkDestroyFence(dev_, f.acquired, nullptr);
            f = Frame{};
        }
        if (ingestFence_) vkDestroyFence(dev_, ingestFence_, nullptr);
        ingestFence_ = VK_NULL_HANDLE;
        eng_.destroy(ctx_);
        ctx_.destroy_image(markerA_);
        ctx_.destroy_image(markerB_);
        ctx_.destroy();  // adopted: frees only the command pool
        vkDestroyDevice(dev_, nullptr);
        dev_ = VK_NULL_HANDLE;
    }
    if (inst_) vkDestroyInstance(inst_, nullptr);
    inst_ = VK_NULL_HANDLE;
}

afg::Params params_for(const Options& o) {
    afg::Params p = afg::preset_params(o.quality);
    // Normal = library defaults; strong = measured -0.2..0.4 dB PSNR on test
    // scenes but no double images where the two frames disagree.
    if (o.anti_ghost) p.occ_lo = 0.03f, p.occ_hi = 0.10f;
    return p;
}

afg::PostParams post_for(const Options& o) {
    afg::PostParams p = afg::look_preset(o.look, o.upscaler == 1);
    const float k = std::clamp(o.look_strength, 0.f, 1.5f);
    p.clarity *= k, p.hdr *= k, p.contrast *= k, p.vibrance *= k, p.warmth *= k, p.bloom *= k, p.vignette *= k;
    if (o.sharpen >= 0.f) p.sharpen = std::clamp(o.sharpen, 0.f, 1.f);
    if (o.neural > 0.f) p.neural = std::clamp(o.neural, 0.f, 1.f);
    return p;
}

void Presenter::set_options(const Options& o) {
    std::lock_guard<std::mutex> lk(mu_);
    opt_ = o;
    eng_.set_params(params_for(o));
    update_final_size();
}

void Presenter::update_final_size() {
    // Aero SR renders straight at the overlay's resolution; otherwise the post
    // passes run at capture resolution and the blit stretches (cheaper).
    int w = capW_, h = capH_;
    if (opt_.upscaler == 1 && swapchain_ && scExtent_.width && scExtent_.height) w = int(scExtent_.width), h = int(scExtent_.height);
    if (dev_ && (w != eng_.final_width() || h != eng_.final_height()) && !eng_.ensure_final(ctx_, w, h))
        LOGE("post output %dx%d allocation failed", w, h);
}

// ------------------------------------------------------------------ input ---

Presenter::Imported* Presenter::import(AHardwareBuffer* ahb) {
    auto it = imports_.find(ahb);
    if (it != imports_.end()) return &it->second;

    VkAndroidHardwareBufferFormatPropertiesANDROID fp{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID props{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    props.pNext = &fp;
    if (getAhbProps_(dev_, ahb, &props) != VK_SUCCESS || fp.format == VK_FORMAT_UNDEFINED) {
        LOGE("unsupported capture buffer format (external format %llu)", (unsigned long long)fp.externalFormat);
        return nullptr;
    }
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(ahb, &d);

    Imported im;
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.pNext = &ext;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fp.format;
    ici.extent = {d.width, d.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(dev_, &ici, nullptr, &im.img) != VK_SUCCESS) return nullptr;

    VkImportAndroidHardwareBufferInfoANDROID imp{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
    imp.buffer = ahb;
    VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    ded.pNext = &imp;
    ded.image = im.img;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.pNext = &ded;
    mai.allocationSize = props.allocationSize;
    mai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < 32; ++i)
        if (props.memoryTypeBits & (1u << i)) {
            mai.memoryTypeIndex = i;
            break;
        }
    if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev_, &mai, nullptr, &im.mem) != VK_SUCCESS) {
        vkDestroyImage(dev_, im.img, nullptr);
        return nullptr;
    }
    vkBindImageMemory(dev_, im.img, im.mem, 0);
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = im.img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fp.format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCreateImageView(dev_, &vci, nullptr, &im.view);
    im.set = eng_.make_src_set(ctx_, im.view);
    if (!im.set) {
        vkDestroyImageView(dev_, im.view, nullptr);
        vkDestroyImage(dev_, im.img, nullptr);
        vkFreeMemory(dev_, im.mem, nullptr);
        return nullptr;
    }
    AHardwareBuffer_acquire(ahb);
    im.ahb = ahb;
    LOGI("imported capture buffer %ux%u format %d", d.width, d.height, int(fp.format));
    return &imports_.emplace(ahb, im).first->second;
}

void Presenter::release_imports() {
    for (auto& [k, im] : imports_) {
        eng_.free_src_set(ctx_, im.set);
        vkDestroyImageView(dev_, im.view, nullptr);
        vkDestroyImage(dev_, im.img, nullptr);
        vkFreeMemory(dev_, im.mem, nullptr);
        AHardwareBuffer_release(im.ahb);
    }
    imports_.clear();
}

void Presenter::on_image(void* self, AImageReader*) { static_cast<Presenter*>(self)->handle_image(); }

void Presenter::handle_image() {
    AImage* image = nullptr;
    int fence = -1;
    if (AImageReader_acquireLatestImageAsync(reader_, &image, &fence) != AMEDIA_OK || !image) return;
    if (fence >= 0) {  // producer still writing: wait on its sync fd
        pollfd p{fence, POLLIN, 0};
        poll(&p, 1, 100);
        close(fence);
    }
    c_.captured++;
    const int64_t t0 = now_ns();
    AHardwareBuffer* ahb = nullptr;
    AImage_getHardwareBuffer(image, &ahb);
    int64_t ts = 0;
    AImage_getTimestamp(image, &ts);

    Imported* im = ahb ? import(ahb) : nullptr;
    if (!im) {
        AImage_delete(image);
        return;
    }
    afg::FrameStore::Ingest in;
    {
        std::lock_guard<std::mutex> lk(mu_);
        // Reserve before submitting: the render thread stops using the slot/pair
        // being overwritten; everything it already submitted runs first (same queue).
        in = store_.begin();
        VkCommandBuffer cb = ingestCb_;
        vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &bi);
        // Acquire the buffer from the producer (foreign queue), read it, hand it back.
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = hasForeign_ ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_EXTERNAL;
        b.dstQueueFamilyIndex = qfam_;
        b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.image = im->img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &b);
        eng_.cmd_ingest(cb, im->set, in.slot);
        if (in.estimate) {
            // Temporal predictors need the pair that ends at this pair's first frame.
            int prev = -1;
            if (lastPair_ >= 0 && lastPair_ != in.pair) {
                const auto& pp = store_.pair(lastPair_);
                if (pp.valid && pp.slot_b == in.prev_slot) prev = lastPair_;
            }
            eng_.cmd_estimate(cb, in.prev_slot, in.slot, in.pair, prev);
            eng_.cmd_readback_stats(cb, in.pair);
        }
        if (probePresents_ > 0 && probePresents_ < kProbePresents && !feedback_) eng_.cmd_probe(cb, in.slot, capW_ / 2, capH_ / 2);
        std::swap(b.srcQueueFamilyIndex, b.dstQueueFamilyIndex);
        b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.dstAccessMask = 0;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &b);
        vkEndCommandBuffer(cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        if (vkQueueSubmit(queue_, 1, &si, ingestFence_) != VK_SUCCESS) {
            LOGE("ingest submit failed");
            store_.discard();
            AImage_delete(image);
            return;
        }
    }
    vkWaitForFences(dev_, 1, &ingestFence_, VK_TRUE, UINT64_MAX);
    vkResetFences(dev_, 1, &ingestFence_);
    AImage_delete(image);  // buffer goes back to the VirtualDisplay
    const int64_t done = now_ns();
    c_.ingest_us = uint64_t((done - t0) / 1000);

    std::lock_guard<std::mutex> lk(mu_);
    if (probePresents_ > 0 && probePresents_ < kProbePresents && !feedback_) {
        const uint32_t px = eng_.read_probe();  // R G B A bytes, little endian
        auto near = [&](const int* code) {
            for (int c = 0; c < 3; ++c)
                if (std::abs(int((px >> (8 * c)) & 0xFF) - code[c]) > 10) return false;
            return true;
        };
        if (near(kCodeA)) probeSeenA_++;
        if (near(kCodeB)) probeSeenB_++;
        if (probeSeenA_ >= 2 && probeSeenB_ >= 2) {
            feedback_ = true;
            LOGE("capture loop: the capture contains our overlay (whole-screen capture). Generation disabled.");
        }
    }
    if (in.estimate && afg::is_duplicate(eng_.read_stats(in.pair).max_zcost)) {  // game did not render a new frame
        store_.discard();
        c_.duplicates++;
        return;
    }
    // Timebase: capture timestamps are normally CLOCK_MONOTONIC and slightly in
    // the past. If they are far off or go backwards, pace on arrival time instead.
    const bool tsUsable = ts > 0 && std::llabs(t0 - ts) < 1'000'000'000;
    const double off = tsUsable ? double(t0 - ts) : 0.0;
    tsOffsetEma_ = nextId_ == 1 ? off : tsOffsetEma_ + 0.1 * (off - tsOffsetEma_);
    if (!useArrivalTime_ && (!tsUsable || tsOffsetEma_ < -50e6 || tsOffsetEma_ > 150e6)) {
        LOGI("capture timestamps unusable (offset %.1f ms): pacing on arrival time", tsOffsetEma_ * 1e-6);
        useArrivalTime_ = true;
    }
    const int64_t pts = useArrivalTime_ ? t0 : ts;
    // Frames become usable `done - pts` after their timestamp; the render point
    // must trail the newest frame by at least that.
    const double lat = double(done - pts);
    latencyEma_ = latencyEma_ <= 0 ? lat : latencyEma_ + 0.1 * (lat - latencyEma_);
    pacer_.set_margin(std::clamp(int64_t(latencyEma_) + 2'000'000, int64_t(2'000'000), int64_t(80'000'000)));
    const uint64_t id = nextId_++;
    store_.commit(id);
    if (in.estimate) lastPair_ = in.pair;
    if (!pacer_.on_source_frame(id, pts)) {  // timestamp went backwards
        LOGI("non-monotonic capture timestamp: pacing on arrival time");
        useArrivalTime_ = true;
        pacer_.reset();
        pacer_.on_source_frame(id, t0);
    }
}

// ----------------------------------------------------------------- output ---

bool Presenter::set_output(ANativeWindow* win, std::string* err) {
    if (running_) {
        running_ = false;
        if (renderThread_.joinable()) renderThread_.join();
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        destroy_swapchain();
        if (outWin_) ANativeWindow_release(outWin_);
        outWin_ = win;  // takes ownership of the caller's reference
        if (!win) return true;
        std::string e;
        if (!create_swapchain(&e)) {
            LOGE("swapchain: %s", e.c_str());
            if (err) *err = e;
            return false;
        }
    }
    running_ = true;
    renderThread_ = std::thread(&Presenter::render_loop, this);
    return true;
}

bool Presenter::create_swapchain(std::string* err) {
    VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    sci.window = outWin_;
    if (vkCreateAndroidSurfaceKHR(inst_, &sci, nullptr, &surface_) != VK_SUCCESS) return *err = "surface", false;
    VkBool32 ok = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(phys_, qfam_, surface_, &ok);
    if (!ok) return *err = "queue cannot present", false;
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps);
    uint32_t fn = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fn, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fn);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fn, fmts.data());
    if (fmts.empty()) return *err = "no surface formats", false;
    VkSurfaceFormatKHR fmt = fmts[0];
    for (auto& f : fmts)
        if (f.format == VK_FORMAT_R8G8B8A8_UNORM) fmt = f;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return *err = "swapchain lacks TRANSFER_DST", false;

    // Window size in its current orientation. currentExtent can be the panel's
    // native (portrait) size while a landscape game is in front; with an
    // IDENTITY transform the compositor handles rotation for us.
    VkExtent2D ext = {uint32_t(ANativeWindow_getWidth(outWin_)), uint32_t(ANativeWindow_getHeight(outWin_))};
    if (ext.width == 0 || ext.height == 0) ext = caps.currentExtent;
    ext.width = std::clamp(ext.width, caps.minImageExtent.width, std::max(caps.maxImageExtent.width, ext.width));
    ext.height = std::clamp(ext.height, caps.minImageExtent.height, std::max(caps.maxImageExtent.height, ext.height));
    uint32_t count = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if (caps.supportedCompositeAlpha & a) {
            alpha = a;
            break;
        }

    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = count;
    ci.imageFormat = fmt.format;
    ci.imageColorSpace = fmt.colorSpace;
    ci.imageExtent = ext;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                                                                         : caps.currentTransform;
    ci.compositeAlpha = alpha;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    ci.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(dev_, &ci, nullptr, &swapchain_) != VK_SUCCESS) return *err = "vkCreateSwapchainKHR", false;
    uint32_t ic = 0;
    vkGetSwapchainImagesKHR(dev_, swapchain_, &ic, nullptr);
    scImages_.resize(ic);
    vkGetSwapchainImagesKHR(dev_, swapchain_, &ic, scImages_.data());
    scInitialized_.assign(ic, false);
    VkSemaphoreCreateInfo semi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    scRendered_.resize(ic);
    for (auto& s : scRendered_) vkCreateSemaphore(dev_, &semi, nullptr, &s);
    scFormat_ = fmt.format;
    scExtent_ = ext;
    // Ask the compositor for our refresh rate, and to switch even if it is not seamless.
    if (__builtin_available(android 31, *))
        ANativeWindow_setFrameRateWithChangeStrategy(outWin_, opt_.refresh_hz, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                                                     ANATIVEWINDOW_CHANGE_FRAME_RATE_ALWAYS);
    else if (__builtin_available(android 30, *))
        ANativeWindow_setFrameRate(outWin_, opt_.refresh_hz, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
    presentPeriodEma_ = 0;
    lastPresentNs_ = 0;
    probePresents_ = 0;
    probeSeenA_ = probeSeenB_ = 0;
    update_final_size();
    LOGI("swapchain %ux%u, %u images, format %d, alpha %d", ext.width, ext.height, ic, int(fmt.format), int(alpha));
    return true;
}

void Presenter::destroy_swapchain() {
    if (!dev_) return;
    vkDeviceWaitIdle(dev_);
    for (auto s : scRendered_) vkDestroySemaphore(dev_, s, nullptr);
    scRendered_.clear();
    scImages_.clear();
    if (swapchain_) vkDestroySwapchainKHR(dev_, swapchain_, nullptr);
    if (surface_) vkDestroySurfaceKHR(inst_, surface_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
    surface_ = VK_NULL_HANDLE;
}

void Presenter::record_present(VkCommandBuffer cb, uint32_t idx) {
    const VkImage dst = scImages_[idx];
    vkx::image_layout(cb, dst, 1, scInitialized_[idx] ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT);
    scInitialized_[idx] = true;

    // Lock to the refresh rate the panel actually runs at, not the one we asked for.
    const double period = presentPeriodEma_ > 0 ? presentPeriodEma_ : 1e9 / std::max(opt_.refresh_hz, 30.f);
    pacer_.set_display_period(int64_t(period));
    // Plan against "now": a constant display offset shifts every frame equally,
    // so it does not affect smoothness; only the lag behind the newest frame does.
    const afg::FramePlan plan = pacer_.plan(now_ns());
    const afg::Resolved rs = afg::resolve(plan, store_);
    // No gain when the panel is not clearly faster than the game (e.g. 60 Hz
    // panel, 60 fps game): show the game directly, without the added latency.
    const bool noHeadroom = pacer_.size() >= 2 && double(pacer_.interval_ns()) < 1.25 * period;
    // Post passes (Aero SR / look) apply to every frame we show, so with them on
    // the overlay also shows real frames when there is no headroom to generate.
    const afg::PostParams post = post_for(opt_);
    const bool usePost = !post.identity();
    bool usedPost = false;
    int newestSlot = -1;
    if (usePost && noHeadroom && store_.newest_id()) newestSlot = store_.slot_of(store_.newest_id());
    if (feedback_ || !opt_.enabled || (noHeadroom && newestSlot < 0) || rs.kind == afg::Resolved::None) {
        (!opt_.enabled ? c_.paused : noHeadroom ? c_.passthrough : c_.none)++;
        VkClearColorValue clear{};  // fully transparent: the game shows through
        VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &r);
    } else {
        VkImage src;
        uint32_t layer;
        int32_t sw = capW_, sh = capH_;
        if (noHeadroom) {  // post passes on: show the newest real frame, processed
            c_.passthrough++;
            eng_.cmd_post(cb, newestSlot, post, postHistory_);
            usedPost = true;
            src = eng_.final_image();
            layer = 0;
            sw = eng_.final_width(), sh = eng_.final_height();
        } else if (rs.kind == afg::Resolved::Generated) {
            eng_.cmd_synth(cb, rs.slot_a, rs.slot_b, rs.t, opt_.debug_tint, rs.pair);
            src = eng_.output_image();
            layer = 0;
            c_.generated++;
            if (usePost) {
                eng_.cmd_post(cb, -1, post, postHistory_);
                usedPost = true;
                src = eng_.final_image();
                sw = eng_.final_width(), sh = eng_.final_height();
            }
        } else if (usePost) {
            eng_.cmd_post(cb, rs.slot_a, post, postHistory_);
            usedPost = true;
            src = eng_.final_image();
            layer = 0;
            sw = eng_.final_width(), sh = eng_.final_height();
            c_.real++;
            if (plan.early) c_.early++;
            if (plan.starved) c_.starved++;
            if (rs.degraded) c_.degraded++;
        } else {
            src = eng_.ring_image();
            layer = uint32_t(rs.slot_a);
            c_.real++;
            if (plan.early) c_.early++;
            if (plan.starved) c_.starved++;
            if (rs.degraded) c_.degraded++;
        }
        vkx::barrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_ACCESS_TRANSFER_READ_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
        blit.srcOffsets[1] = {sw, sh, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[1] = {int32_t(scExtent_.width), int32_t(scExtent_.height), 1};
        vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    }
    postHistory_ = usedPost ? 0.8f : 0.f;  // steady look grid across refreshes
    // Capture-loop probe: a flat 160 px square at the centre, code A/B alternating
    // every 4 refreshes, for the first ~1.5 s of a swapchain.
    if (++probePresents_ < kProbePresents && !feedback_) {
        const bool useA = (probePresents_ / 4) % 2 == 0;
        const int32_t cx = int32_t(scExtent_.width / 2), cy = int32_t(scExtent_.height / 2), hs = 80;
        VkImageBlit mb{};
        mb.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        mb.srcOffsets[1] = {1, 1, 1};
        mb.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        mb.dstOffsets[0] = {std::max(cx - hs, 0), std::max(cy - hs, 0), 0};
        mb.dstOffsets[1] = {std::min(cx + hs, int32_t(scExtent_.width)), std::min(cy + hs, int32_t(scExtent_.height)), 1};
        vkCmdBlitImage(cb, useA ? markerA_.img : markerB_.img, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &mb, VK_FILTER_NEAREST);
    }
    vkx::image_layout(cb, dst, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
}

void Presenter::render_loop() {
    uint32_t fi = 0;
    while (running_) {
        Frame& f = frames_[fi];
        vkWaitForFences(dev_, 1, &f.fence, VK_TRUE, UINT64_MAX);
        uint32_t idx = 0;
        // Acquire with a fence and wait for it here on the CPU. Waiting on a
        // semaphore inside the queue instead would stall every later submission
        // on it, including capture ingest, until the compositor frees the buffer.
        VkResult r = vkAcquireNextImageKHR(dev_, swapchain_, 500'000'000, VK_NULL_HANDLE, f.acquired, &idx);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            std::lock_guard<std::mutex> lk(mu_);
            destroy_swapchain();
            std::string e;
            if (!create_swapchain(&e)) {
                LOGE("swapchain recreate failed: %s", e.c_str());
                running_ = false;
            }
            continue;
        }
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        vkWaitForFences(dev_, 1, &f.acquired, VK_TRUE, 1'000'000'000);
        vkResetFences(dev_, 1, &f.acquired);
        // FIFO: image availability follows the panel's refresh, so this measures it.
        const int64_t t = now_ns();
        if (lastPresentNs_) {
            const double d = double(t - lastPresentNs_);
            if (d > 2e6 && d < 50e6) presentPeriodEma_ = presentPeriodEma_ <= 0 ? d : presentPeriodEma_ + 0.05 * (d - presentPeriodEma_);
        }
        lastPresentNs_ = t;
        vkResetFences(dev_, 1, &f.fence);
        std::lock_guard<std::mutex> lk(mu_);
        vkResetCommandBuffer(f.cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(f.cb, &bi);
        record_present(f.cb, idx);
        vkEndCommandBuffer(f.cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &f.cb;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &scRendered_[idx];
        vkQueueSubmit(queue_, 1, &si, f.fence);
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &scRendered_[idx];
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain_;
        pi.pImageIndices = &idx;
        vkQueuePresentKHR(queue_, &pi);
        c_.presented++;
        fi ^= 1;
    }
    vkDeviceWaitIdle(dev_);
}

Metrics Presenter::metrics(MetricsState& st) const {
    enum { Cap, Dup, Pres, Gen, Real, Pass, Paused, None, Early, Late, Miss, N };
    Metrics m;
    const int64_t t = now_ns();
    const double dt = st.t ? double(t - st.t) * 1e-9 : 0;
    const uint64_t cur[N] = {c_.captured, c_.duplicates, c_.presented, c_.generated, c_.real, c_.passthrough,
                             c_.paused,   c_.none,       c_.early,     c_.starved,   c_.degraded};
    uint64_t d[N];
    for (int i = 0; i < N; ++i) d[i] = cur[i] - st.last[i];
    std::copy(cur, cur + N, st.last);
    st.t = t;
    {
        std::lock_guard<std::mutex> lk(mu_);
        m.lag_ms = float((latencyEma_ + double(pacer_.interval_ns())) * 1e-6);
        m.panel_hz = presentPeriodEma_ > 0 ? float(1e9 / presentPeriodEma_) : 0.f;
        m.lock = pacer_.lock_factor();
        m.arrival = useArrivalTime_;
        m.enabled = opt_.enabled;
    }
    m.feedback = feedback_;
    m.ingest_ms = float(double(c_.ingest_us.load()) / 1000.0);
    if (dt <= 0.05) return m;
    const double pres = double(std::max<uint64_t>(d[Pres], 1));
    auto pct = [&](uint64_t v) { return float(100.0 * double(v) / pres); };
    m.game_fps = float(double(d[Cap] - d[Dup]) / dt);
    m.out_fps = float(double(d[Pres]) / dt);
    m.dup_per_s = float(double(d[Dup]) / dt);
    m.gen_pct = pct(d[Gen]), m.real_pct = pct(d[Real]), m.pass_pct = pct(d[Pass]), m.paused_pct = pct(d[Paused]);
    m.early_pct = pct(d[Early]), m.late_pct = pct(d[Late]), m.miss_pct = pct(d[Miss]);
    m.valid = true;
    return m;
}

std::string Presenter::stats() const {
    static MetricsState st;  // the overlay's own interval state
    const Metrics m = metrics(st);
    if (m.feedback)
        return "CAPTURE LOOP: Aero is recording its own overlay (whole-screen capture).\n"
               "Generation is off. Stop, Start again and choose \"A single app\" -> your game.";
    if (!m.valid) return "starting...";
    char buf[448];
    std::snprintf(buf, sizeof buf,
                  "%sgame %.0f fps | out %.0f fps (panel %.0f Hz) | x%d\n"
                  "shown: gen %.0f%% real %.0f%% pass %.0f%% paused %.0f%%\n"
                  "real because: early %.0f%% late %.0f%% miss %.0f%% | ingest %.1f ms | lag %.0f ms%s | dup %.0f/s",
                  m.enabled ? "" : "PAUSED - tap Resume in the notification\n", m.game_fps, m.out_fps, m.panel_hz, m.lock,
                  m.gen_pct, m.real_pct, m.pass_pct, m.paused_pct, m.early_pct, m.late_pct, m.miss_pct, m.ingest_ms,
                  m.lag_ms, m.arrival ? " (arrival)" : "", m.dup_per_s);
    static const char* kPasses[5] = {"Fast", "Balanced", "Quality", "Hyper", "AI"};
    static const char* kLooks[5] = {"", " | look Natural", " | look Vivid", " | look Cinematic", " | look Photoreal"};
    Options o;
    {
        std::lock_guard<std::mutex> lk(mu_);
        o = opt_;
    }
    char mode[96];
    std::snprintf(mode, sizeof mode, "\npasses %s%s%s%s", kPasses[std::clamp(o.quality, 0, 4)], o.upscaler ? " | Aero SR" : "",
                  kLooks[std::clamp(o.look, 0, 4)], o.neural > 0.f ? " | AI realism" : "");
    return std::string(buf) + mode;
}

}  // namespace aero
