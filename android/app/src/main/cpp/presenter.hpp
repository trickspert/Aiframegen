// Android capture -> frame generation -> overlay presentation.
//
//   AImageReader (fed by a MediaProjection VirtualDisplay)
//      -> AHardwareBuffer imported into Vulkan (cached per buffer)
//      -> engine.cmd_ingest + cmd_estimate (worker thread, double-buffered pairs)
//   render thread, paced by a FIFO swapchain on the overlay Surface:
//      -> pacer.plan(display time) -> cmd_synth or real frame -> blit -> present
#pragma once
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <media/NdkImageReader.h>
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <vulkan/vulkan.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "afg/frame_store.hpp"
#include "afg/pacer.hpp"
#include "afg/post.hpp"
#include "afg_vk/context.hpp"
#include "afg_vk/engine.hpp"

namespace aero {

struct Options {
    bool enabled = true;     // false: overlay is transparent, game shows through untouched
    bool debug_tint = false; // magenta tint on generated pixels
    float refresh_hz = 120.f;
    int anti_ghost = 0;      // 0 normal, 1 strong (show one frame instead of blending earlier)
    int quality = 1;         // frame generation passes: 0 fast, 1 balanced, 2 quality, 3 hyper, 4 ai
    int upscaler = 0;        // 0 bilinear stretch, 1 Aero SR (to the screen's resolution)
    int look = 0;            // 0 off, 1 natural, 2 vivid, 3 cinematic, 4 photoreal
    float look_strength = 1.f;  // scales every look effect (0..1.5)
    float sharpen = -1.f;       // <0: preset value, else 0..1
    float neural = 0.f;         // Aero Neural Look (learned photoreal) strength 0..1
};

// Engine parameters and post-pass settings for a set of options.
afg::Params params_for(const Options& o);
afg::PostParams post_for(const Options& o);

// Rates over the interval since the caller's previous call (each caller keeps its own state).
struct Metrics {
    float game_fps = 0, out_fps = 0, panel_hz = 0, gen_pct = 0, real_pct = 0, pass_pct = 0, paused_pct = 0;
    float ingest_ms = 0, lag_ms = 0, dup_per_s = 0, early_pct = 0, late_pct = 0, miss_pct = 0;
    int lock = 0;
    bool enabled = true, arrival = false, valid = false;
    bool feedback = false;  // capture sees our own overlay (whole-screen capture): generation disabled
};
struct MetricsState {
    int64_t t = 0;
    uint64_t last[11] = {};
};

struct Counters {
    std::atomic<uint64_t> captured{0}, duplicates{0}, presented{0}, generated{0}, real{0}, ingest_us{0};
    // Why a refresh did not show a generated frame (diagnostics for the stats line).
    std::atomic<uint64_t> passthrough{0}, early{0}, starved{0}, degraded{0}, paused{0}, none{0};
};

class Presenter {
public:
    ~Presenter() { shutdown(); }
    bool init(int capW, int capH, std::string* err);
    ANativeWindow* input_window() const { return inputWindow_; }
    bool set_output(ANativeWindow* win, std::string* err);  // nullptr detaches
    void set_options(const Options& o);
    std::string stats() const;
    Metrics metrics(MetricsState& st) const;
    void shutdown();

private:
    struct Imported {
        AHardwareBuffer* ahb = nullptr;
        VkImage img = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    struct Frame {
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;    // GPU work of this frame finished
        VkFence acquired = VK_NULL_HANDLE; // swapchain image free (waited on the CPU, see render_loop)
    };

    bool create_device(std::string* err);
    Imported* import(AHardwareBuffer* ahb);
    void release_imports();
    static void on_image(void* ctx, AImageReader* reader);
    void handle_image();
    bool create_swapchain(std::string* err);
    void destroy_swapchain();
    void render_loop();
    void record_present(VkCommandBuffer cb, uint32_t imageIndex);
    void update_final_size();  // post output: screen size with Aero SR, capture size otherwise

    // Vulkan
    VkInstance inst_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkDevice dev_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t qfam_ = 0;
    vkx::Context ctx_;
    vkx::FrameGenEngine eng_;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID getAhbProps_ = nullptr;
    bool hasForeign_ = false;
    int capW_ = 0, capH_ = 0;

    // Input
    AImageReader* reader_ = nullptr;
    ANativeWindow* inputWindow_ = nullptr;
    std::unordered_map<AHardwareBuffer*, Imported> imports_;
    VkCommandBuffer ingestCb_ = VK_NULL_HANDLE;
    VkFence ingestFence_ = VK_NULL_HANDLE;

    // Shared state, guarded by mu_ (also serialises all queue access).
    mutable std::mutex mu_;
    afg::FrameStore store_;
    uint64_t nextId_ = 1;
    afg::Pacer pacer_;
    double latencyEma_ = 0;   // capture timestamp -> frame usable, ns
    double tsOffsetEma_ = 0;  // arrival - capture timestamp, ns (diagnostics + timebase check)
    bool useArrivalTime_ = false;
    int lastPair_ = -1;            // pair of the newest committed estimate (temporal predictors)
    // Capture-loop guard. With whole-screen capture the overlay is captured too and
    // every frame would be built from our own previous output (it degenerates into
    // noise). For the first second we draw two alternating codes at the centre and
    // look for them in the captured frames.
    vkx::Image markerA_, markerB_;
    uint64_t probePresents_ = 0;  // presents since the swapchain was created
    int probeSeenA_ = 0, probeSeenB_ = 0;
    std::atomic<bool> feedback_{false};
    float postHistory_ = 0.f;  // 0 until the post grid holds a previous frame
    double presentPeriodEma_ = 0;  // measured refresh period of the output, ns
    int64_t lastPresentNs_ = 0;
    Options opt_;

    // Output
    ANativeWindow* outWin_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> scImages_;
    std::vector<bool> scInitialized_;
    VkFormat scFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D scExtent_{};
    std::vector<VkSemaphore> scRendered_;  // one per swapchain image
    Frame frames_[2];
    std::thread renderThread_;
    std::atomic<bool> running_{false};

    Counters c_;
};

}  // namespace aero
