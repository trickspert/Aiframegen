#include "presenter.hpp"

#include <android/log.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <ctime>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "AeroFG", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "AeroFG", __VA_ARGS__)

namespace aero {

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

    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = ctx_.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    vkAllocateCommandBuffers(dev_, &ai, &ingestCb_);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(dev_, &fci, nullptr, &ingestFence_);
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (Frame& f : frames_) {
        vkAllocateCommandBuffers(dev_, &ai, &f.cb);
        vkCreateFence(dev_, &fci, nullptr, &f.fence);
        vkCreateSemaphore(dev_, &sci, nullptr, &f.acquired);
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
            if (f.acquired) vkDestroySemaphore(dev_, f.acquired, nullptr);
            f = Frame{};
        }
        if (ingestFence_) vkDestroyFence(dev_, ingestFence_, nullptr);
        ingestFence_ = VK_NULL_HANDLE;
        eng_.destroy(ctx_);
        ctx_.destroy();  // adopted: frees only the command pool
        vkDestroyDevice(dev_, nullptr);
        dev_ = VK_NULL_HANDLE;
    }
    if (inst_) vkDestroyInstance(inst_, nullptr);
    inst_ = VK_NULL_HANDLE;
}

void Presenter::set_options(const Options& o) {
    std::lock_guard<std::mutex> lk(mu_);
    opt_ = o;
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
    if (ts <= 0 || ts > t0 + 1'000'000'000 || ts < t0 - 1'000'000'000) ts = t0;  // unknown timebase: use arrival

    Imported* im = ahb ? import(ahb) : nullptr;
    if (!im) {
        AImage_delete(image);
        return;
    }
    int slot = 0, pair = 0;
    bool havePrev = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        while (slot == slotA_ || slot == slotB_) ++slot;
        pair = 1 - pairCur_;
        havePrev = slotB_ >= 0;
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
        eng_.cmd_ingest(cb, im->set, slot);
        if (havePrev) {
            eng_.cmd_estimate(cb, slotB_, slot, pair);
            eng_.cmd_readback_stats(cb, pair);
        }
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
    // Frames become usable `done - ts` after their capture timestamp; the render
    // point must trail the newest frame by at least that, or we would always be
    // "starved" and only ever show the newest real frame.
    const double lat = double(done - ts);
    latencyEma_ = latencyEma_ <= 0 ? lat : latencyEma_ + 0.1 * (lat - latencyEma_);
    pacer_.set_margin(int64_t(latencyEma_) + 2'000'000);
    if (!havePrev) {
        slotB_ = slot;
        idB_ = nextId_++;
        pacer_.on_source_frame(idB_, ts);
        return;
    }
    const auto st = eng_.read_stats(pair);
    if (afg::is_duplicate(st.max_zcost)) {  // game did not render a new frame
        c_.duplicates++;
        return;
    }
    slotA_ = slotB_;
    idA_ = idB_;
    slotB_ = slot;
    idB_ = nextId_++;
    pairCur_ = pair;
    if (!pacer_.on_source_frame(idB_, ts)) {
        pacer_.reset();
        pacer_.on_source_frame(idB_, ts);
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
    if (__builtin_available(android 30, *))
        ANativeWindow_setFrameRate(outWin_, opt_.refresh_hz, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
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

    // Plan against "now": a constant display offset shifts every frame equally,
    // so it does not affect smoothness; only the lag behind the newest frame does.
    pacer_.set_display_period(int64_t(1e9 / std::max(opt_.refresh_hz, 30.f)));
    const afg::FramePlan plan = pacer_.plan(now_ns());
    if (!opt_.enabled || plan.kind == afg::FramePlan::None || slotB_ < 0) {
        VkClearColorValue clear{};  // fully transparent: the game shows through
        VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &r);
    } else {
        VkImage src;
        uint32_t layer;
        const bool gen = plan.kind == afg::FramePlan::Generated && slotA_ >= 0 && plan.a_id == idA_ && plan.b_id == idB_;
        if (gen) {
            eng_.cmd_synth(cb, slotA_, slotB_, plan.t, opt_.debug_tint, pairCur_);
            src = eng_.output_image();
            layer = 0;
            c_.generated++;
        } else {
            src = eng_.ring_image();
            layer = uint32_t((plan.a_id == idA_ && slotA_ >= 0) ? slotA_ : slotB_);
            c_.real++;
        }
        vkx::barrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_ACCESS_TRANSFER_READ_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
        blit.srcOffsets[1] = {capW_, capH_, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[1] = {int32_t(scExtent_.width), int32_t(scExtent_.height), 1};
        vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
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
        VkResult r = vkAcquireNextImageKHR(dev_, swapchain_, 500'000'000, f.acquired, VK_NULL_HANDLE, &idx);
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
        vkResetFences(dev_, 1, &f.fence);
        std::lock_guard<std::mutex> lk(mu_);
        vkResetCommandBuffer(f.cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(f.cb, &bi);
        record_present(f.cb, idx);
        vkEndCommandBuffer(f.cb);
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &f.acquired;
        si.pWaitDstStageMask = &waitStage;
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

std::string Presenter::stats() const {
    static int64_t lastT = 0;
    static uint64_t lastCap = 0, lastDup = 0, lastPres = 0, lastGen = 0;
    const int64_t t = now_ns();
    const double dt = lastT ? double(t - lastT) * 1e-9 : 0;
    const uint64_t cap = c_.captured, dup = c_.duplicates, pres = c_.presented, gen = c_.generated;
    char buf[256];
    if (dt > 0.05) {
        const double src = double((cap - lastCap) - (dup - lastDup)) / dt;
        std::snprintf(buf, sizeof buf, "src %.0f fps | out %.0f fps | gen %.0f%% | ingest %.1f ms",
                      src, double(pres - lastPres) / dt, pres > lastPres ? 100.0 * double(gen - lastGen) / double(pres - lastPres) : 0.0,
                      double(c_.ingest_us.load()) / 1000.0);
    } else {
        std::snprintf(buf, sizeof buf, "starting...");
    }
    lastT = t;
    lastCap = cap;
    lastDup = dup;
    lastPres = pres;
    lastGen = gen;
    return buf;
}

}  // namespace aero
