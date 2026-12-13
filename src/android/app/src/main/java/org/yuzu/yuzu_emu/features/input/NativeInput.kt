// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2024 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

package org.yuzu.yuzu_emu.features.input

import org.yuzu.yuzu_emu.backendCall

import org.yuzu.yuzu_emu.Backend


import org.yuzu.yuzu_emu.features.input.model.NativeButton
import org.yuzu.yuzu_emu.features.input.model.NativeAnalog
import org.yuzu.yuzu_emu.features.input.model.InputType
import org.yuzu.yuzu_emu.features.input.model.ButtonName
import org.yuzu.yuzu_emu.features.input.model.NpadStyleIndex
import org.yuzu.yuzu_emu.utils.NativeConfig
import org.yuzu.yuzu_emu.utils.ParamPackage
import android.view.InputDevice

object NativeInput {
    /**
     * Default controller id for each device
     */
    const val Player1Device = 0
    const val Player2Device = 1
    const val Player3Device = 2
    const val Player4Device = 3
    const val Player5Device = 4
    const val Player6Device = 5
    const val Player7Device = 6
    const val Player8Device = 7
    const val ConsoleDevice = 8

    /**
     * Button states
     */
    object ButtonState {
        const val RELEASED = 0
        const val PRESSED = 1
    }

    /**
     * Handles button press events for a gamepad.
     * @param guid 32 character hexadecimal string consisting of the controller's PID+VID.
     * @param port Port determined by controller connection order.
     * @param buttonId The Android Keycode corresponding to this event.
     * @param action Mask identifying which action is happening (button pressed down, or button released).
     */
    fun onGamePadButtonEvent(
        guid: String,
        port: Int,
        buttonId: Int,
        action: Int
    ) {
        backendCall(Backend.stub::NativeInput_onGamePadButtonEvent, guid, port, buttonId, action)
    }


    /**
     * Handles axis movement events.
     * @param guid 32 character hexadecimal string consisting of the controller's PID+VID.
     * @param port Port determined by controller connection order.
     * @param axis The axis ID.
     * @param value Value along the given axis.
     */
    fun onGamePadAxisEvent(guid: String, port: Int, axis: Int, value: Float) {
        backendCall(Backend.stub::NativeInput_onGamePadAxisEvent, guid, port, axis, value)
    }


    /**
     * Signals and load a nfc tag
     * @param data Byte array containing all the data from a nfc tag.
     */
    fun onReadNfcTag(data: ByteArray?) {
        backendCall(Backend.stub::NativeInput_onReadNfcTag, data ?: ByteArray(0))
    }


    /**
     * Removes current loaded nfc tag.
     */
    fun onRemoveNfcTag() {
        backendCall(Backend.stub::NativeInput_onRemoveNfcTag)
    }


    /**
     * Handles touch press events.
     * @param fingerId The finger id corresponding to this event.
     * @param xAxis The value of the x-axis on the touchscreen.
     * @param yAxis The value of the y-axis on the touchscreen.
     */
    fun onTouchPressed(fingerId: Int, xAxis: Float, yAxis: Float) {
        backendCall(Backend.stub::NativeInput_onTouchPressed, fingerId, xAxis, yAxis)
    }


    /**
     * Handles touch movement.
     * @param fingerId The finger id corresponding to this event.
     * @param xAxis The value of the x-axis on the touchscreen.
     * @param yAxis The value of the y-axis on the touchscreen.
     */
    fun onTouchMoved(fingerId: Int, xAxis: Float, yAxis: Float) {
        backendCall(Backend.stub::NativeInput_onTouchMoved, fingerId, xAxis, yAxis)
    }


    /**
     * Handles touch release events.
     * @param fingerId The finger id corresponding to this event
     */
    fun onTouchReleased(fingerId: Int) {
        backendCall(Backend.stub::NativeInput_onTouchReleased, fingerId)
    }


    /**
     * Sends a button input to the global virtual controllers.
     * @param port Port determined by controller connection order.
     * @param button The [NativeButton] corresponding to this event.
     * @param action Mask identifying which action is happening (button pressed down, or button released).
     */
    fun onOverlayButtonEvent(port: Int, button: NativeButton, action: Int) =
        onOverlayButtonEventImpl(port, button.int, action)

    private fun onOverlayButtonEventImpl(port: Int, buttonId: Int, action: Int) {
        android.util.Log.i("EdenInput", "overlayBtn port=$port btn=$buttonId act=$action")
        backendCall(Backend.stub::NativeInput_onOverlayButtonEventImpl, port, buttonId, action)
    }


    /**
     * Sends a joystick input to the global virtual controllers.
     * @param port Port determined by controller connection order.
     * @param stick The [NativeAnalog] corresponding to this event.
     * @param xAxis Value along the X axis.
     * @param yAxis Value along the Y axis.
     */
    fun onOverlayJoystickEvent(port: Int, stick: NativeAnalog, xAxis: Float, yAxis: Float) =
        onOverlayJoystickEventImpl(port, stick.int, xAxis, yAxis)

    private fun onOverlayJoystickEventImpl(
        port: Int,
        stickId: Int,
        xAxis: Float,
        yAxis: Float
    ) {
        backendCall(Backend.stub::NativeInput_onOverlayJoystickEventImpl, port, stickId, xAxis, yAxis)
    }


    /**
     * Handles motion events for the global virtual controllers.
     * @param port Port determined by controller connection order
     * @param deltaTimestamp The finger id corresponding to this event.
     * @param xGyro The value of the x-axis for the gyroscope.
     * @param yGyro The value of the y-axis for the gyroscope.
     * @param zGyro The value of the z-axis for the gyroscope.
     * @param xAccel The value of the x-axis for the accelerometer.
     * @param yAccel The value of the y-axis for the accelerometer.
     * @param zAccel The value of the z-axis for the accelerometer.
     */
    fun onDeviceMotionEvent(
        port: Int,
        deltaTimestamp: Long,
        xGyro: Float,
        yGyro: Float,
        zGyro: Float,
        xAccel: Float,
        yAccel: Float,
        zAccel: Float
    ) {
        backendCall {
            Backend.stub.NativeInput_onDeviceMotionEvent(port, deltaTimestamp, xGyro, yGyro, zGyro, xAccel, yAccel, zAccel)
        }
    }


    /**
     * Reloads all input devices from the currently loaded Settings::values.players into HID Core
     */
    fun reloadInputDevices() {
        backendCall(Backend.stub::NativeInput_reloadInputDevices)
    }


    /**
     * Gets the names of input devices registered with the input subsystem.
     */
    fun getInputDevices(): Array<String> = backendCall(Backend.stub::NativeInput_getInputDevices)


    /**
     * Reads all input profiles from disk. Must be called before creating a profile picker.
     */
    fun loadInputProfiles() {
        backendCall(Backend.stub::NativeInput_loadInputProfiles)
    }


    /**
     * Gets the names of each available input profile.
     */
    fun getInputProfileNames(): Array<String> = backendCall(Backend.stub::NativeInput_getInputProfileNames)


    /**
     * Checks if the user-provided name for an input profile is valid.
     * @param name User-provided name for an input profile.
     * @return Whether [name] is valid or not.
     */
    fun isProfileNameValid(name: String): Boolean = backendCall(Backend.stub::NativeInput_isProfileNameValid, name)


    /**
     * Creates a new input profile.
     * @param name The new profile's name.
     * @param playerIndex Index of the player that's currently being edited. Used to write the profile
     * name to this player's config.
     * @return Whether creating the profile was successful or not.
     */
    fun createProfile(name: String, playerIndex: Int): Boolean = backendCall(Backend.stub::NativeInput_createProfile, name, playerIndex)


    /**
     * Deletes an input profile.
     * @param name Name of the profile to delete.
     * @param playerIndex Index of the player that's currently being edited. Used to remove the profile
     * name from this player's config if they have it loaded.
     * @return Whether deleting this profile was successful or not.
     */
    fun deleteProfile(name: String, playerIndex: Int): Boolean = backendCall(Backend.stub::NativeInput_deleteProfile, name, playerIndex)


    /**
     * Loads an input profile.
     * @param name Name of the input profile to load.
     * @param playerIndex Index of the player that will have this profile loaded.
     * @return Whether loading this profile was successful or not.
     */
    fun loadProfile(name: String, playerIndex: Int): Boolean = backendCall(Backend.stub::NativeInput_loadProfile, name, playerIndex)


    /**
     * Saves an input profile.
     * @param name Name of the profile to save.
     * @param playerIndex Index of the player that's currently being edited. Used to write the profile
     * name to this player's config.
     * @return Whether saving the profile was successful or not.
     */
    fun saveProfile(name: String, playerIndex: Int): Boolean = backendCall(Backend.stub::NativeInput_saveProfile, name, playerIndex)


    /**
     * Intended to be used immediately before a call to [NativeConfig.saveControlPlayerValues]
     * Must be used while per-game config is loaded.
     */
    fun loadPerGameConfiguration(
        playerIndex: Int,
        selectedIndex: Int,
        selectedProfileName: String
    ) {
        backendCall(Backend.stub::NativeInput_loadPerGameConfiguration, playerIndex, selectedIndex, selectedProfileName)
    }


    /**
     * Tells the input subsystem to start listening for inputs to map.
     * @param type Type of input to map as shown by the int property in each [InputType].
     */
    fun beginMapping(type: Int) {
        backendCall(Backend.stub::NativeInput_beginMapping, type)
    }


    /**
     * Gets an input's [ParamPackage] as a serialized string. Used for input verification before mapping.
     * Must be run after [beginMapping] and before [stopMapping].
     */
    fun getNextInput(): String = backendCall(Backend.stub::NativeInput_getNextInput)


    /**
     * Tells the input subsystem to stop listening for inputs to map.
     */
    fun stopMapping() {
        backendCall(Backend.stub::NativeInput_stopMapping)
    }


    /**
     * Updates a controller's mappings with auto-mapping params.
     * @param playerIndex Index of the player to auto-map.
     * @param deviceParams [ParamPackage] representing the device to auto-map as received
     * from [getInputDevices].
     * @param displayName Name of the device to auto-map as received from the "display" param in [deviceParams].
     * Intended to be a way to provide a default name for a controller if the "display" param is empty.
     */
    fun updateMappingsWithDefault(
        playerIndex: Int,
        deviceParams: ParamPackage,
        displayName: String
    ) = updateMappingsWithDefaultImpl(playerIndex, deviceParams.serialize(), displayName)

    private fun updateMappingsWithDefaultImpl(
        playerIndex: Int,
        deviceParams: String,
        displayName: String
    ) {
        backendCall(
            Backend.stub::NativeInput_updateMappingsWithDefaultImpl,
            playerIndex,
            deviceParams,
            displayName
        )
    }


    /**
     * Gets the params for a specific button.
     * @param playerIndex Index of the player to get params from.
     * @param button The [NativeButton] to get params for.
     * @return A [ParamPackage] representing a player's specific button.
     */
    fun getButtonParam(playerIndex: Int, button: NativeButton): ParamPackage =
        ParamPackage(getButtonParamImpl(playerIndex, button.int))

    private fun getButtonParamImpl(playerIndex: Int, buttonId: Int): String =
        backendCall(Backend.stub::NativeInput_getButtonParamImpl, playerIndex, buttonId)


    /**
     * Sets the params for a specific button.
     * @param playerIndex Index of the player to set params for.
     * @param button The [NativeButton] to set params for.
     * @param param A [ParamPackage] to set.
     */
    fun setButtonParam(playerIndex: Int, button: NativeButton, param: ParamPackage) =
        setButtonParamImpl(playerIndex, button.int, param.serialize())

    private fun setButtonParamImpl(playerIndex: Int, buttonId: Int, param: String) {
        backendCall(Backend.stub::NativeInput_setButtonParamImpl, playerIndex, buttonId, param)
    }


    /**
     * Gets the params for a specific stick.
     * @param playerIndex Index of the player to get params from.
     * @param stick The [NativeAnalog] to get params for.
     * @return A [ParamPackage] representing a player's specific stick.
     */
    fun getStickParam(playerIndex: Int, stick: NativeAnalog): ParamPackage =
        ParamPackage(getStickParamImpl(playerIndex, stick.int))

    private fun getStickParamImpl(playerIndex: Int, stickId: Int): String =
        backendCall(Backend.stub::NativeInput_getStickParamImpl, playerIndex, stickId)


    /**
     * Sets the params for a specific stick.
     * @param playerIndex Index of the player to set params for.
     * @param stick The [NativeAnalog] to set params for.
     * @param param A [ParamPackage] to set.
     */
    fun setStickParam(playerIndex: Int, stick: NativeAnalog, param: ParamPackage) =
        setStickParamImpl(playerIndex, stick.int, param.serialize())

    private fun setStickParamImpl(playerIndex: Int, stickId: Int, param: String) {
        backendCall(Backend.stub::NativeInput_setStickParamImpl, playerIndex, stickId, param)
    }


    /**
     * Gets the int representation of a [ButtonName]. Tells you what to show as the mapped input for
     * a button/analog/other.
     * @param param A [ParamPackage] that represents a specific button's params.
     * @return The [ButtonName] for [param].
     */
    fun getButtonName(param: ParamPackage): ButtonName =
        ButtonName.from(getButtonNameImpl(param.serialize()))

    private fun getButtonNameImpl(param: String): Int =
        backendCall(Backend.stub::NativeInput_getButtonNameImpl, param)


    /**
     * Gets each supported [NpadStyleIndex] for a given player.
     * @param playerIndex Index of the player to get supported indexes for.
     * @return List of each supported [NpadStyleIndex].
     */
    fun getSupportedStyleTags(playerIndex: Int): List<NpadStyleIndex> =
        getSupportedStyleTagsImpl(playerIndex).map { NpadStyleIndex.from(it) }

    private fun getSupportedStyleTagsImpl(playerIndex: Int): IntArray =
        backendCall(Backend.stub::NativeInput_getSupportedStyleTagsImpl, playerIndex)


    /**
     * Gets the [NpadStyleIndex] for a given player.
     * @param playerIndex Index of the player to get an [NpadStyleIndex] from.
     * @return The [NpadStyleIndex] for a given player.
     */
    fun getStyleIndex(playerIndex: Int): NpadStyleIndex =
        NpadStyleIndex.from(getStyleIndexImpl(playerIndex))

    private fun getStyleIndexImpl(playerIndex: Int): Int =
        backendCall(Backend.stub::NativeInput_getStyleIndexImpl, playerIndex)


    /**
     * Sets the [NpadStyleIndex] for a given player.
     * @param playerIndex Index of the player to change.
     * @param style The new style to set.
     */
    fun setStyleIndex(playerIndex: Int, style: NpadStyleIndex) =
        setStyleIndexImpl(playerIndex, style.int)

    private fun setStyleIndexImpl(playerIndex: Int, styleIndex: Int) {
        backendCall(Backend.stub::NativeInput_setStyleIndexImpl, playerIndex, styleIndex)
    }


    /**
     * Checks if a device is a controller.
     * @param params [ParamPackage] for an input device retrieved from [getInputDevices]
     * @return Whether the device is a controller or not.
     */
    fun isController(params: ParamPackage): Boolean = isControllerImpl(params.serialize())

    private fun isControllerImpl(params: String): Boolean =
        backendCall(Backend.stub::NativeInput_isControllerImpl, params)


    /**
     * Checks if a controller is connected
     * @param playerIndex Index of the player to check.
     * @return Whether the player is connected or not.
     */
    fun getIsConnected(playerIndex: Int): Boolean = backendCall(Backend.stub::NativeInput_getIsConnected, playerIndex)


    /**
     * Connects/disconnects a controller and ensures that connection order stays in-tact.
     * @param playerIndex Index of the player to connect/disconnect.
     * @param connected Whether to connect or disconnect this controller.
     */
    fun connectControllers(playerIndex: Int, connected: Boolean = true) {
        val connectedControllers = mutableListOf<Boolean>().apply {
            if (connected) {
                for (i in 0 until 8) {
                    add(i <= playerIndex)
                }
            } else {
                for (i in 0 until 8) {
                    add(i < playerIndex)
                }
            }
        }
        connectControllersImpl(connectedControllers.toBooleanArray())
    }

    private fun connectControllersImpl(connected: BooleanArray) {
        backendCall(Backend.stub::NativeInput_connectControllersImpl, connected)
    }


    /**
     * Resets all of the button and analog mappings for a player.
     * @param playerIndex Index of the player that will have its mappings reset.
     */
    fun resetControllerMappings(playerIndex: Int) {
        backendCall(Backend.stub::NativeInput_resetControllerMappings, playerIndex)
    }

}
