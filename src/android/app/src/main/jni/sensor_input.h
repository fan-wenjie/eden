// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>

namespace Eden::Android::SensorInput {

// Sensor metadata the Kotlin side reads from SensorManager once at startup.
// The NDK sensor API does not expose the maximum delay, and the Java maximum
// range is the only reliable way to reject spurious out-of-range samples.
struct Config {
    // Maximum gyroscope range in rad/s (0 when unknown).
    float gyro_max_range = 0.0f;
    // Maximum gyroscope sampling delay in microseconds (0 when unknown).
    std::int64_t gyro_max_delay_us = 0;
    // Maximum accelerometer range in m/s^2 (0 when unknown).
    float accel_max_range = 0.0f;
    // Maximum accelerometer sampling delay in microseconds (0 when unknown).
    std::int64_t accel_max_delay_us = 0;
};

/// Starts the native sensor thread. `fd` is the write end of the
/// frontend -> backend motion pipe handed over during backend bootstrap and
/// `package_name` is the host application id used for sensor attribution.
/// Does nothing when the thread is already running.
void Start(int fd, const std::string& package_name, const Config& config);

/// Stops the sensor thread and waits for it to exit.
void Stop();

/// Sets the current display rotation in Surface.ROTATION_* units so the axis
/// mapping matches the device orientation.
void SetOrientation(int rotation);

} // namespace Eden::Android::SensorInput
