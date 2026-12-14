// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu

import android.os.ParcelFileDescriptor
import org.yuzu.yuzu_emu.applets.keyboard.SoftwareKeyboard
import org.yuzu.yuzu_emu.disk_shader_cache.DiskShaderCacheProgress
import org.yuzu.yuzu_emu.features.input.NativeInput
import org.yuzu.yuzu_emu.ipc.KeyboardConfig as IpcKeyboardConfig
import org.yuzu.yuzu_emu.ipc.KeyboardData as IpcKeyboardData

class Frontend {
    fun NativeLibrary_startMainLooper(): Int {
        return NativeLibrary.startMainLooper()
    }

    fun NativeLibrary_startPresent() {
        Backend.startPresent()
    }

    fun NativeLibrary_updateProgress(max: Long, progress: Long): Boolean {
        return NativeLibrary.updateProgress(max, progress)
    }

    fun NativeLibrary_exitEmulationActivity(resultCode: Int) {
        NativeLibrary.exitEmulationActivity(resultCode)
    }

    fun NativeLibrary_onEmulationStarted() {
        NativeLibrary.onEmulationStarted()
    }

    fun NativeLibrary_onEmulationStopped(status: Int) {
        NativeLibrary.onEmulationStopped(status)
    }

    fun NativeLibrary_onProgramChanged(programIndex: Int) {
        NativeLibrary.onProgramChanged(programIndex)
    }

    fun NativeLibrary_getParentDirectory(path: String): String {
        return NativeLibrary.getParentDirectory(path)
    }

    fun NativeLibrary_getFilename(path: String): String {
        return NativeLibrary.getFilename(path)
    }

    fun NativeLibrary_getSize(path: String): Long {
        return NativeLibrary.getSize(path)
    }

    fun NativeLibrary_isDirectory(path: String): Boolean {
        return NativeLibrary.isDirectory(path)
    }

    fun NativeLibrary_exists(path: String): Boolean {
        return NativeLibrary.exists(path)
    }

    fun NativeLibrary_openContentUri(uri: String, mode: String, fdAddr: Long) {
        val fd = NativeLibrary.openContentUri(uri, mode)
        if (fd < 0) {
            return
        }
        Backend.sendFileDescriptor(ParcelFileDescriptor.fromFd(fd))
        backendCall(Backend.stub::NativeLibrary_syncFileDescriptor, fdAddr)
    }

    fun NativeLibrary_setCurrentThreadName(name: String): Long {
        val thread = Thread.currentThread()
        if (name.isNotEmpty()) thread.name = name
        return thread.id
    }

    fun NativeInput_getAxesOfController(guid: String): IntArray {
        // Physical controllers are enumerated by the frontend and registered as
        // virtual pads; the IPC backend sees them through onGamePad* events.
        return IntArray(0)
    }

    fun NativeInput_getKeysOfController(guid: String): IntArray {
        return IntArray(0)
    }

    fun NativeInput_getPropertyOfControllers(): Array<String> {
        return emptyArray()
    }

    fun SoftwareKeyboard_executeNormal(config: IpcKeyboardConfig): IpcKeyboardData {
        val data = SoftwareKeyboard.executeNormal(config.toAppConfig())
        return IpcKeyboardData.newBuilder()
            .setResult(data.result)
            .setText(data.text)
            .build()
    }

    fun SoftwareKeyboard_executeInline(config: IpcKeyboardConfig) {
        SoftwareKeyboard.executeInline(config.toAppConfig())
    }

    fun DiskShaderCacheProgress_loadProgress(stage: Int, progress: Int, max: Int) {
        DiskShaderCacheProgress.loadProgress(stage, progress, max)
    }

    fun NetPlayManager_addNetPlayMessage(type: Int, message: String) {
        NativeLibrary.addNetPlayMessage(type, message)
    }

    fun NetPlayManager_clearChat() {
        NativeLibrary.clearChat()
    }

    fun NativeLibrary_getFileExtension(source: String): String {
        return NativeLibrary.getFileExtension(source)
    }

    fun NativeLibrary_copyFileToStorage(source: String, destdir: String): Boolean {
        return NativeLibrary.copyFileToStorage(source, destdir)
    }

    fun NativeLibrary_openExternalUrl(url: String) {
        NativeLibrary.openExternalUrl(url)
    }
}

private fun IpcKeyboardConfig.toAppConfig(): SoftwareKeyboard.KeyboardConfig {
    return SoftwareKeyboard.KeyboardConfig(
        okText,
        headerText,
        subText,
        guideText,
        initialText,
        leftOptionalSymbolKey.toShort(),
        rightOptionalSymbolKey.toShort(),
        maxTextLength,
        minTextLength,
        initialCursorPosition,
        type,
        passwordMode,
        textDrawType,
        keyDisableFlags,
        useBlurBackground,
        enableBackspaceButton,
        enableReturnButton,
        disableCancelButton
    )
}
