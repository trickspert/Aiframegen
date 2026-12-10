// Minimal Vulkan context + resource helpers. Either creates its own headless
// instance/device (desktop tests, CLI) or adopts handles created elsewhere
// (Android presenter, which needs AHardwareBuffer + swapchain extensions).
#pragma once
#include <vulkan/vulkan.h>

#include <string>

namespace vkx {

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
};

struct Image {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    int w = 0, h = 0, layers = 1;
};

class Context {
public:
    Context() = default;
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
    ~Context() { destroy(); }

    bool init_headless(std::string* err);
    bool adopt(VkInstance inst, VkPhysicalDevice phys, VkDevice dev, uint32_t qfam, VkQueue q, std::string* err);
    void destroy();

    std::string device_name() const;
    uint32_t find_memory(uint32_t type_bits, VkMemoryPropertyFlags props) const;

    bool create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props, Buffer& out);
    void destroy_buffer(Buffer& b);
    bool create_image(int w, int h, int layers, VkFormat fmt, VkImageUsageFlags usage, Image& out);
    void destroy_image(Image& i);

    VkCommandBuffer begin_once();
    bool submit_once(VkCommandBuffer cb);  // submits, waits idle, frees

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t qfam = 0;
    VkCommandPool pool = VK_NULL_HANDLE;

private:
    bool owns_ = false;
    bool create_pool(std::string* err);
};

// Single-call barrier between compute passes (and transfers). All images live
// in VK_IMAGE_LAYOUT_GENERAL, so a global memory barrier is sufficient.
void barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst,
             VkAccessFlags dstAccess);
void image_layout(VkCommandBuffer cb, VkImage img, int layers, VkImageLayout from, VkImageLayout to,
                  VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess);

}  // namespace vkx
