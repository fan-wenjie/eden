// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <jni.h>
#include <cstdint>

namespace Vulkan::FrontPresent {

/// Starts the present receiver and VulkanPresent threads that talk to the
/// backend over the given socket. The receiver drains the socket, and the
/// VulkanPresent thread imports the backend's shared AHBs into a frontend
/// Vulkan swapchain and hands them to vkQueuePresentKHR.
void Start(int fd);

/// Hands a new Android surface to the VulkanPresent thread. The Vulkan context
/// recreates its surface and swapchain for it on the next frame.
void SetSurface(JNIEnv* env, jobject surface, uint32_t width, uint32_t height);

void ClearSurface();

} // namespace Vulkan::FrontPresent
