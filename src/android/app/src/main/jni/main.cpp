// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <sys/prctl.h>
#include <sys/mman.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <string>

#include "android_protocol.h"
#include "binder.h"
#include "crash_handler.h"
#include "frontend_client.h"
#include "ipc_transport.h"
#include "common/logging.h"
#include "input_common/drivers/android.h"
#include "motion_input.h"
#include "vibration_protocol.h"

static int vibratorFd{-1};

/// Present socket: frames and their sync fds go to the frontend process, the
/// returned-frame messages come back on the same socket.
int g_present_fd = -1;

static int socketpair(int fds[2]) {
    return socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
}

static int createFileDescriptor(int sendFd, int(*func)(int*) = &socketpair) {
    int fds[2];
    if (func(fds)) return -1;
    sendFileDescriptor(sendFd, fds[0]);
    close(fds[0]);
    return fds[1];
}

int GetThreadMessageSocket() {
    static thread_local const int fd = [] {
        const int socket = createFileDescriptor(fileDescriptorFd);
        if (socket < 0) exit(socket);
        return socket;
    }();
    return fd;
}

Common::Input::DriverResult InputCommon::Android::SetVibration(
        const PadIdentifier& identifier,
        const Common::Input::VibrationStatus& vibration) {
    const auto to_amplitude = [](f32 value) -> std::uint16_t {
        return static_cast<std::uint16_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    const auto to_frequency = [](f32 value) -> std::uint16_t {
        return static_cast<std::uint16_t>(std::clamp(value, 0.0f, 65535.0f));
    };

    const auto low_amplitude = to_amplitude(vibration.low_amplitude);
    const auto high_amplitude = to_amplitude(vibration.high_amplitude);
    const auto amplitude = std::max(low_amplitude, high_amplitude);

    const Eden::Android::VibrationPayload payload{
        .port = static_cast<std::uint16_t>(std::min<std::size_t>(identifier.port, 0xFFFF)),
        .low_amplitude = low_amplitude,
        .high_amplitude = high_amplitude,
        .low_frequency = to_frequency(vibration.low_frequency),
        .high_frequency = to_frequency(vibration.high_frequency),
        .duration_ms = static_cast<std::uint16_t>(
            amplitude == 0 ? 0 : Eden::Android::DefaultVibrationDurationMs),
    };

    if (vibratorFd < 0) {
        return Common::Input::DriverResult::NotSupported;
    }

    const auto* data = reinterpret_cast<const std::uint8_t*>(&payload);
    std::size_t remaining = sizeof(payload);
    while (remaining > 0) {
        const ssize_t written = write(vibratorFd, data, remaining);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            return Common::Input::DriverResult::ErrorWritingData;
        }
        data += written;
        remaining -= static_cast<std::size_t>(written);
    }

    return Common::Input::DriverResult::Success;
}

// eden has no NativeLibrary.syncFileDescriptor on its Kotlin side, so the
// frontend half of openContentUri sends the opened descriptor over the
// bootstrap channel and then calls this to store it at the address it passed
// to FrontendClient::NativeLibrary_openContentUri.
void Binder::NativeLibrary_syncFileDescriptor(int64_t fd_addr) {
    *reinterpret_cast<int*>(fd_addr) = recvFileDescriptor(fileDescriptorFd);
}

// The guest address space libpreload reserved. main() takes these over from the
// library's exports and unloads it again, so the rest of the backend only ever
// depends on these two globals.
void* virtual_base = MAP_FAILED;
size_t virtual_last = 0;

namespace {

/// Smallest arena libpreload may reserve: 2^38 bytes, the size of the NCE guest
/// address space (the non-NCE build reserves 2^39).
constexpr uintptr_t MinimumArenaSize = 1ULL << 38;

/// Looks libpreload up without loading it: the application puts it on LD_PRELOAD,
/// so it has to be in the process already. RTLD_NOLOAD keeps that a hard
/// requirement instead of silently mapping a second, differently placed arena.
void* OpenPreloadedLibrary() {
    void* preload = dlopen("libpreload.so", RTLD_NOW | RTLD_NOLOAD);
    if (preload) {
        return preload;
    }

    // Loaded by absolute path, so retry with the path next to this library.
    Dl_info info{};
    if (dladdr(&virtual_base, &info) != 0 && info.dli_fname) {
        std::string path{info.dli_fname};
        const auto slash = path.find_last_of('/');
        if (slash != std::string::npos) {
            path.resize(slash + 1);
            path += "libpreload.so";
            return dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
        }
    }
    return nullptr;
}

/// Re-opens libpreload, which the application loaded before the backend started,
/// takes over its arena parameters and unloads it again. The reservation itself
/// belongs to the process and outlives the library.
bool LoadPreloadArena() {
    void* preload = OpenPreloadedLibrary();
    if (!preload) {
        __android_log_print(ANDROID_LOG_ERROR, "EdenBackend",
                            "libpreload is not preloaded in this process: %s", dlerror());
        return false;
    }

    const auto* base = static_cast<void* const*>(dlsym(preload, "virtual_base"));
    const auto* last = static_cast<const size_t*>(dlsym(preload, "virtual_last"));
    if (!base || !last) {
        __android_log_print(ANDROID_LOG_ERROR, "EdenBackend",
                            "libpreload does not export its arena parameters: %s", dlerror());
        dlclose(preload);
        return false;
    }

    const auto address = reinterpret_cast<uintptr_t>(*base);
    const size_t size = *last;
    unsigned char resident = 0;
    if (*base == MAP_FAILED || address >= MinimumArenaSize || size < MinimumArenaSize ||
        mincore(*base, 0x1000, &resident) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, "EdenBackend",
                            "libpreload arena is unusable: virtual_base=0x%zx virtual_last=0x%zx "
                            "errno=%d",
                            static_cast<size_t>(address), size, errno);
        dlclose(preload);
        return false;
    }

    virtual_base = *base;
    virtual_last = size;
    dlclose(preload);

    // The linker loaded libpreload before the backend did, so it keeps the
    // library pinned and dlclose() only drops our reference. Report what actually
    // happened instead of assuming the library left the address space.
    if (void* resident = OpenPreloadedLibrary()) {
        dlclose(resident);
        __android_log_print(ANDROID_LOG_INFO, "EdenBackend",
                            "libpreload stays mapped (linker-loaded), reference dropped");
    } else {
        __android_log_print(ANDROID_LOG_INFO, "EdenBackend", "libpreload unmapped");
    }

    __android_log_print(ANDROID_LOG_INFO, "EdenBackend",
                        "libpreload identity arena: virtual_base=0x%zx virtual_last=0x%zx",
                        static_cast<size_t>(address), size);
    return true;
}

} // Anonymous namespace

int main(int argc, char *argv[]) {
    InstallCrashHandler();
    int ret = 0;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    signal(SIGPIPE, SIG_IGN);
    if (!LoadPreloadArena())
        return -1;
    if (fcntl(fileDescriptorFd, F_GETFD) < 0)
        return -2;
    if ((vibratorFd = createFileDescriptor(fileDescriptorFd, &pipe)) < 0)
        return vibratorFd;
    if ((g_present_fd = createFileDescriptor(fileDescriptorFd)) < 0)
        return g_present_fd;
    int motionFds[2];
    if (pipe(motionFds) < 0)
        return -3;
    sendFileDescriptor(fileDescriptorFd, motionFds[1]);
    close(motionFds[1]);
    Eden::Android::MotionInput::Start(motionFds[0]);
    FrontendClient::Instance().NativeLibrary_startMainLooper(&ret);
    return ret;
}
