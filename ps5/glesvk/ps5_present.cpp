// PS5 presenter for glesvk. The first frame goes out from pixels in memory (staging buffer -> image -> blit), which
// also brings the display up; later frames are blitted on the GPU straight from the default framebuffer's image.
//
// The driver is RADV, linked into the title (no loader): every function is taken from vk_icdGetInstanceProcAddr.
// The swapchain is VK_KHR_display on the console's one display, in FIFO mode. Aspect is kept (black bars).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "glesvk.h"
#include "glesvk_ps5.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" int sceSystemServiceHideSplashScreen(void);
extern "C" double glesvk_WaitMs[3];
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);

extern "C" int g_ut3_dxvk;
extern "C" PFN_vkVoidFunction ut3_panel_lookup(VkInstance instance, const char *name);
// What a loader-less Vulkan consumer calls (forwarded to RADV's entry point).
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    if (g_ut3_dxvk) return ut3_panel_lookup(instance, name);   // DXVK: with the L3+R3 panel's hook (ps5_dxvk_glue.cpp)
    return vk_icdGetInstanceProcAddr(instance, name);
}

namespace {


int g_mode_height = 0;
glesvk_ps5_OverlayFn g_overlay = nullptr;

void say(const char *format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    std::fprintf(stderr, "[glesvk present] %s\n", text);
}

#define FUNCTIONS_INSTANCE(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceDisplayPropertiesKHR) X(vkGetDisplayModePropertiesKHR) \
    X(vkCreateDisplayPlaneSurfaceKHR) X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR) X(vkCreateDevice) \
    X(vkGetDeviceProcAddr) X(vkGetPhysicalDeviceFeatures)
#define FUNCTIONS_DEVICE(X) \
    X(vkGetDeviceQueue) X(vkCreateSwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) \
    X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkResetCommandBuffer) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) \
    X(vkQueueSubmit) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkBindBufferMemory) \
    X(vkMapMemory) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkDestroyImage) \
    X(vkDestroyBuffer) X(vkFreeMemory) X(vkUnmapMemory) X(vkDeviceWaitIdle) X(vkCmdPipelineBarrier) \
    X(vkCmdCopyBufferToImage) X(vkCmdBlitImage) X(vkCmdClearColorImage)

#define DECLARE(name) PFN_##name name = nullptr;
FUNCTIONS_INSTANCE(DECLARE)
FUNCTIONS_DEVICE(DECLARE)
#undef DECLARE

struct State {
    bool tried = false, ready = false;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory{};
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE, done = VK_NULL_HANDLE;
    // The frame's own image and the staging buffer it is filled from (re-made when the size changes).
    int width = 0, height = 0;
    VkImage source = VK_NULL_HANDLE;
    VkDeviceMemory source_memory = VK_NULL_HANDLE;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *mapped = nullptr;
    VkBuffer overlay = VK_NULL_HANDLE;
    VkDeviceMemory overlay_memory = VK_NULL_HANDLE;
    void *overlay_mapped = nullptr;
    unsigned long frames = 0;
    } g;

bool load_instance() {
    auto get = vk_icdGetInstanceProcAddr;
#define LOAD(name) name = reinterpret_cast<PFN_##name>(get(g.instance, #name));
    FUNCTIONS_INSTANCE(LOAD)
#undef LOAD
    return vkEnumeratePhysicalDevices && vkCreateDevice && vkGetDeviceProcAddr;
}

bool load_device() {
#define LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(g.device, #name));
    FUNCTIONS_DEVICE(LOAD)
#undef LOAD
    return vkQueueSubmit && vkCreateSwapchainKHR && vkCmdBlitImage;
}

bool memory_type(uint32_t bits, VkMemoryPropertyFlags want, uint32_t &index) {
    for (uint32_t i = 0; i < g.memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (g.memory.memoryTypes[i].propertyFlags & want) == want) {
            index = i;
            return true;
        }
    return false;
}

#define CHECK(call) \
    do { \
        const VkResult r_ = (call); \
        if (r_ != VK_SUCCESS) { \
            say("%s failed: %d", #call, int(r_)); \
            return false; \
        } \
    } while (0)

// The display mode: the asked height if there is one, else the smallest mode that holds the frame, else the largest.
uint32_t pick_mode(const VkDisplayModePropertiesKHR *modes, uint32_t count, int want_w, int want_h) {
    const uint32_t forced = uint32_t(g_mode_height);
    uint32_t best = 0, best_area = 0;
    bool have = false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto &r = modes[i].parameters.visibleRegion;
        const uint32_t area = r.width * r.height;
        if (forced) {
            if (r.height == forced && (!have || modes[i].parameters.refreshRate > modes[best].parameters.refreshRate)) {
                best = i;
                have = true;
            }
        } else if (int(r.width) >= want_w && int(r.height) >= want_h && (!have || area < best_area)) {
            best = i;
            best_area = area;
            have = true;
        }
    }
    if (!have)
        for (uint32_t i = 0; i < count; ++i) {
            const auto &r = modes[i].parameters.visibleRegion;
            if (r.width * r.height > best_area) {
                best = i;
                best_area = r.width * r.height;
            }
        }
    return best;
}

bool init_display(int want_w, int want_h) {
    // glesvk owns the Vulkan instance and device (one instance with display access per process); share them.
    void *vi = nullptr, *vp = nullptr, *vd = nullptr, *vq = nullptr;
    unsigned fam = 0;
    if (!glesvk_GetVulkan(&vi, &vp, &vd, &vq, &fam)) {
        say("glesvk has no Vulkan device");
        return false;
    }
    g.instance = reinterpret_cast<VkInstance>(vi);
    g.physical = reinterpret_cast<VkPhysicalDevice>(vp);
    g.device = reinterpret_cast<VkDevice>(vd);
    g.queue = reinterpret_cast<VkQueue>(vq);
    g.family = fam;
    if (!load_instance() || !load_device()) {
        say("Vulkan functions missing");
        return false;
    }
    uint32_t count = 1;
    VkResult r;
    vkGetPhysicalDeviceMemoryProperties(g.physical, &g.memory);

    VkDisplayPropertiesKHR display{};
    count = 1;
    r = vkGetPhysicalDeviceDisplayPropertiesKHR(g.physical, &count, &display);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count < 1) {
        say("no display (%d)", int(r));
        return false;
    }
    VkDisplayModePropertiesKHR modes[16];
    count = 16;
    r = vkGetDisplayModePropertiesKHR(g.physical, display.display, &count, modes);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count < 1) {
        say("no display modes (%d)", int(r));
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
        say("display mode %u: %ux%u at %.3f Hz", i, modes[i].parameters.visibleRegion.width,
            modes[i].parameters.visibleRegion.height, modes[i].parameters.refreshRate / 1000.0);
    const uint32_t mode = pick_mode(modes, count, want_w, want_h);
    VkDisplaySurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR};
    sci.displayMode = modes[mode].displayMode;
    sci.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    sci.globalAlpha = 1.0f;
    sci.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
    sci.imageExtent = modes[mode].parameters.visibleRegion;
    CHECK(vkCreateDisplayPlaneSurfaceKHR(g.instance, &sci, nullptr, &g.surface));
    say("display %ux%u (mode %u) for a %dx%d frame", sci.imageExtent.width, sci.imageExtent.height, mode, want_w, want_h);

    {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(g.physical, g.family, g.surface, &present);
        say("queue family %u can present: %d", g.family, int(present));
    }
    VkSurfaceCapabilitiesKHR caps{};
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.physical, g.surface, &caps));
    uint32_t format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.physical, g.surface, &format_count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.physical, g.surface, &format_count, formats.data());
    VkSurfaceFormatKHR format = formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : formats[0];
    for (const auto &f : formats)
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM) format = f;
    say("swapchain format %d (of %u)", int(format.format), format_count);
    g.extent = caps.currentExtent.width != 0xFFFFFFFFu ? caps.currentExtent : sci.imageExtent;
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface = g.surface;
    sc.minImageCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount && sc.minImageCount > caps.maxImageCount) sc.minImageCount = caps.maxImageCount;
    sc.imageFormat = format.format;
    sc.imageColorSpace = format.colorSpace;
    sc.imageExtent = g.extent;
    sc.imageArrayLayers = 1;
    sc.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc.preTransform = caps.currentTransform;
    sc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sc.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sc.clipped = VK_TRUE;
    CHECK(vkCreateSwapchainKHR(g.device, &sc, nullptr, &g.swapchain));
    uint32_t image_count = 0;
    vkGetSwapchainImagesKHR(g.device, g.swapchain, &image_count, nullptr);
    g.images.resize(image_count);
    vkGetSwapchainImagesKHR(g.device, g.swapchain, &image_count, g.images.data());

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = g.family;
    CHECK(vkCreateCommandPool(g.device, &pci, nullptr, &g.pool));
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = g.pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    CHECK(vkAllocateCommandBuffers(g.device, &cai, &g.cmd));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    CHECK(vkCreateFence(g.device, &fci, nullptr, &g.fence));
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    CHECK(vkCreateSemaphore(g.device, &sem, nullptr, &g.acquired));
    CHECK(vkCreateSemaphore(g.device, &sem, nullptr, &g.done));
    return true;
}

bool make_frame_resources(int w, int h) {
    if (g.source) {
        vkDeviceWaitIdle(g.device);
        vkUnmapMemory(g.device, g.staging_memory);
        vkDestroyBuffer(g.device, g.staging, nullptr);
        vkFreeMemory(g.device, g.staging_memory, nullptr);
        vkDestroyImage(g.device, g.source, nullptr);
        vkFreeMemory(g.device, g.source_memory, nullptr);
        g.source = VK_NULL_HANDLE;
    }
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;  // what glesvk hands over; the blit converts
    ii.extent = {uint32_t(w), uint32_t(h), 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    CHECK(vkCreateImage(g.device, &ii, nullptr, &g.source));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(g.device, g.source, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    if (!memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mai.memoryTypeIndex)) {
        say("no device-local memory for the frame image");
        return false;
    }
    CHECK(vkAllocateMemory(g.device, &mai, nullptr, &g.source_memory));
    CHECK(vkBindImageMemory(g.device, g.source, g.source_memory, 0));

    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = VkDeviceSize(w) * h * 4;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    CHECK(vkCreateBuffer(g.device, &bi, nullptr, &g.staging));
    vkGetBufferMemoryRequirements(g.device, g.staging, &req);
    mai.allocationSize = req.size;
    if (!memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     mai.memoryTypeIndex)) {
        say("no host-visible memory for the staging buffer");
        return false;
    }
    CHECK(vkAllocateMemory(g.device, &mai, nullptr, &g.staging_memory));
    CHECK(vkBindBufferMemory(g.device, g.staging, g.staging_memory, 0));
    CHECK(vkMapMemory(g.device, g.staging_memory, 0, VK_WHOLE_SIZE, 0, &g.mapped));
    g.width = w;
    g.height = h;
    return true;
}

void barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
             VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(g.cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool present(const void *pixels, int w, int h, int pitch) {
    if (!g.device && !init_display(w, h)) return false;
    if ((w != g.width || h != g.height) && !make_frame_resources(w, h)) return false;

    // The previous frame's command buffer must be finished before the staging buffer is rewritten.
    CHECK(vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, UINT64_MAX));
    const auto *src = static_cast<const uint8_t *>(pixels);
    auto *dst = static_cast<uint8_t *>(g.mapped);
    if (pitch == w * 4)
        std::memcpy(dst, src, size_t(w) * h * 4);
    else
        for (int y = 0; y < h; ++y) std::memcpy(dst + size_t(y) * w * 4, src + size_t(y) * pitch, size_t(w) * 4);

    uint32_t index = 0;
    CHECK(vkAcquireNextImageKHR(g.device, g.swapchain, UINT64_MAX, g.acquired, VK_NULL_HANDLE, &index));
    CHECK(vkResetFences(g.device, 1, &g.fence));
    CHECK(vkResetCommandBuffer(g.cmd, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    CHECK(vkBeginCommandBuffer(g.cmd, &begin));

    barrier(g.source, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {uint32_t(w), uint32_t(h), 1};
    vkCmdCopyBufferToImage(g.cmd, g.staging, g.source, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier(g.source, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImage target = g.images[index];
    barrier(target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkClearColorValue black{};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(g.cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    // Aspect kept: the largest rectangle of the frame's shape that fits, centred.
    int64_t dw = g.extent.width, dh = int64_t(g.extent.width) * h / w;
    if (dh > int64_t(g.extent.height)) {
        dh = g.extent.height;
        dw = int64_t(g.extent.height) * w / h;
    }
    const int32_t x0 = int32_t((int64_t(g.extent.width) - dw) / 2), y0 = int32_t((int64_t(g.extent.height) - dh) / 2);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {w, h, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {x0, y0, 0};
    blit.dstOffsets[1] = {x0 + int32_t(dw), y0 + int32_t(dh), 1};
    vkCmdBlitImage(g.cmd, g.source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   (dw == w && dh == h) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    barrier(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CHECK(vkEndCommandBuffer(g.cmd));

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &g.acquired;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &g.done;
    CHECK(vkQueueSubmit(g.queue, 1, &submit, g.fence));
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &g.done;
    pi.swapchainCount = 1;
    pi.pSwapchains = &g.swapchain;
    pi.pImageIndices = &index;
    CHECK(vkQueuePresentKHR(g.queue, &pi));
    if (++g.frames == 1) {
        say("first frame presented (%dx%d)", w, h);
        sceSystemServiceHideSplashScreen();
    }
    return true;
}

bool make_overlay_buffer() {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = GLESVK_PS5_OVERLAY_BYTES;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    CHECK(vkCreateBuffer(g.device, &bi, nullptr, &g.overlay));
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(g.device, g.overlay, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    if (!memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     mai.memoryTypeIndex))
        return false;
    CHECK(vkAllocateMemory(g.device, &mai, nullptr, &g.overlay_memory));
    CHECK(vkBindBufferMemory(g.device, g.overlay, g.overlay_memory, 0));
    CHECK(vkMapMemory(g.device, g.overlay_memory, 0, VK_WHOLE_SIZE, 0, &g.overlay_mapped));
    return true;
}

// Copies the overlay onto the swapchain image (still a transfer destination). The last frame's fence has been waited
// for, so the buffer is free to rewrite.
void draw_overlay(VkImage target) {
    if (!g_overlay) return;
    int x = 0, y = 0, w = 0, h = 0;
    const unsigned *pixels = g_overlay(int(g.extent.width), int(g.extent.height), &x, &y, &w, &h);
    if (!pixels || size_t(w) * h * 4 > GLESVK_PS5_OVERLAY_BYTES) return;
    if (!g.overlay_mapped && !make_overlay_buffer()) {
        g_overlay = nullptr;
        return;
    }
    std::memcpy(g.overlay_mapped, pixels, size_t(w) * h * 4);
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {x, y, 0};
    copy.imageExtent = {uint32_t(w), uint32_t(h), 1};
    vkCmdCopyBufferToImage(g.cmd, g.overlay, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

// The frame as glesvk's image: no readback, the GPU blits it (flipped, GL rows run bottom up) into the swapchain image.
static double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool present_image(VkImage image, int w, int h) {
    if (!g.device && !init_display(w, h)) return false;
    // The previous blit must be done before its command buffer is reused.
    double t0 = now_ms();
    CHECK(vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, UINT64_MAX));
    double t1 = now_ms();
    uint32_t index = 0;
    CHECK(vkAcquireNextImageKHR(g.device, g.swapchain, UINT64_MAX, g.acquired, VK_NULL_HANDLE, &index));
    glesvk_WaitMs[1] += t1 - t0;
    glesvk_WaitMs[2] += now_ms() - t1;
    CHECK(vkResetFences(g.device, 1, &g.fence));
    CHECK(vkResetCommandBuffer(g.cmd, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    CHECK(vkBeginCommandBuffer(g.cmd, &begin));

    // glesvk's rendering of this frame, queued just before, has to be visible to the blit.
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);

    VkImage target = g.images[index];
    barrier(target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkClearColorValue black{};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(g.cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    int64_t dw = g.extent.width, dh = int64_t(g.extent.width) * h / w;
    if (dh > int64_t(g.extent.height)) {
        dh = g.extent.height;
        dw = int64_t(g.extent.height) * w / h;
    }
    const int32_t x0 = int32_t((int64_t(g.extent.width) - dw) / 2), y0 = int32_t((int64_t(g.extent.height) - dh) / 2);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, h, 0};  // flipped: the bottom row of the image is the top of the picture
    blit.srcOffsets[1] = {w, 0, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {x0, y0, 0};
    blit.dstOffsets[1] = {x0 + int32_t(dw), y0 + int32_t(dh), 1};
    vkCmdBlitImage(g.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   (dw == w && dh == h) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    draw_overlay(target);
    barrier(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CHECK(vkEndCommandBuffer(g.cmd));

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &g.acquired;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &g.done;
    CHECK(vkQueueSubmit(g.queue, 1, &submit, g.fence));
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &g.done;
    pi.swapchainCount = 1;
    pi.pSwapchains = &g.swapchain;
    pi.pImageIndices = &index;
    CHECK(vkQueuePresentKHR(g.queue, &pi));
    if (++g.frames == 1) {
        say("first frame presented on the GPU (%dx%d)", w, h);
        sceSystemServiceHideSplashScreen();
    }
    return true;
}

void present_pixels(const void *rgba, int width, int height, int stride, void *) {
    if (g.tried && !g.device) return;  // initialisation failed once: do not retry every frame
    g.tried = true;
    if (!present(rgba, width, height, stride) && !g.device) say("presenter disabled");
}

int present_gpu(void *image, int width, int height, void *) {
    if (!g.device) return 0;  // the first frame takes the pixel path, which brings the display up
    return present_image(static_cast<VkImage>(image), width, height) ? 1 : 0;
}

}  // namespace

extern "C" void glesvk_ps5_set_overlay(glesvk_ps5_OverlayFn fn) { g_overlay = fn; }

extern "C" int glesvk_ps5_open(int mode_height) {
    g_mode_height = mode_height;
    if (!glesvk_Init()) return 0;
    glesvk_SetPresentCallback(present_pixels, nullptr);
    glesvk_SetPresentImageCallback(present_gpu, nullptr);
    return 1;
}
