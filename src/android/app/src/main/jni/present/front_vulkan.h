// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR
#endif

#include <android/hardware_buffer.h>

#include <array>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

struct ANativeWindow;

namespace Vulkan::FrontVulkan {

constexpr uint32_t MaxSlots = 6;

/// One AHardwareBuffer imported into a frontend-local VkImage. The buffer stays
/// owned by the backend; the frontend only wraps the same physical memory and
/// never copies pixels into a second allocation.
struct SlotImage {
    AHardwareBuffer* ahb = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
    /// Layout generation this import was registered for. A frame with an older
    /// epoch must not be blitted from this slot.
    uint32_t epoch = 0;
};

enum class PresentOutcome {
    Success,
    AcquireFailed,
    SubmitFailed,
    PresentFailed,
    CopyFenceTimeout,
    OutOfDate,
    /// Backend completion fence was not signaled in time (or poll errored).
    /// The slot is returned to the backend untouched; nothing is sampled or
    /// presented for this frame.
    CompletionNotReady,
};

/// Frontend-side Vulkan context. All methods are called from the present pump
/// thread only; the context is not thread-safe.
class Context {
public:
    Context() = default;
    ~Context();

    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    /// Creates instance, physical device, logical device, queue, surface and
    /// swapchain for the given window. On failure fills fail_reason and leaves
    /// the context uninitialized.
    bool Init(ANativeWindow* window, uint32_t width, uint32_t height, uint32_t vsync_mode,
              std::string& fail_reason);

    /// Tears down every Vulkan object. Safe to call on an uninitialized context.
    void Shutdown();

    /// Recreates surface + swapchain after the surface changed. Passing a null
    /// window tears the surface and swapchain down while keeping the device.
    bool ResetWindow(ANativeWindow* window, uint32_t width, uint32_t height,
                     std::string& fail_reason);

    /// (Re)imports the AHB backing the given slot. Any previous image for the
    /// slot is destroyed first; the device is idled so no in-flight copy
    /// references it.
    bool RegisterAhb(uint32_t slot, AHardwareBuffer* ahb, uint32_t width, uint32_t height,
                     uint32_t epoch, std::string& fail_reason);

    /// Drops the imported image and releases the AHB reference for the slot.
    void ReleaseAhb(uint32_t slot);

    /// Blits the slot image into the swapchain and presents. Waits for the copy
    /// fence (1000 ms) so the AHB slot can be returned to the backend only after
    /// the GPU has finished reading it.
    ///
    /// The whole AHB frame is copied 1:1 onto the whole swapchain extent; the
    /// SurfaceView is fixed-ratio and centered by the compositor, so no frontend
    /// fit-scale or screen_* reprojection is applied. `layout_width/height` and
    /// `screen_*` are retained for diagnostics only.
    PresentOutcome Present(uint32_t slot, uint32_t vsync_mode, uint32_t src_width,
                            uint32_t src_height, uint32_t layout_width, uint32_t layout_height,
                            int32_t screen_left, int32_t screen_top, uint32_t screen_width,
                            uint32_t screen_height);

    bool IsReady() const { return device != VK_NULL_HANDLE; }

private:
    bool CreateInstance(std::string& fail_reason);
    bool SelectPhysicalDevice(std::string& fail_reason);
    bool CreateDevice(std::string& fail_reason);
    bool CreateSurface(ANativeWindow* window, std::string& fail_reason);
    bool CreateSwapchain(uint32_t width, uint32_t height, uint32_t vsync_mode,
                         VkSwapchainKHR old_swapchain, std::string& fail_reason);
    bool AllocatePerImageResources(std::string& fail_reason);
    void FreePerImageResources();
    void DestroySwapchain();
    bool RecreateSwapchain(uint32_t width, uint32_t height, uint32_t vsync_mode,
                           std::string& fail_reason);
    void ReleaseAhbInternal(SlotImage& slot);
    /// Sets the surface frame-rate hint. Called on the present pump thread after
    /// the surface/swapchain is (re)created. Best-effort; no-op when the symbol
    /// or API level is unavailable.
    void ApplyFrameRateHint(ANativeWindow* window);

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR swapchain_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkPresentModeKHR swapchain_present_mode = VK_PRESENT_MODE_FIFO_KHR;
    VkExtent2D swapchain_extent{};
    uint32_t image_count = 0;

    std::vector<VkImage> swap_images;
    std::vector<VkSemaphore> acquire_sems;
    std::vector<VkSemaphore> render_sems;
    std::vector<VkFence> copy_fences;

    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    std::array<SlotImage, MaxSlots> slots{};

    /// vkGetAndroidHardwareBufferPropertiesANDROID is not exported by the NDK
    /// libvulkan.so stub, so it is resolved once through vkGetDeviceProcAddr
    /// (the standard Vulkan extension dispatch) and cached here. Every other
    /// vk* entry point is called through the statically linked stub symbol.
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID get_ahb_props = nullptr;
};

} // namespace Vulkan::FrontVulkan
