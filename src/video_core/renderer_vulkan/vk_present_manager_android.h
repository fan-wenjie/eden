// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#if !defined(__ANDROID__)
#error "vk_present_manager_android.h is Android-only"
#endif

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <vector>

#include <boost/container/deque.hpp>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/present/present_shared.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;
class Scheduler;

// Keep this layout in sync with the desktop Frame in vk_present_manager.h. The two definitions
// are intentionally separate so the desktop implementation can remain identical to upstream.
struct Frame {
    u32 width;
    u32 height;
    u32 index;
    /// True for a frame taken from PresentManager's display slot pool. Capture and screenshot
    /// frames are local and are created at their own layout; they must never drive that pool.
    bool present_owned{};
    vk::Image image;
    vk::ImageView image_view;
    vk::ImageView storage_view;
    vk::Framebuffer framebuffer;
    vk::CommandBuffer cmdbuf;
    vk::Semaphore render_ready;
    vk::Fence present_done;
    bool storage_capable{};
    // Debug snapshot of the framebuffer layout that produced this frame. The ghost investigation
    // needs the layout and the on-screen rectangle next to the pixel dump.
    u32 layout_width{};
    u32 layout_height{};
    s32 screen_left{};
    s32 screen_top{};
    u32 screen_width{};
    u32 screen_height{};
};

/// Android implementation of the split-process present path. The backend never owns a
/// VkSwapchainKHR; frames are exported as AHardwareBuffers and handed to the frontend process.
class PresentManager {
public:
    PresentManager(const vk::Instance& instance, const Device& device, Scheduler& scheduler,
                   const FrontPresentHooks& hooks);
    ~PresentManager();

    /// Returns the last used presentation frame
    Frame* GetRenderFrame();

    /// Pushes a frame for presentation
    void Present(Frame* frame);

    /// Recreates the present frame to match the provided parameters
    void RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                       VkRenderPass rd, bool storage);

    /// Recreates every frame slot at the new extent. Called when the framebuffer layout changes so
    /// a 1280x720 slot cannot survive into a 2800x1260 session. Slots the frontend is still drawing
    /// from are not touched: their new extent is remembered and applied when they come back.
    void RecreateAllFrames(u32 width, u32 height, VkFormat image_view_format, VkRenderPass rd);

    /// True when at least one slot does not match the requested extent. Upstream keeps a single
    /// swapchain extent that is recreated as a whole; the AHB slots have to emulate that.
    [[nodiscard]] bool NeedsRecreateAll(u32 width, u32 height) const;

    [[nodiscard]] bool NeedsStorage(const Frame* frame, bool required) const {
        return required && frame->storage_capable && !frame->storage_view;
    }

    /// Waits for the present thread to finish presenting all queued frames.
    void WaitPresent();

    /// Records the framebuffer layout of the draw that produced `frame`.
    void SetFrameLayout(Frame* frame, u32 layout_width, u32 layout_height, s32 left, s32 top,
                        u32 width, u32 height);

    /// How many additional frames can be queued without stalling the render thread
    [[nodiscard]] size_t MaxExtraFrames() const {
        return image_count - 1;
    }

    [[nodiscard]] std::size_t SwapchainImageCount() const {
        return swapchain_image_count;
    }

    [[nodiscard]] VkFormat SwapchainImageFormat() const {
        return swapchain_image_format;
    }

    /// Format the Frame images are created with; the window adapt pass must use the same format.
    [[nodiscard]] VkFormat FrameViewFormat() const {
        return SwapchainImageFormat();
    }

    /// Called from the present socket thread when the frontend finished with a frame.
    void OnFrameReturned(u32 frame_id);

private:
    /// Completion mechanism handed to the frontend as a sync_file. The order mirrors upstream's
    /// MasterSemaphore: timeline semaphores first, VkFence only as a fallback.
    enum class SyncMode {
        Timeline, ///< Master timeline tick covers the release; the slot semaphore is exported
        Fence,    ///< A per-slot VkFence covers the release and is exported
    };

    /// Outcome of waiting for one published frame's completion signal.
    enum class Completion {
        Ready,
        NotReady, ///< Still inside the deferred publication window
        Failed,
    };

    /// Per-frame state that must not leak into the shared Frame type.
    struct FrameState {
        // Render target. Backend-local AHardwareBuffer, imported into Vulkan.
        void* ahb{};                       ///< AHardwareBuffer* of the render target
        VkImage image{};                   ///< Render target image, destroyed manually
        VkDeviceMemory memory{};           ///< Memory backing the render target image
        // Display buffer. Always a backend AHB and always the one exported to the frontend.
        void* display_ahb{};               ///< AHardwareBuffer* handed to the frontend
        VkImage display_image{};           ///< Image created over display_ahb
        VkDeviceMemory display_memory{};   ///< Memory imported for display_ahb
        u32 display_width{};               ///< Extent the display AHB was allocated with
        u32 display_height{};
        bool needs_acquire{};              ///< The frontend released this buffer back once
        vk::Semaphore present_semaphore{}; ///< Timeline mode only: slot semaphore exported as a
                                           ///< SYNC_FD once the release tick is reached
        /// Deferred layout recreate: the extent this slot must adopt once the frontend returned it.
        /// Zero when nothing is pending.
        u32 pending_width{};
        u32 pending_height{};
        /// Layout generation of the buffer in this slot. The frontend drops frames tagged with an
        /// older generation, so a slot rebuilt mid-flight cannot deliver its stale content.
        u32 epoch{};
    };

    struct PendingPresent {
        u32 frame_id;
        u32 frame_index;
        VkFence fence{VK_NULL_HANDLE};         ///< Fence mode; non-owning, owned by the Frame
        VkSemaphore semaphore{VK_NULL_HANDLE}; ///< Timeline mode. Non-owning: owned by the slot
        u64 tick{};                            ///< Timeline mode: master tick of the release flush
    };

    /// Takes a free frame from the pool, blocking until one is available.
    Frame* AcquireFreeFrame();

    [[nodiscard]] FrameState& State(Frame* frame) {
        return frame_states[frame->index];
    }

    void RecreateFrameAhb(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                          VkRenderPass rd);
    void DestroyFrameAhb(Frame* frame);
    void PublishFrame(Frame* frame);

    /// Allocates an AHardwareBuffer, imports it into a VkImage and returns both. With
    /// `render_target` the buffer is used as an attachment and gets a view plus framebuffer.
    void CreateAhbImage(u32 width, u32 height, VkFormat image_view_format, bool render_target,
                        void** out_ahb, VkImage* out_image, VkDeviceMemory* out_memory,
                        vk::ImageView* out_view, vk::Framebuffer* out_framebuffer, VkRenderPass rd);

    /// Records the render target -> display buffer copy into the given command buffer.
    void RecordPresentCopy(Frame* frame, vk::CommandBuffer cmdbuf);

    /// Records the queue family release of the frame image into the given command buffer.
    void RecordReleaseBarrier(Frame* frame, vk::CommandBuffer cmdbuf);

    /// Publishes through the scheduler so the master timeline covers the release.
    void PublishFrameTimeline(Frame* frame, u32 frame_id);

    /// Publishes with a private submission completed by the slot fence.
    void PublishFrameFence(Frame* frame, u32 frame_id);

    /// Waits for the completion signal of a published frame, bounded like the fence path.
    Completion WaitForCompletion(const PendingPresent& pending, bool force);

    /// Exports the frame's completion signal as a sync_file fd. Returns a negative value on error.
    int ExportSyncFd(const PendingPresent& pending);

    /// Exports the completion signals of finished frames and hands them to the frontend.
    void DrainPendingPresents(bool force);

    // The completion signal is only exported once it is ready, so publishing is deferred until the
    // frame is complete; PRESENT_DEFERRED_FRAMES keeps that window short.
    static constexpr std::size_t PRESENT_DEFERRED_FRAMES = 3;

    const Device& device;
    Scheduler& scheduler;
    /// Instance handle used by the completion-mechanism probes. Non-owning: the renderer owns
    /// the instance and outlives the present manager.
    const vk::Instance* instance{};
    vk::CommandPool cmdpool;
    std::vector<Frame> frames;
    boost::container::deque<Frame*> free_queue;
    std::condition_variable free_cv;
    std::mutex free_mutex;
    std::atomic<std::size_t> image_count{};
    std::atomic<std::size_t> swapchain_image_count{};
    std::atomic<VkFormat> swapchain_image_format{};
    std::vector<u32> inflight_ids;
    std::vector<PendingPresent> pending_presents;
    std::vector<FrameState> frame_states;
    FrontPresentHooks hooks;
    u32 next_frame_id{1};
    /// Bumped whenever the frame extent changes; carried on every create/frame message so the
    /// frontend can tell a slot rebuilt for the new layout from one still holding old content.
    u32 layout_epoch{1};
    /// Parameters a deferred slot rebuild needs after the frontend returns the slot.
    VkFormat pending_image_view_format{};
    VkRenderPass pending_render_pass{};
    /// Completion mechanism picked once in the constructor.
    SyncMode sync_mode{};
    /// Core entry points not present in the generated DeviceDispatch table.
    PFN_vkResetCommandBuffer reset_command_buffer{};
    PFN_vkGetFenceFdKHR get_fence_fd{};
    PFN_vkGetSemaphoreFdKHR get_semaphore_fd{};
};

} // namespace Vulkan
