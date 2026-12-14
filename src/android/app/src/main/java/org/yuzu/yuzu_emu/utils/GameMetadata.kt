// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

package org.yuzu.yuzu_emu.utils

import org.yuzu.yuzu_emu.Backend
import org.yuzu.yuzu_emu.backendCall

object GameMetadata {
    fun getIsValid(path: String) =
        backendCall(Backend.stub::GameMetadata_getIsValid, path)

    fun getTitle(path: String) =
        backendCall(Backend.stub::GameMetadata_getTitle, path)

    fun getProgramId(path: String) =
        backendCall(Backend.stub::GameMetadata_getProgramId, path)

    fun getDeveloper(path: String) =
        backendCall(Backend.stub::GameMetadata_getDeveloper, path)

    fun getVersion(path: String, reload: Boolean) =
        backendCall(Backend.stub::GameMetadata_getVersion, path, reload)

    fun getIcon(path: String) =
        backendCall(Backend.stub::GameMetadata_getIcon, path)

    fun getBanner(path: String) =
        backendCall(Backend.stub::GameMetadata_getBanner, path)

    fun getLogo(path: String) =
        backendCall(Backend.stub::GameMetadata_getLogo, path)

    fun getIsHomebrew(path: String) =
        backendCall(Backend.stub::GameMetadata_getIsHomebrew, path)

    fun resetMetadata() =
        backendCall(Backend.stub::GameMetadata_resetMetadata)
}
