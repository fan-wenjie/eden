// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace Eden::Android::MotionInput {

/// Starts the backend thread that drains the frontend motion pipe and feeds
/// the virtual gamepad. `fd` is the read end created in main().
void Start(int fd);

} // namespace Eden::Android::MotionInput
