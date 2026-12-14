// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(__ANDROID__)

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <android/hardware_buffer.h>
#include <android/log.h>

#include "common/logging.h"
#include "video_core/renderer_vulkan/vk_present_manager_android.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/vulkan_common/vulkan_device.h"

#define SPLIT_LOG(...) __android_log_print(ANDROID_LOG_INFO, "EdenSplit", __VA_ARGS__)
#define SPLIT_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "EdenSplit", __VA_ARGS__)

namespace Vulkan {

namespace {
constexpr size_t MAX_FRAMES_IN_FLIGHT = 7;
constexpr u32 COMPLETION_WAIT_SPINS = 50;
constexpr u64 COMPLETION_WAIT_TIMEOUT_NS = 1'000'000;

vk::ImageView CreateImageView(const Device& device, VkImage image, VkFormat format) {
    return device.GetLogical().CreateImageView(VkImageViewCreateInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .components{},
        .subresourceRange{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                          .baseMipLevel = 0,
                          .levelCount = 1,
                          .baseArrayLayer = 0,
                          .layerCount = 1},
    });
}

/// Binary semaphore that can be handed to the frontend as a sync_file. Exporting a SYNC_FD moves
/// the signal payload out of the semaphore, so every use starts from a freshly created handle.
vk::Semaphore CreateExportableSemaphore(const Device& device) {
    const VkExportSemaphoreCreateInfo export_info{
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .pNext = nullptr,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    const VkSemaphoreCreateInfo semaphore_ci{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &export_info,
        .flags = 0,
    };
    return device.GetLogical().CreateSemaphore(semaphore_ci);
}

/// Timeline term of the upstream MasterSemaphore order. A timeline semaphore itself cannot be
/// exported as a SYNC_FD (the handle type needs a binary payload), so the device has to support
/// both timeline semaphores and exporting a binary semaphore.
bool ProbeTimelineSync(const vk::Instance& instance, const Device& device) {
    if (!device.HasTimelineSemaphore()) {
        LOG_INFO(Render_Vulkan, "External sync probe: timeline semaphores are unavailable");
        return false;
    }
    if (!device.GetAvailableExtensions().contains(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) {
        LOG_INFO(Render_Vulkan, "External sync probe: VK_KHR_external_semaphore_fd is unavailable");
        return false;
    }
    const auto get_properties =
        reinterpret_cast<PFN_vkGetPhysicalDeviceExternalSemaphorePropertiesKHR>(
            instance.Dispatch().vkGetInstanceProcAddr(
                *instance, "vkGetPhysicalDeviceExternalSemaphoreProperties"));
    if (get_properties == nullptr) {
        LOG_INFO(Render_Vulkan,
                 "External sync probe: vkGetPhysicalDeviceExternalSemaphoreProperties missing");
        return false;
    }
    const VkPhysicalDeviceExternalSemaphoreInfo semaphore_info{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
        .pNext = nullptr,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkExternalSemaphoreProperties semaphore_properties{
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
        .pNext = nullptr,
    };
    get_properties(device.GetPhysical(), &semaphore_info, &semaphore_properties);
    LOG_INFO(Render_Vulkan, "External sync probe: SYNC_FD semaphore features 0x{:x}",
             semaphore_properties.externalSemaphoreFeatures);
    return (semaphore_properties.externalSemaphoreFeatures &
            VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT) != 0;
}

/// Fence fallback, used only when the device has no usable timeline semaphore.
bool ProbeFenceSync(const vk::Instance& instance, const Device& device) {
    const auto extensions = device.GetAvailableExtensions();
    if (!extensions.contains(VK_KHR_EXTERNAL_FENCE_EXTENSION_NAME) ||
        !extensions.contains(VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME)) {
        LOG_INFO(Render_Vulkan, "External sync probe: VK_KHR_external_fence_fd is unavailable");
        return false;
    }

    const auto get_fence_properties =
        reinterpret_cast<PFN_vkGetPhysicalDeviceExternalFencePropertiesKHR>(
            instance.Dispatch().vkGetInstanceProcAddr(
                *instance, "vkGetPhysicalDeviceExternalFenceProperties"));
    if (get_fence_properties == nullptr) {
        LOG_INFO(Render_Vulkan,
                 "External sync probe: vkGetPhysicalDeviceExternalFenceProperties is unavailable");
        return false;
    }
    const VkPhysicalDeviceExternalFenceInfo fence_info{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,
        .pNext = nullptr,
        .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkExternalFenceProperties fence_properties{
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES,
        .pNext = nullptr,
    };
    get_fence_properties(device.GetPhysical(), &fence_info, &fence_properties);
    LOG_INFO(Render_Vulkan, "External sync probe: SYNC_FD fence features 0x{:x}",
             fence_properties.externalFenceFeatures);
    return (fence_properties.externalFenceFeatures & VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT) != 0;
}
} // Anonymous namespace

PresentManager::PresentManager(const vk::Instance& instance_, const Device& device_,
                               Scheduler& scheduler_, const FrontPresentHooks& hooks_)
    : device{device_}, scheduler{scheduler_}, instance{&instance_}, hooks{hooks_} {
    const auto extensions = device.GetAvailableExtensions();
    for (const char* name : {VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
                             VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME}) {
        if (!extensions.contains(name)) {
            SPLIT_ERROR("fatal: required Android present extension %s is unavailable", name);
            throw vk::Exception(VK_ERROR_EXTENSION_NOT_PRESENT);
        }
    }

    // Like upstream, the cross-process completion signal follows MasterSemaphore: timeline
    // semaphores when the driver has them, VkFence only as a fallback. The frontend consumes a
    // sync_file, so each mechanism is probed together with its SYNC_FD export. A device with
    // neither can never hand a finished frame over, so the present path refuses to start.
    if (ProbeTimelineSync(instance_, device)) {
        sync_mode = SyncMode::Timeline;
        get_semaphore_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
            device.GetDispatchLoader().vkGetDeviceProcAddr(*device.GetLogical(),
                                                           "vkGetSemaphoreFdKHR"));
        if (get_semaphore_fd == nullptr) {
            SPLIT_ERROR("fatal: vkGetSemaphoreFdKHR is unavailable");
            throw vk::Exception(VK_ERROR_EXTENSION_NOT_PRESENT);
        }
    } else if (ProbeFenceSync(instance_, device)) {
        sync_mode = SyncMode::Fence;
        get_fence_fd =
            reinterpret_cast<PFN_vkGetFenceFdKHR>(device.GetDispatchLoader().vkGetDeviceProcAddr(
                *device.GetLogical(), "vkGetFenceFdKHR"));
        if (get_fence_fd == nullptr) {
            SPLIT_ERROR("fatal: vkGetFenceFdKHR is unavailable");
            throw vk::Exception(VK_ERROR_EXTENSION_NOT_PRESENT);
        }
    } else {
        SPLIT_ERROR("fatal: neither timeline semaphores nor SYNC_FD fences are exportable");
        throw vk::Exception(VK_ERROR_EXTENSION_NOT_PRESENT);
    }
    LOG_INFO(Render_Vulkan, "Present completion signal: {}",
             sync_mode == SyncMode::Timeline ? "timeline semaphore" : "VkFence");

    image_count = std::min<size_t>(FRONT_PRESENT_FRAME_COUNT, MAX_FRAMES_IN_FLIGHT);
    swapchain_image_count = FRONT_PRESENT_FRAME_COUNT;
    swapchain_image_format = static_cast<VkFormat>(FRONT_PRESENT_IMAGE_FORMAT);
    SPLIT_LOG("backend present manager: this=%p free_cv=%p slots=%zu", this,
              static_cast<void*>(&free_cv), image_count.load());

    PresentHooks().on_frame_returned = [this](u32 frame_id) { OnFrameReturned(frame_id); };

    frames.resize(image_count);
    frame_states.resize(image_count);
    inflight_ids.resize(image_count);

    if (sync_mode == SyncMode::Fence) {
        VkExportFenceCreateInfo fence_export_info{
            .sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,
            .pNext = nullptr,
            .handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        VkFenceCreateInfo fence_ci{
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .pNext = &fence_export_info,
            .flags = 0,
        };
        for (u32 i = 0; i < image_count; ++i) {
            frames[i].present_done = device.GetLogical().CreateFence(fence_ci);
        }
    }

    for (u32 i = 0; i < image_count; ++i) {
        Frame& frame = frames[i];
        frame.index = i;
        frame.present_owned = true;
        frame.render_ready = device.GetLogical().CreateSemaphore();
        frame.storage_capable = false;
        if (sync_mode == SyncMode::Timeline) {
            frame_states[i].present_semaphore = CreateExportableSemaphore(device);
        }
        free_queue.push_back(&frame);
    }

    if (sync_mode == SyncMode::Fence) {
        // The fence path submits the release barrier independently of the scheduler, so it needs a
        // command buffer per slot. One command buffer per frame keeps that submission
        // allocation-free in the steady state.
        cmdpool = device.GetLogical().CreateCommandPool(VkCommandPoolCreateInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
                     VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = device.GetGraphicsFamily(),
        });
        auto cmdbuffers = cmdpool.Allocate(image_count);
        for (u32 i = 0; i < image_count; ++i) {
            frames[i].cmdbuf = vk::CommandBuffer{cmdbuffers[i], device.GetDispatchLoader()};
        }
        reset_command_buffer = reinterpret_cast<PFN_vkResetCommandBuffer>(
            device.GetDispatchLoader().vkGetDeviceProcAddr(*device.GetLogical(),
                                                           "vkResetCommandBuffer"));
        if (reset_command_buffer == nullptr) {
            SPLIT_ERROR("fatal: vkResetCommandBuffer is not available");
            std::abort();
        }
    }
}

PresentManager::~PresentManager() {
    PresentHooks().on_frame_returned = {};
    for (Frame& frame : frames) {
        DestroyFrameAhb(&frame);
    }
}

Frame* PresentManager::AcquireFreeFrame() {
    // Wait for free presentation frames
    std::unique_lock lock{free_mutex};
    while (free_queue.empty()) {
        const bool ready =
            free_cv.wait_for(lock, std::chrono::seconds(2), [this] { return !free_queue.empty(); });
        if (ready) {
            break;
        }
        // Every slot is still checked out. Dump who owns them so a stalled present path is
        // distinguishable from a slow GPU without attaching a debugger.
        SPLIT_ERROR("backend: no free present slot for >2s (this=%p free_cv=%p free=%zu slots=%zu "
                    "pending=%zu)",
                    this, static_cast<void*>(&free_cv), free_queue.size(), inflight_ids.size(),
                    pending_presents.size());
        for (size_t i = 0; i < inflight_ids.size(); ++i) {
            SPLIT_ERROR("  slot=%zu inflight_id=%u epoch=%u needs_acquire=%d", i, inflight_ids[i],
                        frame_states[i].epoch, frame_states[i].needs_acquire ? 1 : 0);
        }
    }

    // Take the frame from the queue
    Frame* frame = free_queue.front();
    free_queue.pop_front();
    return frame;
}

Frame* PresentManager::GetRenderFrame() {
    Frame* frame = AcquireFreeFrame();

    if (sync_mode == SyncMode::Timeline) {
        // The export in DrainPendingPresents moved the payload out of the slot semaphore, but a
        // driver may also leave it signaled. Recreate it so the next flush starts from an
        // unsignaled payload, mirroring the per-frame render_ready semaphore.
        State(frame).present_semaphore = CreateExportableSemaphore(device);
    } else if (frame->present_done) {
        // This slot's previous frame has been returned, so reset the pool fence before the upcoming
        // submit. Only reset when it still reports signaled; exporting the SYNC_FD consumes the
        // signal payload, in which case the fence is already back to unsignaled and a reset would
        // be a no-op.
        VkFence slot_fence = *frame->present_done;
        const vk::DeviceDispatch& reset_dld = device.GetDispatchLoader();
        if (reset_dld.vkGetFenceStatus(*device.GetLogical(), slot_fence) == VK_SUCCESS) {
            reset_dld.vkResetFences(*device.GetLogical(), 1, &slot_fence);
        }
    }

    // The frame is only handed out again after the frontend returned it, so refresh the render
    // semaphore for the upcoming scheduler flush.
    frame->render_ready = device.GetLogical().CreateSemaphore();
    FrameState& state = State(frame);
    if (state.needs_acquire) {
        // Take the shared buffer back from the foreign queue family: the
        // frontend released it there after presenting.
        scheduler.Record([this, frame](vk::CommandBuffer cmdbuf) {
            const std::array acquire{
                VkImageMemoryBarrier{
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .pNext = nullptr,
                    .srcAccessMask = 0,
                    .dstAccessMask =
                        VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                    .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
                    .dstQueueFamilyIndex = device.GetGraphicsFamily(),
                    .image = State(frame).display_image,
                    .subresourceRange{
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .baseMipLevel = 0,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = VK_REMAINING_ARRAY_LAYERS,
                    },
                },
            };
            cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, {}, {}, {},
                                   acquire);
        });
        state.needs_acquire = false;
    }

    return frame;
}

void PresentManager::Present(Frame* frame) {
    PublishFrame(frame);
}

void PresentManager::RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                                   VkRenderPass rd, bool storage) {
    // Capture and screenshot frames are built by their caller at Capture::Layout / the requested
    // screenshot layout. They are not part of the display ring, so there is no swapchain image to
    // recreate here; only record the extent so the original DrawToFrame decision tree stays intact.
    if (!frame->present_owned) {
        frame->width = width;
        frame->height = height;
        return;
    }
    if (storage) {
        // Upstream hands the frame's storage view to the frame generation pass. The AHB render
        // target has no storage-capable view, so generation is off for this arm.
        LOG_DEBUG(Render_Vulkan, "frame generation requested without a storage view");
    }
    RecreateFrameAhb(frame, width, height, image_view_format, rd);
}

void PresentManager::WaitPresent() {
    DrainPendingPresents(true);
    std::unique_lock lock{free_mutex};
    free_cv.wait(lock, [this] {
        return std::all_of(inflight_ids.begin(), inflight_ids.end(),
                           [](u32 id) { return id == 0; });
    });
}

bool PresentManager::NeedsRecreateAll(u32 width, u32 height) const {
    return std::any_of(frames.begin(), frames.end(), [width, height](const Frame& frame) {
        return frame.width != width || frame.height != height;
    });
}

void PresentManager::RecreateAllFrames(u32 width, u32 height, VkFormat image_view_format,
                                       VkRenderPass rd) {
    // Upstream recreates the swapchain as a whole, and only after WaitPresent() proved that no
    // frame is being presented. A slot the frontend is still drawing from must not be destroyed:
    // remember the extent it has to adopt and rebuild it when it comes back.
    DrainPendingPresents(true);
    pending_image_view_format = image_view_format;
    pending_render_pass = rd;
    ++layout_epoch;
    std::vector<u32> ready;
    {
        std::scoped_lock lock{free_mutex};
        for (u32 i = 0; i < frames.size(); ++i) {
            const Frame& frame = frames[i];
            if (frame.width == width && frame.height == height && frame_states[i].epoch != 0) {
                continue;
            }
            if (inflight_ids[i] != 0) {
                frame_states[i].pending_width = width;
                frame_states[i].pending_height = height;
                continue;
            }
            ready.push_back(i);
        }
    }
    // Rebuild outside the lock: handing a new buffer to the frontend is a socket write. These slots
    // are neither in flight nor in the free queue, so only this thread can touch them.
    for (const u32 i : ready) {
        RecreateFrameAhb(&frames[i], width, height, image_view_format, rd);
    }
}

void PresentManager::OnFrameReturned(u32 frame_id) {
    Frame* returned = nullptr;
    u32 pending_width = 0;
    u32 pending_height = 0;
    {
        std::scoped_lock lock{free_mutex};
        for (u32 i = 0; i < inflight_ids.size(); ++i) {
            if (inflight_ids[i] != frame_id) {
                continue;
            }
            inflight_ids[i] = 0;
            returned = &frames[i];
            pending_width = frame_states[i].pending_width;
            pending_height = frame_states[i].pending_height;
            frame_states[i].pending_width = 0;
            frame_states[i].pending_height = 0;
            break;
        }
        if (returned == nullptr) {
            LOG_WARNING(Render_Vulkan, "Returned unknown present frame id {}", frame_id);
            SPLIT_ERROR("backend: returned unknown present frame id %u", frame_id);
            for (size_t i = 0; i < inflight_ids.size(); ++i) {
                SPLIT_ERROR("  slot=%zu inflight_id=%u", i, inflight_ids[i]);
            }
            return;
        }
    }
    // The slot was rebuilt for a new layout while the frontend still had it. It is not in the free
    // queue yet, so it can be recreated here before anyone renders into it again.
    if (pending_width != 0 &&
        (returned->width != pending_width || returned->height != pending_height)) {
        RecreateFrameAhb(returned, pending_width, pending_height, pending_image_view_format,
                         pending_render_pass);
    }
    std::scoped_lock lock{free_mutex};
    free_queue.push_back(returned);
    free_cv.notify_one();
}

void PresentManager::RecordReleaseBarrier(Frame* frame, vk::CommandBuffer cmdbuf) {
    // Hand the buffer to the foreign queue family so the frontend can acquire it.
    const std::array release{
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = 0,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = device.GetGraphicsFamily(),
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .image = State(frame).display_image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, {}, {}, {}, release);
}

void PresentManager::PublishFrame(Frame* frame) {
    const u32 frame_id = next_frame_id++;
    {
        std::scoped_lock lock{free_mutex};
        inflight_ids[frame->index] = frame_id;
    }

    if (sync_mode == SyncMode::Timeline) {
        PublishFrameTimeline(frame, frame_id);
    } else {
        PublishFrameFence(frame, frame_id);
    }
    DrainPendingPresents(false);
}

void PresentManager::PublishFrameTimeline(Frame* frame, u32 frame_id) {
    // Same shape as upstream: the copy into the display buffer and its release barrier ride on the
    // scheduler's own submission, so the flush advances the master timeline semaphore and signals
    // the slot semaphore that the frontend's sync_file is exported from.
    scheduler.Record(
        [this, frame](vk::CommandBuffer cmdbuf) { RecordPresentCopy(frame, cmdbuf); });
    scheduler.Record(
        [this, frame](vk::CommandBuffer cmdbuf) { RecordReleaseBarrier(frame, cmdbuf); });
    // The release above hands the buffer to the foreign family, so the slot needs an acquire
    // barrier before it is rendered into again.
    State(frame).needs_acquire = true;
    // The renderer flushed the frame with render_ready; waiting on it keeps the release barrier
    // ordered after that submission, the same way upstream orders its swapchain copy. The master
    // timeline value returned by the flush is the completion authority of this frame.
    const u64 tick = scheduler.Flush(*State(frame).present_semaphore, *frame->render_ready);
    pending_presents.push_back(PendingPresent{
        .frame_id = frame_id,
        .frame_index = frame->index,
        .fence = VK_NULL_HANDLE,
        .semaphore = *State(frame).present_semaphore,
        .tick = tick,
    });
}

void PresentManager::PublishFrameFence(Frame* frame, u32 frame_id) {
    // Hand the buffer to the foreign queue family so the frontend can acquire it. The release
    // barrier is recorded in a private command buffer and submitted with the frame's completion
    // fence; wait on the render-completion semaphore so it is ordered after the renderer's flush.
    reset_command_buffer(*frame->cmdbuf, 0);
    frame->cmdbuf.Begin({
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    });
    RecordPresentCopy(frame, frame->cmdbuf);
    RecordReleaseBarrier(frame, frame->cmdbuf);
    frame->cmdbuf.End();

    // The scheduler submits its render flush asynchronously. Ensure the semaphore signal is already
    // in the queue before submitting the dependent release barrier.
    scheduler.WaitWorker();

    const VkFence fence = *frame->present_done;
    const VkSemaphore wait_semaphore = *frame->render_ready;
    const VkPipelineStageFlags wait_stage =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &wait_semaphore,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = frame->cmdbuf.address(),
        .signalSemaphoreCount = 0,
        .pSignalSemaphores = nullptr,
    };

    // The pool fence was reset when this slot was handed back out in GetRenderFrame.
    State(frame).needs_acquire = true;
    {
        std::scoped_lock lock{scheduler.submit_mutex};
        const VkResult result = device.GetGraphicsQueue().Submit(submit_info, fence);
        if (result == VK_ERROR_DEVICE_LOST) {
            device.ReportLoss();
        }
        vk::Check(result);
    }
    pending_presents.push_back(PendingPresent{
        .frame_id = frame_id,
        .frame_index = frame->index,
        .fence = fence,
        .semaphore = VK_NULL_HANDLE,
        .tick = 0,
    });
}

PresentManager::Completion PresentManager::WaitForCompletion(const PendingPresent& pending,
                                                             bool force) {
    if (sync_mode == SyncMode::Timeline) {
        MasterSemaphore& master = scheduler.GetMasterSemaphore();
        const auto reached = [&master, &pending] {
            master.Refresh();
            return master.IsFree(pending.tick);
        };
        if (reached()) {
            return Completion::Ready;
        }
        // The deferred window keeps ahead of the GPU; hold the frame back until the queue is full.
        if (!force && pending_presents.size() < PRESENT_DEFERRED_FRAMES) {
            return Completion::NotReady;
        }
        // Bounded wait on the master tick: a handful of 1ms rounds, mirroring the fence path.
        for (u32 spin = 0; spin < COMPLETION_WAIT_SPINS; ++spin) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (reached()) {
                return Completion::Ready;
            }
        }
        return Completion::Failed;
    }

    const vk::DeviceDispatch& dld = device.GetDispatchLoader();
    VkResult fence_status = dld.vkGetFenceStatus(*device.GetLogical(), pending.fence);
    u32 fence_wait_spins = 0;
    if (fence_status != VK_SUCCESS) {
        // The deferred window keeps ahead of the GPU; hold the frame back until the queue is
        // full.
        if (!force && pending_presents.size() < PRESENT_DEFERRED_FRAMES) {
            return Completion::NotReady;
        }
        // Bounded wait: a handful of 1ms vkWaitForFences rounds; on timeout report the failure
        // and return the slot to the caller.
        while (fence_status != VK_SUCCESS && fence_wait_spins < COMPLETION_WAIT_SPINS) {
            fence_status = dld.vkWaitForFences(*device.GetLogical(), 1, &pending.fence, VK_TRUE,
                                               COMPLETION_WAIT_TIMEOUT_NS);
            ++fence_wait_spins;
            if (fence_status == VK_TIMEOUT) {
                fence_status = dld.vkGetFenceStatus(*device.GetLogical(), pending.fence);
            }
        }
    }
    return fence_status == VK_SUCCESS ? Completion::Ready : Completion::Failed;
}

int PresentManager::ExportSyncFd(const PendingPresent& pending) {
    int sync_fd = -1;
    VkResult result = VK_SUCCESS;
    if (sync_mode == SyncMode::Timeline) {
        const VkSemaphoreGetFdInfoKHR fd_info{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
            .pNext = nullptr,
            .semaphore = pending.semaphore,
            .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        result = get_semaphore_fd(*device.GetLogical(), &fd_info, &sync_fd);
    } else {
        const VkFenceGetFdInfoKHR fd_info{
            .sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
            .pNext = nullptr,
            .fence = pending.fence,
            .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        result = get_fence_fd(*device.GetLogical(), &fd_info, &sync_fd);
    }
    if (result != VK_SUCCESS) {
        LOG_CRITICAL(Render_Vulkan, "Failed to export the present sync fd ({})",
                     static_cast<int>(result));
        return -1;
    }
    return sync_fd;
}

void PresentManager::DrainPendingPresents(bool force) {
    while (!pending_presents.empty()) {
        const PendingPresent& pending = pending_presents.front();

        // Readiness is judged from the completion mechanism itself. The master semaphore tick does
        // not advance on non-timeline devices, so the fallback must not rely on it.
        switch (WaitForCompletion(pending, force)) {
        case Completion::NotReady:
            return;
        case Completion::Failed:
            SPLIT_ERROR("backend: completion signal not reached for frame %u", pending.frame_id);
            if (hooks.on_frame_returned) {
                hooks.on_frame_returned(pending.frame_id);
            }
            pending_presents.erase(pending_presents.begin());
            continue;
        case Completion::Ready:
            break;
        }

        const int sync_fd = ExportSyncFd(pending);
        if (sync_fd < 0) {
            // A frame always carries exactly one fd, so publishing without it would put the
            // present socket out of step. Drop the frame instead.
            if (hooks.on_frame_returned) {
                hooks.on_frame_returned(pending.frame_id);
            }
        } else if (hooks.on_frame_ready) {
            Frame& ready = frames[pending.frame_index];
            hooks.on_frame_ready(pending.frame_id, pending.frame_index, sync_fd, ready.width,
                                 ready.height, ready.layout_width, ready.layout_height,
                                 ready.screen_left, ready.screen_top, ready.screen_width,
                                 ready.screen_height, State(&ready).epoch);
        }
        pending_presents.erase(pending_presents.begin());
    }
}

void PresentManager::SetFrameLayout(Frame* frame, u32 layout_width, u32 layout_height, s32 left,
                                    s32 top, u32 width, u32 height) {
    frame->layout_width = layout_width;
    frame->layout_height = layout_height;
    frame->screen_left = left;
    frame->screen_top = top;
    frame->screen_width = width;
    frame->screen_height = height;
}

void PresentManager::CreateAhbImage(u32 width, u32 height, VkFormat image_view_format,
                                    bool render_target, void** out_ahb, VkImage* out_image,
                                    VkDeviceMemory* out_memory, vk::ImageView* out_view,
                                    vk::Framebuffer* out_framebuffer, VkRenderPass rd) {
    AHardwareBuffer_Desc desc{};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    desc.stride = 0;

    AHardwareBuffer* ahb = nullptr;
    if (AHardwareBuffer_allocate(&desc, &ahb) != 0 || ahb == nullptr) {
        LOG_CRITICAL(Render_Vulkan, "Failed to allocate a {}x{} present AHardwareBuffer", width,
                     height);
        throw vk::Exception(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    }
    *out_ahb = ahb;

    const auto& logical = device.GetLogical();
    const vk::DeviceDispatch& dld = device.GetDispatchLoader();
    const VkDevice device_handle = *logical;

    const auto get_props = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        dld.vkGetDeviceProcAddr(device_handle, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (get_props == nullptr) {
        LOG_CRITICAL(Render_Vulkan, "vkGetAndroidHardwareBufferPropertiesANDROID is missing");
        throw vk::Exception(VK_ERROR_EXTENSION_NOT_PRESENT);
    }

    VkAndroidHardwareBufferFormatPropertiesANDROID format_props{
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
        .pNext = nullptr,
    };
    VkAndroidHardwareBufferPropertiesANDROID props{
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = &format_props,
    };
    vk::Check(get_props(device_handle, ahb, &props));
    if (format_props.format != VK_FORMAT_R8G8B8A8_UNORM) {
        LOG_CRITICAL(Render_Vulkan, "AHardwareBuffer format {} is not R8G8B8A8_UNORM",
                     static_cast<int>(format_props.format));
        throw vk::Exception(VK_ERROR_FORMAT_NOT_SUPPORTED);
    }

    const VkExternalMemoryImageCreateInfo external_info{
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    const VkImageCreateInfo image_ci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &external_info,
        .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent =
            {
                .width = width,
                .height = height,
                .depth = 1,
            },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    VkImage image_handle{};
    vk::Check(dld.vkCreateImage(device_handle, &image_ci, nullptr, &image_handle));
    *out_image = image_handle;

    const VkImportAndroidHardwareBufferInfoANDROID import_info{
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .pNext = nullptr,
        .buffer = ahb,
    };
    u32 memory_type_index = 0;
    while (memory_type_index < 32 && (props.memoryTypeBits & (1U << memory_type_index)) == 0) {
        ++memory_type_index;
    }
    const VkMemoryAllocateInfo alloc_info{
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import_info,
        .allocationSize = props.allocationSize,
        .memoryTypeIndex = memory_type_index,
    };
    vk::Check(dld.vkAllocateMemory(device_handle, &alloc_info, nullptr, out_memory));
    vk::Check(dld.vkBindImageMemory(device_handle, image_handle, *out_memory, 0));

    if (!render_target) {
        // The display buffer is only a blit destination; the frontend imports the AHB itself.
        *out_view = vk::ImageView{};
        *out_framebuffer = vk::Framebuffer{};
        return;
    }

    *out_view = CreateImageView(device, image_handle, image_view_format);
    const VkImageView image_view{**out_view};
    *out_framebuffer = logical.CreateFramebuffer(VkFramebufferCreateInfo{
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .renderPass = rd,
        .attachmentCount = 1,
        .pAttachments = &image_view,
        .width = width,
        .height = height,
        .layers = 1,
    });
}

void PresentManager::RecordPresentCopy(Frame* frame, vk::CommandBuffer cmdbuf) {
    // The render target stays in GENERAL and is only read, so its barrier is an execution/access
    // dependency, not a layout transition. Both images are GENERAL, which vkCmdBlitImage accepts
    // for source and destination.
    FrameState& state = State(frame);
    // Blit the whole render target over the whole display AHB extent. The display extent is the
    // AHB allocation size and can differ from the frame extent after a layout switch; a mismatch
    // must stretch over the target instead of silently writing the top-left corner.
    const u32 src_width = frame->width;
    const u32 src_height = frame->height;
    const u32 dst_width = state.display_width != 0 ? state.display_width : frame->width;
    const u32 dst_height = state.display_height != 0 ? state.display_height : frame->height;
    const bool size_mismatch = src_width != dst_width || src_height != dst_height;
    if (size_mismatch) {
        SPLIT_ERROR("present copy size mismatch frame=%ux%u display=%ux%u, stretching", src_width,
                    src_height, dst_width, dst_height);
    }
    const std::array barriers{
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = state.image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = state.display_image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {}, barriers);

    const VkImageBlit region{
        .srcSubresource{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcOffsets{
            {0, 0, 0},
            {static_cast<s32>(src_width), static_cast<s32>(src_height), 1},
        },
        .dstSubresource{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .dstOffsets{
            {0, 0, 0},
            {static_cast<s32>(dst_width), static_cast<s32>(dst_height), 1},
        },
    };
    cmdbuf.BlitImage(state.image, VK_IMAGE_LAYOUT_GENERAL, state.display_image,
                     VK_IMAGE_LAYOUT_GENERAL, region,
                     size_mismatch ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
}

void PresentManager::DestroyFrameAhb(Frame* frame) {
    const vk::DeviceDispatch& dld = device.GetDispatchLoader();
    FrameState& state = State(frame);
    frame->framebuffer.reset();
    frame->image_view.reset();
    frame->storage_view.reset();
    if (state.display_image != VkImage{}) {
        dld.vkDestroyImage(*device.GetLogical(), state.display_image, nullptr);
        state.display_image = VkImage{};
    }
    if (state.display_memory != VkDeviceMemory{}) {
        dld.vkFreeMemory(*device.GetLogical(), state.display_memory, nullptr);
        state.display_memory = VkDeviceMemory{};
    }
    if (state.display_ahb != nullptr) {
        AHardwareBuffer_release(static_cast<AHardwareBuffer*>(state.display_ahb));
        state.display_ahb = nullptr;
    }
    state.display_width = 0;
    state.display_height = 0;
    // The display image is gone, so a release to the foreign family can never be matched by an
    // acquire. Leaving the flag set would make the next GetRenderFrame record a FOREIGN ->
    // GRAPHICS ownership transfer for an image that was never released: an illegal transition
    // that can leave the first frame of the new buffer untouched.
    if (state.needs_acquire) {
        SPLIT_ERROR("recreate slot %u: dropping pending acquire with the display AHB", frame->index);
    }
    state.needs_acquire = false;
    if (state.image != VkImage{}) {
        dld.vkDestroyImage(*device.GetLogical(), state.image, nullptr);
        state.image = VkImage{};
    }
    if (state.memory != VkDeviceMemory{}) {
        dld.vkFreeMemory(*device.GetLogical(), state.memory, nullptr);
        state.memory = VkDeviceMemory{};
    }
    if (state.ahb != nullptr) {
        AHardwareBuffer_release(static_cast<AHardwareBuffer*>(state.ahb));
        state.ahb = nullptr;
    }
}

void PresentManager::RecreateFrameAhb(Frame* frame, u32 width, u32 height,
                                      VkFormat image_view_format, VkRenderPass rd) {
    DestroyFrameAhb(frame);
    FrameState& state = State(frame);

    frame->width = width;
    frame->height = height;

    CreateAhbImage(width, height, image_view_format, true, &state.ahb, &state.image,
                   &state.memory, &frame->image_view, &frame->framebuffer, rd);
    frame->storage_view = vk::ImageView{};
    frame->storage_capable = false;

    // Display buffer: always the AHB that crosses to the frontend.
    vk::ImageView unused_view;
    vk::Framebuffer unused_framebuffer;
    CreateAhbImage(width, height, image_view_format, false, &state.display_ahb, &state.display_image,
                   &state.display_memory, &unused_view, &unused_framebuffer, VK_NULL_HANDLE);
    state.display_width = width;
    state.display_height = height;

    // Stamped with the current layout generation: a frontend that still holds a frame from the
    // previous generation can drop it instead of drawing content of the old extent.
    state.epoch = layout_epoch;
    if (hooks.on_frame_created) {
        hooks.on_frame_created(frame->index, width, height, VK_FORMAT_R8G8B8A8_UNORM, layout_epoch,
                               static_cast<void*>(state.display_ahb));
    }
}

} // namespace Vulkan

#endif
