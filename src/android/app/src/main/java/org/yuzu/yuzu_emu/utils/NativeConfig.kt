// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

package org.yuzu.yuzu_emu.utils

import org.yuzu.yuzu_emu.backendCall

import org.yuzu.yuzu_emu.Backend
import org.yuzu.yuzu_emu.toApp
import org.yuzu.yuzu_emu.toIpc


import org.yuzu.yuzu_emu.model.GameDir
import org.yuzu.yuzu_emu.overlay.model.OverlayControlData

import org.yuzu.yuzu_emu.features.input.model.PlayerInput

object NativeConfig {
    /**
     * Loads global config.
     */
    @Synchronized
    fun initializeGlobalConfig() {
        backendCall(Backend.stub::NativeConfig_initializeGlobalConfig)
    }


    /**
     * Destroys the stored global config object. This does not save the existing config.
     */
    @Synchronized
    fun unloadGlobalConfig() {
        backendCall(Backend.stub::NativeConfig_unloadGlobalConfig)
    }


    /**
     * Reads values in the global config file and saves them.
     */
    @Synchronized
    fun reloadGlobalConfig() {
        backendCall(Backend.stub::NativeConfig_reloadGlobalConfig)
    }


    /**
     * Saves global settings values in memory to disk.
     */
    @Synchronized
    fun saveGlobalConfig() {
        backendCall(Backend.stub::NativeConfig_saveGlobalConfig)
    }


    /**
     * Creates per-game config for the specified parameters. Must be unloaded once per-game config
     * is closed with [unloadPerGameConfig]. All switchable values that [NativeConfig] gets/sets
     * will follow the per-game config until the global config is reloaded.
     *
     * @param programId String representation of the u64 programId
     * @param fileName Filename of the game, including its extension
     */
    @Synchronized
    fun initializePerGameConfig(programId: String, fileName: String) {
        backendCall(Backend.stub::NativeConfig_initializePerGameConfig, programId, fileName)
    }


    @Synchronized
    fun isPerGameConfigLoaded(): Boolean = backendCall(Backend.stub::NativeConfig_isPerGameConfigLoaded)


    /**
     * Saves per-game settings values in memory to disk.
     */
    @Synchronized
    fun savePerGameConfig() {
        backendCall(Backend.stub::NativeConfig_savePerGameConfig)
    }


    /**
     * Destroys the stored per-game config object. This does not save the config.
     */
    @Synchronized
    fun unloadPerGameConfig() {
        backendCall(Backend.stub::NativeConfig_unloadPerGameConfig)
    }


    @Synchronized
    fun getBoolean(key: String, needsGlobal: Boolean): Boolean = backendCall(Backend.stub::NativeConfig_getBoolean, key, needsGlobal)


    @Synchronized
    fun setBoolean(key: String, value: Boolean) {
        backendCall(Backend.stub::NativeConfig_setBoolean, key, value)
    }


    @Synchronized
    fun getByte(key: String, needsGlobal: Boolean): Byte = backendCall(Backend.stub::NativeConfig_getByte, key, needsGlobal)


    @Synchronized
    fun setByte(key: String, value: Byte) {
        backendCall(Backend.stub::NativeConfig_setByte, key, value)
    }


    @Synchronized
    fun getShort(key: String, needsGlobal: Boolean): Short {
        return backendCall(Backend.stub::NativeConfig_getShort, key, needsGlobal).toShort()
    }

    @Synchronized
    fun setShort(key: String, value: Short) {
        backendCall(Backend.stub::NativeConfig_setShort, key, value.toInt())
    }

    @Synchronized
    fun getUnsignedShort(key: String, needsGlobal: Boolean): Int = backendCall(Backend.stub::NativeConfig_getUnsignedShort, key, needsGlobal)

    @Synchronized
    fun setUnsignedShort(key: String, value: Int) {
        backendCall(Backend.stub::NativeConfig_setUnsignedShort, key, value)
    }

    @Synchronized
    fun getInt(key: String, needsGlobal: Boolean): Int = backendCall(Backend.stub::NativeConfig_getInt, key, needsGlobal)


    @Synchronized
    fun setInt(key: String, value: Int) {
        backendCall(Backend.stub::NativeConfig_setInt, key, value)
    }


    @Synchronized
    fun getFloat(key: String, needsGlobal: Boolean): Float = backendCall(Backend.stub::NativeConfig_getFloat, key, needsGlobal)


    @Synchronized
    fun setFloat(key: String, value: Float) {
        backendCall(Backend.stub::NativeConfig_setFloat, key, value)
    }


    @Synchronized
    fun getLong(key: String, needsGlobal: Boolean): Long = backendCall(Backend.stub::NativeConfig_getLong, key, needsGlobal)


    @Synchronized
    fun setLong(key: String, value: Long) {
        backendCall(Backend.stub::NativeConfig_setLong, key, value)
    }


    @Synchronized
    fun getString(key: String, needsGlobal: Boolean): String = backendCall(Backend.stub::NativeConfig_getString, key, needsGlobal)


    @Synchronized
    fun setString(key: String, value: String) {
        backendCall(Backend.stub::NativeConfig_setString, key, value)
    }


    fun getIsRuntimeModifiable(key: String): Boolean = backendCall(Backend.stub::NativeConfig_getIsRuntimeModifiable, key)


    fun getPairedSettingKey(key: String): String = backendCall(Backend.stub::NativeConfig_getPairedSettingKey, key)


    fun getIsSwitchable(key: String): Boolean = backendCall(Backend.stub::NativeConfig_getIsSwitchable, key)


    @Synchronized
    fun usingGlobal(key: String): Boolean = backendCall(Backend.stub::NativeConfig_usingGlobal, key)


    @Synchronized
    fun setGlobal(key: String, global: Boolean) {
        backendCall(Backend.stub::NativeConfig_setGlobal, key, global)
    }


    fun getIsSaveable(key: String): Boolean = backendCall(Backend.stub::NativeConfig_getIsSaveable, key)


    fun getDefaultToString(key: String): String = backendCall(Backend.stub::NativeConfig_getDefaultToString, key)


    /**
     * Gets every [GameDir] in AndroidSettings::values.game_dirs
     */
    @Synchronized
    fun getGameDirs(): Array<GameDir> {
        return backendCall(Backend.stub::NativeConfig_getGameDirs)
            .map { it.toApp() }
            .toTypedArray()
    }


    /**
     * Clears the AndroidSettings::values.game_dirs array and replaces them with the provided array
     */
    @Synchronized
    fun setGameDirs(dirs: Array<GameDir>) {
        backendCall(Backend.stub::NativeConfig_setGameDirs, dirs.map { it.toIpc() }.toTypedArray())
    }


    /**
     * Adds a single [GameDir] to the AndroidSettings::values.game_dirs array
     */
    @Synchronized
    fun addGameDir(dir: GameDir) {
        backendCall(Backend.stub::NativeConfig_addGameDir, dir.toIpc())
    }


    /**
     * Clears the disabled addons array corresponding to [programId] and replaces them
     * with [disabledAddons]
     *
     * @param programId String representation of a game's program ID
     * @param disabledAddons Replacement array of disabled addons
     */
    @Synchronized
    fun setDisabledAddons(programId: String, disabledAddons: Array<String>) {
        backendCall(Backend.stub::NativeConfig_setDisabledAddons, programId, disabledAddons)
    }


    /**
     * Gets an array of [OverlayControlData] from settings
     *
     * @return An array of [OverlayControlData]
     */
    @Synchronized
    fun getOverlayControlData(): Array<OverlayControlData> {
        return backendCall(Backend.stub::NativeConfig_getOverlayControlData)
            .map { it.toApp() }
            .toTypedArray()
    }


    /**
     * Clears the AndroidSettings::values.overlay_control_data array and replaces its values
     * with [overlayControlData]
     *
     * @param overlayControlData Replacement array of [OverlayControlData]
     */
    @Synchronized
    fun setOverlayControlData(overlayControlData: Array<OverlayControlData>) {
        backendCall(
            Backend.stub::NativeConfig_setOverlayControlData,
            overlayControlData.map { it.toIpc() }.toTypedArray()
        )
    }


    @Synchronized
    fun getInputSettings(global: Boolean): Array<PlayerInput> {
        return backendCall(Backend.stub::NativeConfig_getInputSettings, global)
            .map { it.toApp() }
            .toTypedArray()
    }


    @Synchronized
    fun setInputSettings(value: Array<PlayerInput>, global: Boolean) {
        backendCall(
            Backend.stub::NativeConfig_setInputSettings,
            value.map { it.toIpc() }.toTypedArray(),
            global
        )
    }


    /**
     * Saves control values for a specific player
     * Must be used when per game config is loaded
     */
    @Synchronized
    fun saveControlPlayerValues() {
        backendCall(Backend.stub::NativeConfig_saveControlPlayerValues)
    }


    /**
     * Directory paths getters and setters
     */
    @Synchronized
    fun getSaveDir(): String = backendCall(Backend.stub::NativeConfig_getSaveDir)

    @Synchronized
    fun getDefaultSaveDir(): String = backendCall(Backend.stub::NativeConfig_getDefaultSaveDir)

    @Synchronized
    fun setSaveDir(path: String) {
        backendCall(Backend.stub::NativeConfig_setSaveDir, path)
    }

    @Synchronized
    fun getNandDir(): String = backendCall(Backend.stub::NativeConfig_getNandDir)

    @Synchronized
    fun setNandDir(path: String) {
        backendCall(Backend.stub::NativeConfig_setNandDir, path)
    }

    @Synchronized
    fun getSdmcDir(): String = backendCall(Backend.stub::NativeConfig_getSdmcDir)

    @Synchronized
    fun setSdmcDir(path: String) {
        backendCall(Backend.stub::NativeConfig_setSdmcDir, path)
    }


    /**
     * External Content Provider
     */
    @Synchronized
    fun getExternalContentDirs(): Array<String> = backendCall(Backend.stub::NativeConfig_getExternalContentDirs)

    @Synchronized
    fun setExternalContentDirs(dirs: Array<String>) {
        backendCall(Backend.stub::NativeConfig_setExternalContentDirs, dirs)
    }

}
