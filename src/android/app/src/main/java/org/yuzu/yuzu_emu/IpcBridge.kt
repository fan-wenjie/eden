// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// Conversions between the app-side model classes and the protobuf structures
// that cross the IPC boundary to the backend process.

package org.yuzu.yuzu_emu

import org.yuzu.yuzu_emu.features.input.model.PlayerInput
import org.yuzu.yuzu_emu.ipc.ControllerType
import org.yuzu.yuzu_emu.ipc.DirectoryType as IpcDirectoryType
import org.yuzu.yuzu_emu.ipc.GameDir as IpcGameDir
import org.yuzu.yuzu_emu.ipc.OverlayControlData as IpcOverlayControlData
import org.yuzu.yuzu_emu.ipc.PlayerInput as IpcPlayerInput
import org.yuzu.yuzu_emu.model.DirectoryType
import org.yuzu.yuzu_emu.model.GameDir
import org.yuzu.yuzu_emu.overlay.model.OverlayControlData

fun GameDir.toIpc(): IpcGameDir {
    return IpcGameDir.newBuilder()
        .setPath(uriString)
        .setDeepScan(deepScan)
        .setType(
            when (type) {
                DirectoryType.GAME -> IpcDirectoryType.GAME
                DirectoryType.EXTERNAL_CONTENT -> IpcDirectoryType.EXTERNAL_CONTENT
            }
        )
        .build()
}

fun IpcGameDir.toApp(): GameDir {
    return GameDir(
        path,
        deepScan,
        when (type) {
            IpcDirectoryType.EXTERNAL_CONTENT -> DirectoryType.EXTERNAL_CONTENT
            else -> DirectoryType.GAME
        }
    )
}

fun OverlayControlData.toIpc(): IpcOverlayControlData {
    return IpcOverlayControlData.newBuilder()
        .setId(id)
        .setEnabled(enabled)
        .setLandscapePositionX(landscapePosition.first)
        .setLandscapePositionY(landscapePosition.second)
        .setPortraitPositionX(portraitPosition.first)
        .setPortraitPositionY(portraitPosition.second)
        .setFoldablePositionX(foldablePosition.first)
        .setFoldablePositionY(foldablePosition.second)
        .setIndividualScale(individualScale)
        .build()
}

fun IpcOverlayControlData.toApp(): OverlayControlData {
    return OverlayControlData(
        id,
        enabled,
        Pair(landscapePositionX, landscapePositionY),
        Pair(portraitPositionX, portraitPositionY),
        Pair(foldablePositionX, foldablePositionY),
        individualScale
    )
}

fun PlayerInput.toIpc(): IpcPlayerInput {
    return IpcPlayerInput.newBuilder()
        .setConnected(connected)
        .setControllerType(ControllerType.ProController)
        .addAllButtons(buttons.toList())
        .addAllAnalogs(analogs.toList())
        .addAllMotions(motions.toList())
        .setVibrationEnabled(vibrationEnabled)
        .setVibrationStrength(vibrationStrength)
        .setBodyColorLeft(bodyColorLeft.toInt())
        .setBodyColorRight(bodyColorRight.toInt())
        .setButtonColorLeft(buttonColorLeft.toInt())
        .setButtonColorRight(buttonColorRight.toInt())
        .setProfileName(profileName)
        .setUseSystemVibrator(useSystemVibrator)
        .build()
}

fun IpcPlayerInput.toApp(): PlayerInput {
    return PlayerInput(
        connected,
        buttonsList.toTypedArray(),
        analogsList.toTypedArray(),
        motionsList.toTypedArray(),
        vibrationEnabled,
        vibrationStrength,
        bodyColorLeft.toLong(),
        bodyColorRight.toLong(),
        buttonColorLeft.toLong(),
        buttonColorRight.toLong(),
        profileName,
        useSystemVibrator
    )
}
