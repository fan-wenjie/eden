// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#if defined(__ANDROID__)
#include "video_core/renderer_vulkan/vk_present_manager_android.h"
#else
#include "video_core/renderer_vulkan/vk_present_manager.h"
#endif
