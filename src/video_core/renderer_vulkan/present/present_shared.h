// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>

namespace Vulkan {

using u32 = std::uint32_t;
using s32 = std::int32_t;

#if defined(__ANDROID__)

/// Number of frames the backend keeps in flight. It is fixed and shared with
/// the frontend so no negotiation is needed: the frontend imports one
/// AHardwareBuffer per frame index.
constexpr u32 FRONT_PRESENT_FRAME_COUNT = 6;

/// Format of every shared AHardwareBuffer. Android only supports this one.
constexpr u32 FRONT_PRESENT_IMAGE_FORMAT = 37; // VK_FORMAT_R8G8B8A8_UNORM

/// Bridges owned by the JNI layer (it owns the present socket) and consumed by
/// PresentManager when it publishes a frame to the frontend. Every frame is completed by a single
/// sync_file: a timeline-semaphore-backed binary semaphore when the device has timeline semaphores,
/// a VkFence otherwise, both exported as a SYNC_FD that the frontend polls()+close()s.
struct FrontPresentHooks {
    std::function<void(u32 frame_index, u32 width, u32 height, u32 format, u32 layout_epoch,
                       void* ahb)>
        on_frame_created;
    std::function<void(u32 frame_id, u32 frame_index, s32 fence_fd, u32 frame_width,
                       u32 frame_height, u32 layout_width, u32 layout_height,
                       s32 screen_left, s32 screen_top, u32 screen_width, u32 screen_height,
                       u32 layout_epoch)>
        on_frame_ready;
    std::function<void(u32 frame_id)> on_frame_returned;
};

inline FrontPresentHooks g_front_present_hooks{};

inline FrontPresentHooks& PresentHooks() {
    return g_front_present_hooks;
}

/// Messages on the dedicated present socket. A create or frame message is
/// always followed by exactly one transferred object on the same socket: an
/// AHardwareBuffer handle for PresentMessageCreate, a sync_file fence fd for
/// PresentMessageFrame.
enum PresentMessage : s32 {
    PresentMessageCreate = 0x50,
    PresentMessageFrame = 0x51,
    PresentMessageReturn = 0x52,
};

struct PresentCreatePayload {
    u32 frame_index;
    u32 width;
    u32 height;
    u32 format;
    /// Layout generation this buffer was allocated for. Bumped on every extent change.
    u32 layout_epoch;
};

struct PresentFramePayload {
    u32 frame_id;
    u32 frame_index;
    u32 width;
    u32 height;
    /// Framebuffer layout the guest content was rendered into (layout space).
    u32 layout_width;
    u32 layout_height;
    u32 vsync_mode;
    /// Guest content rectangle inside the frame (letterbox aware). Zero when the backend has not
    /// recorded a layout for this frame yet; the frontend then falls back to the whole canvas.
    s32 screen_left;
    s32 screen_top;
    u32 screen_width;
    u32 screen_height;
    /// Layout generation of the buffer this frame was rendered into. The frontend drops a frame
    /// whose generation is older than the one the slot currently holds.
    u32 layout_epoch;
};

struct PresentReturnPayload {
    u32 frame_id;
};

#endif

} // namespace Vulkan
