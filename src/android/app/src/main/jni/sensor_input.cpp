// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sensor_input.h"
#include "motion_protocol.h"

#include <android/log.h>
#include <android/looper.h>
#include <android/sensor.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <thread>

namespace Eden::Android::SensorInput {

namespace {

constexpr char kLogTag[] = "EdenMotion";

// Radians per revolution, mirroring GYRO_RADIANS_PER_REVOLUTION in Kotlin.
constexpr float GyroRadiansPerRevolution = 6.2831855f;
// Standard Earth gravity in m/s^2, mirroring SensorManager.GRAVITY_EARTH.
constexpr float GravityEarth = 9.80665f;

constexpr int TargetSamplingPeriodUs = 5000;
constexpr std::int64_t InitialDeltaUs = 5000;
constexpr std::int64_t MinDeltaUs = 1;
constexpr std::int64_t MaxDeltaUs = 100000;
constexpr int PollTimeoutMs = 16;

std::atomic<bool> running{false};
std::thread worker;
std::atomic<int> orientation{0};

float ClampToRange(float value, float range) {
    if (range > 0.0f) {
        if (value > range) value = range;
        if (value < -range) value = -range;
    }
    return value;
}

int ResolvePeriod(const ASensor* sensor, std::int64_t max_delay_us) {
    int period = TargetSamplingPeriodUs;
    const int min_delay = ASensor_getMinDelay(sensor);
    if (min_delay > period) {
        period = min_delay;
    }
    if (max_delay_us > 0) {
        const int max_delay = static_cast<int>(max_delay_us);
        if (max_delay < period) {
            period = max_delay;
        }
    }
    return period;
}

bool WritePayload(int fd, const MotionPayload& payload) {
    const char* buffer = reinterpret_cast<const char*>(&payload);
    std::size_t remaining = sizeof(payload);
    while (remaining > 0) {
        const ssize_t written = write(fd, buffer, remaining);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        buffer += written;
        remaining -= static_cast<std::size_t>(written);
    }
    return true;
}

void Worker(int fd, const std::string& package_name, Config config) {
    ALooper* looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    // Sensor access is attributed to the host application, so the manager has
    // to be created for its real package name. An empty name falls back to the
    // calling process, which is what the removed legacy entry point did.
    ASensorManager* manager = ASensorManager_getInstanceForPackage(package_name.c_str());
    if (manager == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "sensor manager unavailable");
        running.store(false);
        return;
    }

    ASensorEventQueue* queue =
        ASensorManager_createEventQueue(manager, looper, 0, nullptr, nullptr);
    if (queue == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "could not create sensor event queue");
        running.store(false);
        return;
    }

    const ASensor* gyro = ASensorManager_getDefaultSensor(manager, ASENSOR_TYPE_GYROSCOPE);
    const ASensor* accel = ASensorManager_getDefaultSensor(manager, ASENSOR_TYPE_ACCELEROMETER);

    if (gyro == nullptr && accel == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "no gyroscope or accelerometer available");
        ASensorManager_destroyEventQueue(manager, queue);
        running.store(false);
        return;
    }

    // The gyroscope drives the sample clock; the accelerometer only contributes
    // its latest reading. Devices without a working gyroscope fall back to the
    // accelerometer as the clock so motion still reaches the pad.
    bool has_gyro = false;
    if (gyro != nullptr) {
        const int period = ResolvePeriod(gyro, config.gyro_max_delay_us);
        has_gyro = ASensorEventQueue_registerSensor(queue, gyro, period, 0) >= 0;
        if (!has_gyro) {
            __android_log_print(ANDROID_LOG_WARN, kLogTag, "gyroscope registration failed");
        }
    }
    bool has_accel = false;
    if (accel != nullptr) {
        const int period = ResolvePeriod(accel, config.accel_max_delay_us);
        has_accel = ASensorEventQueue_registerSensor(queue, accel, period, 0) >= 0;
        if (!has_accel) {
            __android_log_print(ANDROID_LOG_WARN, kLogTag, "accelerometer registration failed");
        }
    }
    if (!has_gyro && !has_accel) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "no sensor could be registered");
        ASensorManager_destroyEventQueue(manager, queue);
        running.store(false);
        return;
    }

    // Latest six-axis sample. Without an accelerometer the gravity vector
    // defaults to one G along -Z, matching the Kotlin fallback.
    float gyro_x = 0.0f;
    float gyro_y = 0.0f;
    float gyro_z = 0.0f;
    float accel_x = 0.0f;
    float accel_y = 0.0f;
    float accel_z = -1.0f;

    std::int64_t last_timestamp_ns = 0;

    auto send_frame = [&](const ASensorEvent& event) {
        std::uint64_t delta_us;
        if (last_timestamp_ns == 0) {
            delta_us = static_cast<std::uint64_t>(InitialDeltaUs);
        } else {
            delta_us = static_cast<std::uint64_t>((event.timestamp - last_timestamp_ns) / 1000);
            if (delta_us < static_cast<std::uint64_t>(MinDeltaUs)) {
                delta_us = static_cast<std::uint64_t>(MinDeltaUs);
            }
            if (delta_us > static_cast<std::uint64_t>(MaxDeltaUs)) {
                delta_us = static_cast<std::uint64_t>(MaxDeltaUs);
            }
        }
        last_timestamp_ns = event.timestamp;

        const MotionPayload payload{
            .delta_timestamp_us = delta_us,
            .gyro_x = gyro_x,
            .gyro_y = gyro_y,
            .gyro_z = gyro_z,
            .accel_x = accel_x,
            .accel_y = accel_y,
            .accel_z = accel_z,
        };
        if (!WritePayload(fd, payload)) {
            __android_log_print(ANDROID_LOG_WARN, kLogTag, "motion pipe write failed (fd=%d)", fd);
            running.store(false);
        }
    };

    while (running.load()) {
        ALooper_pollOnce(PollTimeoutMs, nullptr, nullptr, nullptr);

        ASensorEvent event;
        while (ASensorEventQueue_getEvents(queue, &event, 1) > 0) {
            const bool flip = orientation.load() == 1;

            if (event.type == ASENSOR_TYPE_GYROSCOPE) {
                const float x = ClampToRange(event.data[0], config.gyro_max_range);
                const float y = ClampToRange(event.data[1], config.gyro_max_range);
                const float z = ClampToRange(event.data[2], config.gyro_max_range);
                if (flip) {
                    gyro_x = -y / GyroRadiansPerRevolution;
                    gyro_y = x / GyroRadiansPerRevolution;
                } else {
                    gyro_x = y / GyroRadiansPerRevolution;
                    gyro_y = -x / GyroRadiansPerRevolution;
                }
                gyro_z = z / GyroRadiansPerRevolution;

                if (has_gyro) {
                    send_frame(event);
                }
            } else if (event.type == ASENSOR_TYPE_ACCELEROMETER) {
                const float x = ClampToRange(event.data[0], config.accel_max_range);
                const float y = ClampToRange(event.data[1], config.accel_max_range);
                const float z = ClampToRange(event.data[2], config.accel_max_range);
                if (flip) {
                    accel_x = y / GravityEarth;
                    accel_y = -x / GravityEarth;
                } else {
                    accel_x = -y / GravityEarth;
                    accel_y = x / GravityEarth;
                }
                accel_z = -z / GravityEarth;

                if (!has_gyro) {
                    send_frame(event);
                }
            }

            if (!running.load()) {
                break;
            }
        }
    }

    ASensorManager_destroyEventQueue(manager, queue);
}

} // namespace

void Start(int fd, const std::string& package_name, const Config& config) {
    bool expected = false;
    if (!running.compare_exchange_strong(expected, true)) {
        return;
    }
    // A previous run may have finished on its own (pipe error); attaching a new
    // thread to a joinable std::thread would terminate the process.
    if (worker.joinable()) {
        worker.join();
    }
    worker = std::thread(Worker, fd, package_name, config);
}

void Stop() {
    running.store(false);
    if (worker.joinable()) {
        worker.join();
    }
}

void SetOrientation(int rotation) {
    orientation.store(rotation);
}

} // namespace Eden::Android::SensorInput
