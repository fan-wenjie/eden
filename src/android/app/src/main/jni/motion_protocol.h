// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

namespace Eden::Android {

// Wire format for the frontend -> backend motion socket. The frontend's native
// sensor thread writes exactly one of these per six-axis sample; the backend
// thread reads them back and forwards them to the virtual gamepad. Keeping the
// payload fixed lets both sides use plain read()/write() without any framing.
struct MotionPayload {
    // Time since the previous sample in microseconds (already clamped).
    std::uint64_t delta_timestamp_us;
    // Gyroscope in revolutions per second.
    float gyro_x;
    float gyro_y;
    float gyro_z;
    // Accelerometer in G.
    float accel_x;
    float accel_y;
    float accel_z;
};

static_assert(sizeof(MotionPayload) == 32, "MotionPayload must stay 32 bytes");

// Device motion feeds both the handheld pad (port 0) and the console pad
// (port 8) so games see it in every npad style.
constexpr std::uint16_t MotionPorts[] = {0, 8};
constexpr std::size_t MotionPortCount = sizeof(MotionPorts) / sizeof(MotionPorts[0]);

} // namespace Eden::Android
