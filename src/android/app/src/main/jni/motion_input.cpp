// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "motion_input.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>
#include <unistd.h>

#include "common/logging.h"
#include "input_common/drivers/virtual_gamepad.h"
#include "motion_protocol.h"
#include "native.h"

namespace Eden::Android::MotionInput {

namespace {

// Reads one full MotionPayload off the pipe, retrying across EINTR and short
// reads. Returns false when the frontend closed the pipe or an error occurred;
// the read end is closed by the loop on exit.
bool ReadPayload(int fd, MotionPayload& payload) {
    auto* data = reinterpret_cast<std::uint8_t*>(&payload);
    std::size_t offset = 0;
    while (offset < sizeof(MotionPayload)) {
        const ssize_t bytes = read(fd, data + offset, sizeof(MotionPayload) - offset);
        if (bytes < 0) {
            if (errno == EINTR) {
                continue;
            }
            LOG_ERROR(Input, "motion pipe read failed: {}", std::strerror(errno));
            return false;
        }
        if (bytes == 0) {
            LOG_INFO(Input, "motion pipe closed by frontend");
            return false;
        }
        offset += static_cast<std::size_t>(bytes);
    }
    return true;
}

void DispatchMotion(const MotionPayload& payload) {
    auto& session = EmulationSession::GetInstance();
    if (!session.IsRunning() || session.IsPaused()) {
        return;
    }
    InputCommon::VirtualGamepad* gamepad = session.GetInputSubsystem().GetVirtualGamepad();
    if (gamepad == nullptr) {
        return;
    }
    for (std::size_t i = 0; i < MotionPortCount; ++i) {
        const std::size_t port = MotionPorts[i];
        gamepad->SetMotionState(port, payload.delta_timestamp_us, payload.gyro_x,
                                 payload.gyro_y, payload.gyro_z, payload.accel_x,
                                 payload.accel_y, payload.accel_z);
    }
}

void ReadLoop(int fd) {
    while (true) {
        MotionPayload payload{};
        if (!ReadPayload(fd, payload)) {
            close(fd);
            return;
        }
        DispatchMotion(payload);
    }
}

} // namespace

void Start(int fd) {
    LOG_INFO(Input, "motion input pipe thread started on fd={}", fd);
    std::thread(ReadLoop, fd).detach();
}

} // namespace Eden::Android::MotionInput
