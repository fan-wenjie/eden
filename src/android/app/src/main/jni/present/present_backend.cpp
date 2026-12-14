// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "android_protocol.h"
#include "video_core/renderer_vulkan/present/present_shared.h"
#include "jni/present/present_backend.h"

import common.settings;

#define SPLIT_LOG(...) __android_log_print(ANDROID_LOG_INFO, "EdenSplit", __VA_ARGS__)
#define SPLIT_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "EdenSplit", __VA_ARGS__)

namespace Vulkan::PresentBackend {

namespace {
std::atomic<int> present_fd{-1};
std::atomic<bool> running{false};
// The present socket is written by the GPU thread (frame messages) and by the return thread
// (recreated buffers). All writes are serialized here so one message can never be interleaved
// with another.
std::mutex send_mutex;

// A present message that cannot be written leaves the stream framing undefined; the frontend can
// never receive or return the slot again. Fail loudly instead of running headless.
[[noreturn]] void FailPresentChannel(const char* what, u32 id, int error) {
    SPLIT_ERROR("backend present channel write failed (%s id=%u errno=%d: %s)", what, id, error,
                std::strerror(error));
    std::abort();
}

void OnFrameCreated(u32 frame_index, u32 width, u32 height, u32 format, u32 layout_epoch,
                    void* ahb) {
    if (present_fd.load() < 0) {
        return;
    }
    const PresentCreatePayload payload{
        .frame_index = frame_index,
        .width = width,
        .height = height,
        .format = format,
        .layout_epoch = layout_epoch,
    };
    std::string data(sizeof(payload), '\0');
    std::memcpy(data.data(), &payload, sizeof(payload));
    std::scoped_lock lock{send_mutex};
    const int fd = present_fd.load();
    if (fd < 0) {
        return;
    }
    if (!SendMessage(fd, PresentMessageCreate, data)) {
        FailPresentChannel("create", frame_index, errno);
    }
    if (AHardwareBuffer_sendHandleToUnixSocket(static_cast<AHardwareBuffer*>(ahb), fd) != 0) {
        FailPresentChannel("create handle", frame_index, errno);
    }
}

void OnFrameReady(u32 frame_id, u32 frame_index, s32 fence_fd, u32 frame_width, u32 frame_height,
                  u32 layout_width, u32 layout_height, s32 screen_left, s32 screen_top,
                  u32 screen_width, u32 screen_height, u32 layout_epoch) {
    if (present_fd.load() < 0) {
        close(fence_fd);
        return;
    }
    const PresentFramePayload payload{
        .frame_id = frame_id,
        .frame_index = frame_index,
        .width = frame_width,
        .height = frame_height,
        .layout_width = layout_width,
        .layout_height = layout_height,
        .vsync_mode = static_cast<u32>(Settings::values.vsync_mode.GetValue()),
        .screen_left = screen_left,
        .screen_top = screen_top,
        .screen_width = screen_width,
        .screen_height = screen_height,
        .layout_epoch = layout_epoch,
    };
    std::string data(sizeof(payload), '\0');
    std::memcpy(data.data(), &payload, sizeof(payload));
    bool sent = false;
    int send_error = 0;
    {
        std::scoped_lock lock{send_mutex};
        const int fd = present_fd.load();
        if (fd >= 0) {
            // Payload and descriptor are two wire messages: plain recv() would drop an SCM_RIGHTS
            // attached to the payload's first byte, so the fd travels in its own sendmsg. The mutex
            // keeps any other present write from landing between them.
            if (SendMessage(fd, PresentMessageFrame, data) &&
                SendFileDescriptorChecked(fd, fence_fd)) {
                sent = true;
            } else {
                send_error = errno;
            }
        } else {
            sent = true;
        }
    }
    close(fence_fd);
    if (!sent) {
        FailPresentChannel("frame", frame_id, send_error);
    }
}

void ReturnLoop() {
    const int fd = present_fd.load();
    while (running.load()) {
        std::string payload;
        const s32 code = RecvMessage(fd, &payload);
        if (code == 0) {
            SPLIT_LOG("backend: the frontend closed the present socket");
            break;
        }
        if (code != PresentMessageReturn || payload.size() < sizeof(PresentReturnPayload)) {
            SPLIT_ERROR("backend: unexpected present message code=%d size=%zu on return channel",
                        code, payload.size());
            continue;
        }
        PresentReturnPayload returned{};
        std::memcpy(&returned, payload.data(), sizeof(returned));
        if (PresentHooks().on_frame_returned) {
            PresentHooks().on_frame_returned(returned.frame_id);
        }
    }
}
} // namespace

void Start(int fd) {
    if (running.load()) {
        return;
    }
    present_fd.store(fd);
    running.store(true);
    PresentHooks().on_frame_created = OnFrameCreated;
    PresentHooks().on_frame_ready = OnFrameReady;
    std::thread(ReturnLoop).detach();
}

} // namespace Vulkan::PresentBackend
