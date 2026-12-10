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

#include "afg/pacer.hpp"
#include "afg_vk/context.hpp"
#include "afg_vk/engine.hpp"

namespace aero {

struct Options {
    bool enabled = true;     // false: overlay is transparent, game shows through untouched
    bool debug_tint = false; // magenta tint on generated pixels
    float refresh_hz = 120.f;
};

struct Counters {
    std::atomic<uint64_t> captured{0}, duplicates{0}, presented{0}, generated{0}, real{0}, ingest_us{0};
};

class Presenter {
public:
    ~Presenter() { shutdown(); }
    bool init(int capW, int capH, std::string* err);
    ANativeWindow* input_window() const { return inputWindow_; }
    bool set_output(ANativeWindow* win, std::string* err);  // nullptr detaches
    void set_options(const Options& o);
    std::string stats() const;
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
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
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
    int slotA_ = -1, slotB_ = -1, pairCur_ = 0;
    uint64_t idA_ = 0, idB_ = 0, nextId_ = 1;
    afg::Pacer pacer_;
    double latencyEma_ = 0;  // capture timestamp -> frame usable, ns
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
