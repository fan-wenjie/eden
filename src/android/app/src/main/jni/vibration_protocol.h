// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

namespace Eden::Android {

// Wire format for the backend -> frontend vibration socket. Keep this in sync
// with Backend.kt (VIBRATION_PAYLOAD_SIZE and the ByteBuffer field order).
struct VibrationPayload {
    std::uint16_t port;
    std::uint16_t low_amplitude;
    std::uint16_t high_amplitude;
    std::uint16_t low_frequency;
    std::uint16_t high_frequency;
    std::uint16_t duration_ms;
};

static_assert(sizeof(VibrationPayload) == 12, "VibrationPayload must stay 12 bytes");

// The Android input overlay is exposed as port 100 by EmulatedController. Any
// other port is a real controller assignment.
constexpr std::uint16_t AndroidOverlayPort = 100;
constexpr std::uint16_t DefaultVibrationDurationMs = 50;

} // namespace Eden::Android
