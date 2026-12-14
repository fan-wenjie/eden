// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

@file:Keep
@file:JvmName("JniLibrary")

package org.yuzu.yuzu_emu

import androidx.annotation.Keep

@Keep
external fun nativeRecvFileDescriptor(fd: Int): Int

@Keep
external fun nativeSendFileDescriptor(fd: Int, value: Int)

/**
 * Reads one frame from a message socket. header[0] receives the method id
 * (positive for a call, negative for a reply, zero if the peer died) and
 * header[1] the payload size. Returns the payload, or null when empty.
 */
@Keep
external fun nativeRecvMessage(fd: Int, header: IntArray): ByteArray?

@Keep
external fun nativeSendMessage(fd: Int, num: Int, payload: ByteArray?)

/**
 * Starts the present pump thread. It owns the window system integration in
 * this process and presents the backend's shared buffers through a frontend
 * Vulkan swapchain.
 */
@Keep
external fun nativeStartPresent(fd: Int)

@Keep
external fun nativePresentSurfaceChanged(surface: android.view.Surface?, width: Int, height: Int)

@Keep
external fun nativePresentSurfaceDestroyed()

/**
 * Starts the native sensor thread. [fd] is the write end of the motion pipe
 * received from the backend; [packageName] is this application id, used for
 * sensor attribution. The remaining arguments carry the SensorManager
 * metadata (maximum range in raw sensor units and maximum delay in
 * microseconds) that the NDK sensor API does not expose.
 */
@Keep
external fun nativeStartMotion(
    fd: Int,
    packageName: String,
    gyroMaxRange: Float,
    gyroMaxDelayUs: Long,
    accelMaxRange: Float,
    accelMaxDelayUs: Long
)

@Keep
external fun nativeStopMotion()

/** Sets the display rotation (Surface.ROTATION_* units) used for axis mapping. */
@Keep
external fun nativeSetMotionOrientation(rotation: Int)
