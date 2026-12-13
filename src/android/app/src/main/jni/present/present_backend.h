// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace Vulkan::PresentBackend {

/// Installs the PresentManager hooks that publish frames to the frontend and
/// starts the thread that consumes the returned-frame messages.
void Start(int fd);

} // namespace Vulkan::PresentBackend
