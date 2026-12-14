// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frontend half of the split present path. It lives in the APK process and owns
// the window system integration. Each shared AHardwareBuffer is imported into a
// frontend VkImage, blitted into a swapchain image and handed to
// vkQueuePresentKHR. The backend completion fence is only polled on the CPU and
// then closed; it is never imported as a VkFence.

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "android_protocol.h"
#include "video_core/renderer_vulkan/present/present_shared.h"
#include "jni/present/front_present.h"
#include "jni/present/front_vulkan.h"

#define FLOG(...) __android_log_print(ANDROID_LOG_INFO, "EdenFront", __VA_ARGS__)
#define FLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "EdenFront", __VA_ARGS__)

namespace Vulkan::FrontPresent {

namespace {

using namespace Vulkan;

// How long the completion fence is waited on before giving up and returning
// the slot anyway. A fence that never signals must not stall the backend.
constexpr int RELEASE_FENCE_TIMEOUT_MS = 1000;

int present_fd_to_use = -1;
std::mutex state_mutex;
std::condition_variable state_cv;
std::thread receiver_thread;
std::thread present_thread;
std::atomic<bool> keep_running{false};
std::atomic<bool> surface_dirty{false};
// Incremented for every new Surface. Clear jobs carry the epoch they were
// queued for and are ignored if a newer Surface arrived meanwhile.
std::atomic<uint64_t> surface_epoch{0};
u32 pending_width{};
u32 pending_height{};
ANativeWindow* pending_window{};

// Per-slot layout generation. A frame stamped with an older generation was
// rendered into a buffer the slot no longer has.
std::array<u32, FRONT_PRESENT_FRAME_COUNT> slot_epochs{};

// Frontend Vulkan context. Created once in the VulkanPresent thread; all its
// methods run on that thread. Null and vk_ready == false means initialization
// never succeeded: frames are still returned to the backend but nothing is
// presented. There is deliberately no Canvas fallback route.
std::unique_ptr<FrontVulkan::Context> vk_ctx;
bool vk_ready = false;

// ANativeWindow reference handed to the Vulkan context for its surface. Owned
// by the VulkanPresent thread; released on teardown or when the surface is
// replaced.
ANativeWindow* presenter_window{};

// The receiver thread owns the socket and transfers every create/frame message
// into this queue; the VulkanPresent thread consumes it in the same order. The
// queue is bounded to the same fixed frame count as the backend, so a slow
// frontend applies backpressure instead of growing latency.
struct PresentJob {
    enum class Type {
        Create,
        Frame,
        Clear,
    };

    Type type{};
    PresentCreatePayload create{};
    PresentFramePayload frame{};
    AHardwareBuffer* ahb{};
    int sync_fd{-1};
    // SetSurface/ClearSurface ordering token. A clear job must not destroy a
    // newer window that arrived after it was queued.
    uint64_t job_epoch{};
};

constexpr size_t MAX_PRESENT_QUEUE = FRONT_PRESENT_FRAME_COUNT;
std::deque<PresentJob> present_queue;
std::mutex queue_mutex;
std::condition_variable frame_cv;

void ReleaseJob(PresentJob& job) {
    if (job.ahb != nullptr) {
        AHardwareBuffer_release(job.ahb);
        job.ahb = nullptr;
    }
    if (job.sync_fd >= 0) {
        close(job.sync_fd);
        job.sync_fd = -1;
    }
}

void RequestStop() {
    keep_running.store(false);
    state_cv.notify_all();
    frame_cv.notify_all();
}

void SendReturn(u32 frame_id) {
    if (present_fd_to_use < 0) {
        return;
    }
    const PresentReturnPayload returned{.frame_id = frame_id};
    std::string data(sizeof(returned), '\0');
    std::memcpy(data.data(), &returned, sizeof(returned));
    if (!SendMessage(present_fd_to_use, PresentMessageReturn, data)) {
        FLOGE("present return send failed frame=%u errno=%d (%s): slot lost", frame_id, errno,
              std::strerror(errno));
    }
}

int WaitForFenceFd(int fd, int timeout_ms) {
    struct pollfd wait_fd{
        .fd = fd,
        .events = POLLIN,
        .revents = 0,
    };
    return poll(&wait_fd, 1, timeout_ms);
}

void Teardown() {
    // Drop the Vulkan context first: its slot images hold references to the
    // same AHBs.
    vk_ctx.reset();
    vk_ready = false;
    if (presenter_window != nullptr) {
        ANativeWindow_release(presenter_window);
        presenter_window = nullptr;
    }
}

bool InitVulkan(ANativeWindow* window, u32 width, u32 height) {
    auto context = std::make_unique<FrontVulkan::Context>();
    std::string reason;
    if (!context->Init(window, width, height, 0, reason)) {
        // No fallback route: keep the last frame on screen, log the failure,
        // and still return every slot to the backend.
        FLOGE("Vulkan present init failed: %s", reason.c_str());
        return false;
    }
    vk_ctx = std::move(context);
    vk_ready = true;
    return true;
}

// Per-60-frame diagnostic counters.
struct RouteStats {
    u32 frames = 0;
    u32 failures = 0;
    u32 poll_timeouts = 0;
    double worst_ms = 0.0;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
RouteStats vk_stats;

void RecordSample(RouteStats& stats, bool failure, double interval_ms) {
    ++stats.frames;
    stats.failures += failure ? 1 : 0;
    stats.worst_ms = std::max(stats.worst_ms, interval_ms);
    if (stats.frames >= 60) {
        const double total_ms = std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now() - stats.start)
                                    .count();
        FLOG("path=vulkan submitted=%u fps=%.1f worst=%.1f ms poll_timeout=%u failures=%u",
             stats.frames, 1000.0 * stats.frames / total_ms, stats.worst_ms, stats.poll_timeouts,
             stats.failures);
        stats.frames = 0;
        stats.failures = 0;
        stats.poll_timeouts = 0;
        stats.worst_ms = 0.0;
        stats.start = std::chrono::steady_clock::now();
    }
    stats.last = std::chrono::steady_clock::now();
}

// Returns true when the frame reached the swapchain. On any completion poll
// timeout/error the frame is NOT sampled and NOT presented: only a degradation
// log is recorded and the slot is returned to the backend untouched.
bool PresentFrameVulkan(const PresentFramePayload& payload, int sync_fd) {
    bool failure = false;

    if (sync_fd >= 0) {
        const auto t0 = std::chrono::steady_clock::now();
        const int poll_rc = WaitForFenceFd(sync_fd, RELEASE_FENCE_TIMEOUT_MS);
        const double elapsed_ms = std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
        close(sync_fd);
        sync_fd = -1;

        if (poll_rc == 0) {
            // Timed out: the AHB must not be sampled. Drop the frame, return the
            // slot, and count the degradation.
            ++vk_stats.poll_timeouts;
            FLOGE("backend fence poll timeout frame=%u (%.1f ms): frame not presented",
                  payload.frame_id, elapsed_ms);
            return false;
        }
        if (poll_rc < 0) {
            FLOGE("backend fence poll error frame=%u errno=%d: frame not presented",
                  payload.frame_id, errno);
            return false;
        }
    }

    if (vk_ready && vk_ctx) {
        const FrontVulkan::PresentOutcome outcome = vk_ctx->Present(
            payload.frame_index, payload.vsync_mode, payload.width, payload.height,
            payload.layout_width, payload.layout_height, payload.screen_left, payload.screen_top,
            payload.screen_width, payload.screen_height);
        switch (outcome) {
        case FrontVulkan::PresentOutcome::Success:
            break;
        case FrontVulkan::PresentOutcome::CopyFenceTimeout:
            FLOGE("copy fence timeout frame=%u", payload.frame_id);
            failure = true;
            break;
        default:
            FLOGE("vulkan present failed frame=%u outcome=%d", payload.frame_id,
                  static_cast<int>(outcome));
            failure = true;
            break;
        }
    } else {
        failure = true;
    }

    const double interval_ms = std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() - vk_stats.last)
                                   .count();
    RecordSample(vk_stats, failure, interval_ms);
    return !failure;
}

void ProcessJob(PresentJob& job) {
    switch (job.type) {
    case PresentJob::Type::Create: {
        AHardwareBuffer* ahb = job.ahb;
        job.ahb = nullptr;
        if (job.create.frame_index >= slot_epochs.size()) {
            FLOGE("shared buffer for an unknown slot %u", job.create.frame_index);
            AHardwareBuffer_release(ahb);
            break;
        }
        slot_epochs[job.create.frame_index] = job.create.layout_epoch;
        if (vk_ready && vk_ctx) {
            std::string reason;
            if (!vk_ctx->RegisterAhb(job.create.frame_index, ahb, job.create.width,
                                     job.create.height, job.create.layout_epoch, reason)) {
                FLOGE("register shared AHB slot %u failed: %s", job.create.frame_index,
                      reason.c_str());
                AHardwareBuffer_release(ahb);
            }
        } else {
            AHardwareBuffer_release(ahb);
        }
        break;
    }
    case PresentJob::Type::Frame: {
        // Apply a pending surface replacement before presenting this frame.
        if (surface_dirty.exchange(false)) {
            ANativeWindow* replacement = nullptr;
            u32 new_width = 0;
            u32 new_height = 0;
            {
                std::scoped_lock lock{state_mutex};
                replacement = pending_window;
                pending_window = nullptr;
                new_width = pending_width;
                new_height = pending_height;
            }
            if (vk_ready && vk_ctx) {
                std::string reason;
                if (!vk_ctx->ResetWindow(replacement, new_width, new_height, reason)) {
                    FLOGE("Vulkan window reset failed: %s", reason.c_str());
                }
                if (replacement != nullptr) {
                    if (presenter_window != nullptr) {
                        ANativeWindow_release(presenter_window);
                    }
                    presenter_window = replacement;
                } else if (presenter_window != nullptr) {
                    ANativeWindow_release(presenter_window);
                    presenter_window = nullptr;
                }
            } else if (replacement != nullptr) {
                ANativeWindow_release(replacement);
            }
        }

        const u32 slot = job.frame.frame_index;
        const bool stale = slot < slot_epochs.size() &&
                           job.frame.layout_epoch < slot_epochs[slot];
        // A frame rendered into a buffer of an older layout generation must not
        // reach the screen; the slot is still returned so the backend keeps its
        // frame accounting intact.
        if (stale) {
            if (job.sync_fd >= 0) {
                close(job.sync_fd);
                job.sync_fd = -1;
            }
            SendReturn(job.frame.frame_id);
            break;
        }

        const bool presented = PresentFrameVulkan(job.frame, job.sync_fd);
        job.sync_fd = -1;
        // The outcome was already drained inside Present on failure, so the slot
        // is safe to hand back; do not return it before that check.
        if (!presented) {
            FLOGE("frame=%u not presented; slot returned after drain", job.frame.frame_id);
        }
        SendReturn(job.frame.frame_id);
        break;
    }
    case PresentJob::Type::Clear: {
        if (job.job_epoch != surface_epoch.load()) {
            // A newer Surface arrived while this clear was queued. Keep the new
            // window and let the next Frame job recreate the swapchain.
            FLOG("skipping stale surface clear: job epoch=%llu current=%llu",
                 static_cast<unsigned long long>(job.job_epoch),
                 static_cast<unsigned long long>(surface_epoch.load()));
            break;
        }
        if (vk_ready && vk_ctx) {
            std::string reason;
            if (!vk_ctx->ResetWindow(nullptr, 0, 0, reason)) {
                FLOGE("Vulkan window clear failed: %s", reason.c_str());
            }
        }
        if (presenter_window != nullptr) {
            ANativeWindow_release(presenter_window);
            presenter_window = nullptr;
        }
        break;
    }
    }
}

void ReceiverLoop(int fd) {
    while (keep_running.load()) {
        std::string payload;
        const s32 code = RecvMessage(fd, &payload);
        if (code == 0) {
            const int saved_errno = errno;
            const int flags = fcntl(fd, F_GETFL);
            struct stat st {};
            const int stat_result = fstat(fd, &st);
            int socket_type = 0;
            socklen_t socket_type_size = sizeof(socket_type);
            const int type_result =
                getsockopt(fd, SOL_SOCKET, SO_TYPE, &socket_type, &socket_type_size);
            FLOGE("present socket read failed: fd=%d errno=%d flags=%#x stat=%d mode=%#o "
                  "so_type=%d type_result=%d",
                  fd, saved_errno, flags, stat_result, stat_result == 0
                                                       ? static_cast<unsigned>(st.st_mode)
                                                       : 0,
                  socket_type, type_result);
            FLOG("the backend closed the present socket");
            RequestStop();
            break;
        }

        PresentJob job{};
        switch (code) {
        case PresentMessageCreate: {
            if (payload.size() < sizeof(PresentCreatePayload)) {
                FLOGE("create payload too short (%zu < %zu): present stream out of step", payload.size(),
                      sizeof(PresentCreatePayload));
                RequestStop();
                break;
            }
            PresentCreatePayload create{};
            std::memcpy(&create, payload.data(), sizeof(create));
            AHardwareBuffer* ahb = nullptr;
            if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &ahb) != 0) {
                FLOGE("the shared buffer handle did not arrive: present stream out of step");
                RequestStop();
                break;
            }
            job.type = PresentJob::Type::Create;
            job.create = create;
            job.ahb = ahb;
            break;
        }
        case PresentMessageFrame: {
            if (payload.size() < sizeof(PresentFramePayload)) {
                FLOGE("frame payload too short (%zu < %zu): present stream out of step", payload.size(),
                      sizeof(PresentFramePayload));
                RequestStop();
                break;
            }
            PresentFramePayload frame_payload{};
            std::memcpy(&frame_payload, payload.data(), sizeof(frame_payload));
            const int sync_fd = recvFileDescriptor(fd);
            if (sync_fd < 0) {
                FLOGE("frame=%u arrived without a completion fd (errno=%d): present stream out of step",
                      frame_payload.frame_id, errno);
                RequestStop();
                break;
            }
            job.type = PresentJob::Type::Frame;
            job.frame = frame_payload;
            job.sync_fd = sync_fd;
            break;
        }
        default:
            FLOGE("unexpected present message code=%d size=%zu: present stream out of step", code,
                  payload.size());
            RequestStop();
            break;
        }
        if (!keep_running.load()) {
            ReleaseJob(job);
            break;
        }

        std::unique_lock lock{queue_mutex};
        frame_cv.wait(lock, [] {
            return present_queue.size() < MAX_PRESENT_QUEUE || !keep_running.load();
        });
        if (!keep_running.load()) {
            ReleaseJob(job);
            break;
        }
        present_queue.push_back(std::move(job));
        frame_cv.notify_one();
    }
}

void DrainQueue() {
    std::scoped_lock lock{queue_mutex};
    for (auto& job : present_queue) {
        ReleaseJob(job);
    }
    present_queue.clear();
}

void VulkanPresentLoop(int fd) {
    pthread_setname_np(pthread_self(), "VulkanPresent");

    ANativeWindow* window = nullptr;
    u32 width = 0;
    u32 height = 0;
    {
        std::unique_lock lock{state_mutex};
        state_cv.wait(lock, [] {
            return pending_window != nullptr || !keep_running.load();
        });
        window = pending_window;
        pending_window = nullptr;
        width = pending_width;
        height = pending_height;
        // This first window is consumed by InitVulkan below, not by a later
        // Frame job. Clear the dirty flag under the same lock so the first
        // frame does not tear the window down again as a "replacement".
        surface_dirty.store(false);
    }
    if (window == nullptr) {
        FLOGE("the surface never arrived, the frontend cannot present");
        DrainQueue();
        return;
    }

    if (InitVulkan(window, width, height)) {
        presenter_window = window;
    } else {
        // No fallback: release the native window and keep returning slots.
        ANativeWindow_release(window);
    }

    while (keep_running.load()) {
        PresentJob job{};
        {
            std::unique_lock lock{queue_mutex};
            const bool got_job = frame_cv.wait_for(lock, std::chrono::seconds(3), [] {
                return !present_queue.empty() || !keep_running.load();
            });
            if (!got_job && keep_running.load()) {
                FLOGE("VulkanPresent: no frame job for 3s, queue is empty");
            }
            if (present_queue.empty()) {
                if (!keep_running.load()) {
                    break;
                }
                continue;
            }
            job = std::move(present_queue.front());
            present_queue.pop_front();
            frame_cv.notify_one();
        }
        ProcessJob(job);
    }

    DrainQueue();
    Teardown();
}

} // Anonymous namespace

void Start(int fd) {
    if (keep_running.load()) {
        return;
    }
    FLOG("starting present threads on fd=%d flags=%#x", fd, fcntl(fd, F_GETFL));
    present_fd_to_use = fd;
    keep_running.store(true);
    present_thread = std::thread(VulkanPresentLoop, fd);
    receiver_thread = std::thread(ReceiverLoop, fd);
    present_thread.detach();
    receiver_thread.detach();
}

void ClearSurface();

void SetSurface(JNIEnv* env, jobject surface, uint32_t width, uint32_t height) {
    ANativeWindow* window = nullptr;
    if (surface != nullptr) {
        window = ANativeWindow_fromSurface(env, surface);
    }
    if (window == nullptr) {
        FLOGE("ANativeWindow_fromSurface returned null");
        ClearSurface();
        return;
    }
    const u32 actual_width = static_cast<u32>(ANativeWindow_getWidth(window));
    const u32 actual_height = static_cast<u32>(ANativeWindow_getHeight(window));
    {
        std::scoped_lock lock{state_mutex};
        if (pending_window != nullptr) {
            ANativeWindow_release(pending_window);
        }
        pending_window = window;
        pending_width = actual_width != 0 ? actual_width : width;
        pending_height = actual_height != 0 ? actual_height : height;
        ++surface_epoch;
        surface_dirty.store(true);
    }
    state_cv.notify_all();
}

void ClearSurface() {
    uint64_t clear_epoch = 0;
    {
        std::scoped_lock lock{state_mutex};
        clear_epoch = surface_epoch.load();
        if (pending_window != nullptr) {
            ANativeWindow_release(pending_window);
            pending_window = nullptr;
        }
        pending_width = 0;
        pending_height = 0;
        surface_dirty.store(false);
    }
    // Do not wait for the next Frame job: surfaceDestroyed() pauses emulation
    // first, so another frame may never arrive. The clear job runs on the
    // VulkanPresent thread where destroying the swapchain is safe.
    {
        std::scoped_lock lock{queue_mutex};
        PresentJob job{};
        job.type = PresentJob::Type::Clear;
        job.job_epoch = clear_epoch;
        present_queue.push_back(job);
        frame_cv.notify_one();
    }
}

} // namespace Vulkan::FrontPresent
