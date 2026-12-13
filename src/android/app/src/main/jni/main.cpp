// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <sys/prctl.h>
#include <sys/mman.h>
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

// Provided by libpreload; MAP_FAILED means the fixed guest address space
// reservation failed, in which case the backend cannot run.
extern void* virtual_base;

int main(int argc, char *argv[]) {
    InstallCrashHandler();
    int ret = 0;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    signal(SIGPIPE, SIG_IGN);
    if (MAP_FAILED == virtual_base)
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
