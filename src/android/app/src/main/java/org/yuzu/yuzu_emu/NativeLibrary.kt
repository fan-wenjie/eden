// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

package org.yuzu.yuzu_emu

import android.os.Handler
import android.os.Looper
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.locks.LockSupport
import org.json.JSONArray
import org.json.JSONException

import android.content.DialogInterface
import android.net.Uri
import android.text.Html
import android.text.method.LinkMovementMethod
import android.view.Surface
import android.view.View
import android.widget.TextView
import androidx.annotation.Keep
import androidx.core.net.toUri
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.lang.ref.WeakReference
import org.yuzu.yuzu_emu.activities.EmulationActivity
import org.yuzu.yuzu_emu.utils.DocumentsTree
import org.yuzu.yuzu_emu.utils.FileUtil
import org.yuzu.yuzu_emu.utils.Log
import org.yuzu.yuzu_emu.model.InstallResult
import org.yuzu.yuzu_emu.model.Patch
import org.yuzu.yuzu_emu.model.GameVerificationResult
import org.yuzu.yuzu_emu.network.NetPlayManager
import org.yuzu.yuzu_emu.applets.web.WebBrowser

/**
 * Class which contains methods that interact
 * with the native side of the Yuzu code.
 */
object NativeLibrary {
    /** Last display rotation reported by the activity; sent with SurfaceInfo. */
    @Volatile
    var displayRotation: Int = Surface.ROTATION_0

    // Frontend-owned Surface identity. The pointer / Java object itself never
    // crosses the process boundary; the backend only receives this opaque id.
    private val nextSurfaceId = AtomicLong(0L)
    private var activeSurface: Surface? = null
    private var activeSurfaceId: Long = 0L

    @Keep
    class RuntimeCheat(
        val id: Int,
        val name: String,
        val enabled: Boolean,
        val isMaster: Boolean,
        val type: Int,
        val parentId: Int
    ) {
        companion object {
            const val CHEAT = 0
            const val SUBMENU = 1
            const val ROOT = -1
        }
    }

    @Keep
    data class UpdateResult(
        var tag: String = "",
        var title: String = "",
        var body: String = "",
        var url: String = "",
        var assets: MutableList<String> = mutableListOf()
    ) {
        fun addAsset(asset: String) {
            assets.add(asset)
        }
    }

    @JvmField
    var sEmulationActivity = WeakReference<EmulationActivity?>(null)

    /** Progress sink for install/verify calls issued through the IPC backend. */
    var progressCallback = WeakReference<(max: Long, progress: Long) -> Boolean>(null)

    private lateinit var mainLooperHandler: Handler

    private var exitCode = 0

    fun waitForMainLooper() {
        while (!(::mainLooperHandler.isInitialized)) {
            Thread.yield()
        }
    }

    fun postToMainLooper(r: Runnable) {
        // During early start-up (before the backend handler thread has created
        // its looper) there is no handler yet; run inline instead of blocking.
        if (!::mainLooperHandler.isInitialized) {
            r.run()
            return
        }
        val thread = Thread.currentThread()
        mainLooperHandler.post {
            try {
                r.run()
            } catch (e: Exception) {
                e.printStackTrace()
                this.stopMainLooper(-1)
            } finally {
                LockSupport.unpark(thread)
            }
        }
        LockSupport.park()
    }

    fun startMainLooper(): Int {
        if (::mainLooperHandler.isInitialized)
            return 0
        Looper.prepare()
        Looper.myLooper()?.let {
            mainLooperHandler = Handler(it)
        }
        Looper.loop()
        return exitCode
    }

    fun stopMainLooper(code: Int) {
        if (::mainLooperHandler.isInitialized) {
            this.exitCode = code
            mainLooperHandler.looper.quit()
        }
    }

    /**
     * Forwards backend progress reports to the callback registered by the
     * install/verify call that is currently in flight.
     * @param max maximum value of progress
     * @param progress current value of progress
     * @return true if cancel.
     */
    fun updateProgress(max: Long, progress: Long): Boolean {
        return progressCallback.get()?.invoke(max, progress) ?: false
    }

    @Keep
    @JvmStatic
    fun openContentUri(path: String?, openmode: String?): Int {
        return if (DocumentsTree.isNativePath(path!!)) {
            YuzuApplication.documentsTree!!.openContentUri(path, openmode)
        } else {
            FileUtil.openContentUri(path, openmode)
        }
    }

    @Keep
    @JvmStatic
    fun getSize(path: String?): Long {
        return if (DocumentsTree.isNativePath(path!!)) {
            YuzuApplication.documentsTree!!.getFileSize(path)
        } else {
            FileUtil.getFileSize(path)
        }
    }

    @Keep
    @JvmStatic
    fun exists(path: String?): Boolean {
        return if (DocumentsTree.isNativePath(path!!)) {
            YuzuApplication.documentsTree!!.exists(path)
        } else {
            FileUtil.exists(path, suppressLog = true)
        }
    }

    @Keep
    @JvmStatic
    fun isDirectory(path: String?): Boolean {
        return if (DocumentsTree.isNativePath(path!!)) {
            YuzuApplication.documentsTree!!.isDirectory(path)
        } else {
            FileUtil.isDirectory(path)
        }
    }

    @Keep
    @JvmStatic
    fun getParentDirectory(path: String): String =
        if (DocumentsTree.isNativePath(path)) {
            YuzuApplication.documentsTree!!.getParentDirectory(path)
        } else {
            path
        }

    @Keep
    @JvmStatic
    fun getFilename(path: String): String =
        if (DocumentsTree.isNativePath(path)) {
            YuzuApplication.documentsTree!!.getFilename(path)
        } else {
            FileUtil.getFilename(Uri.parse(path))
        }

    @Keep
    @JvmStatic
    fun copyFileToStorage(source: String, destdir: String): Boolean {
        return FileUtil.copyUriToInternalStorage(
            source.toUri(),
            destdir
        ) != null
    }

    @Keep
    @JvmStatic
    fun getFileExtension(source: String): String {
        return FileUtil.getExtension(source.toUri())
    }

    fun setAppDirectory(directory: String) {
        backendCall(Backend.stub::NativeLibrary_setAppDirectory, directory)
    }


    /**
     * Installs a nsp or xci file to nand
     * @param filename String representation of file uri
     * @return int representation of [InstallResult]
     */
    fun installFileToNand(
        filename: String,
        callback: (max: Long, progress: Long) -> Boolean
    ): Int {
        progressCallback = WeakReference(callback)
        return backendCall(Backend.stub::NativeLibrary_installFileToNand, filename)
    }

    fun doesUpdateMatchProgram(programId: String, updatePath: String): Boolean = backendCall(Backend.stub::NativeLibrary_doesUpdateMatchProgram, programId, updatePath)


    fun initializeGpuDriver(
        hookLibDir: String?,
        customDriverDir: String?,
        customDriverName: String?,
        fileRedirectDir: String?
    ) {
        backendCall(Backend.stub::NativeLibrary_initializeGpuDriver, hookLibDir ?: "", customDriverDir ?: "", customDriverName ?: "", fileRedirectDir ?: "")
    }


    fun reloadKeys(): Boolean = backendCall(Backend.stub::NativeLibrary_reloadKeys)


    fun initializeSystem(reload: Boolean) {
        backendCall(Backend.stub::NativeLibrary_initializeSystem, reload)
    }


    /**
     * Begins emulation.
     */
    fun run(path: String?, programIndex: Int, frontendInitiated: Boolean) {
        backendCall(Backend.stub::NativeLibrary_run, path ?: "", programIndex, frontendInitiated)
    }

    // Surface Handling

    @Synchronized
    private fun surfaceIdFor(surface: Surface?): Long {
        if (surface == null) {
            activeSurface = null
            activeSurfaceId = 0L
            return 0L
        }
        if (activeSurface !== surface) {
            activeSurface = surface
            activeSurfaceId = nextSurfaceId.incrementAndGet()
            Log.debug("[NativeLibrary] New Surface id=$activeSurfaceId")
        }
        return activeSurfaceId
    }

    fun surfaceChanged(
        width: Int,
        height: Int,
        format: Int = 0,
        rotation: Int = displayRotation,
        valid: Boolean = true,
        surfaceId: Long = 0L
    ) {
        backendCall(
            Backend.stub::NativeLibrary_surfaceChanged,
            width,
            height,
            format,
            rotation,
            valid,
            surfaceId
        )
    }

    fun surfaceChanged(surf: Surface?, format: Int = 0, width: Int = 0, height: Int = 0) {
        // The Surface object cannot cross the process boundary. The frontend
        // keeps the real ANativeWindow; the backend receives the actual
        // Surface extent plus format/rotation/valid in SurfaceInfo fields.
        val surfaceId = surfaceIdFor(surf)
        nativePresentSurfaceChanged(surf, width, height)
        if (surf == null) {
            surfaceChanged(0, 0, format, displayRotation, false, 0L)
            return
        }
        surfaceChanged(
            width,
            height,
            format,
            displayRotation,
            width > 0 && height > 0,
            surfaceId
        )
    }

    fun surfaceDestroyed() {
        nativePresentSurfaceDestroyed()
        surfaceIdFor(null)
        backendCall(Backend.stub::NativeLibrary_surfaceDestroyed)
    }


    fun getAppletCaptureBuffer(): ByteArray = backendCall(Backend.stub::NativeLibrary_getAppletCaptureBuffer)

    fun getAppletCaptureWidth(): Int = backendCall(Backend.stub::NativeLibrary_getAppletCaptureWidth)

    fun getAppletCaptureHeight(): Int = backendCall(Backend.stub::NativeLibrary_getAppletCaptureHeight)


    /**
     * Unpauses emulation from a paused state.
     */
    fun unpauseEmulation() {
        backendCall(Backend.stub::NativeLibrary_unpauseEmulation)
    }


    /**
     * Pauses emulation.
     */
    fun pauseEmulation() {
        backendCall(Backend.stub::NativeLibrary_pauseEmulation)
    }


    /**
     * Stops emulation.
     */
    fun stopEmulation() {
        backendCall(Backend.stub::NativeLibrary_stopEmulation)
    }


    /**
     * Returns true if emulation is running (or is paused).
     */
    fun isRunning(): Boolean = backendCall(Backend.stub::NativeLibrary_isRunning)


    /**
     * Returns true if emulation is paused.
     */
    fun isPaused(): Boolean = backendCall(Backend.stub::NativeLibrary_isPaused)


    fun getRuntimeCheats(): Array<RuntimeCheat> {
        val json = backendCall(Backend.stub::NativeLibrary_getRuntimeCheats)
            .toString(Charsets.UTF_8)
        return try {
            val array = JSONArray(json)
            Array(array.length()) { index ->
                val entry = array.getJSONObject(index)
                RuntimeCheat(
                    entry.getInt("id"),
                    entry.getString("name"),
                    entry.getBoolean("enabled"),
                    entry.getBoolean("isMaster"),
                    entry.getInt("type"),
                    entry.getInt("parentId")
                )
            }
        } catch (e: JSONException) {
            emptyArray()
        }
    }

    /**
     * Toggles a cheat, or every regular cheat in a group or in the whole list ([RuntimeCheat.ROOT]).
     */
    fun setRuntimeCheatEnabled(id: Int, enabled: Boolean): Boolean = backendCall(Backend.stub::NativeLibrary_setRuntimeCheatEnabled, id, enabled)


    /**
     * Returns the performance stats for the current game
     */
    fun getPerfStats(): DoubleArray = backendCall(Backend.stub::NativeLibrary_getPerfStats)


    /**
     * Returns the number of shaders being built
     */
    fun getShadersBuilding(): Int = backendCall(Backend.stub::NativeLibrary_getShadersBuilding)


    /**
     * Returns the current CPU backend.
     */
    fun getCpuBackend(): String = backendCall(Backend.stub::NativeLibrary_getCpuBackend)


    /**
     * Returns the current GPU Driver.
     */
    fun getGpuDriver(): String = backendCall(Backend.stub::NativeLibrary_getGpuDriver)


    fun applySettings() {
        backendCall(Backend.stub::NativeLibrary_applySettings)
    }


    fun logSettings() {
        backendCall(Backend.stub::NativeLibrary_logSettings)
    }


    fun refreshThreadPolicies() {
        backendCall(Backend.stub::NativeLibrary_refreshThreadPolicies)
    }


    /**
     * Returns Vulkan driver version / API version / GPU model
     */
    fun getVulkanDriverVersion(): String = backendCall(Backend.stub::NativeLibrary_getVulkanDriverVersion)

    fun getVulkanApiVersion(): String = backendCall(Backend.stub::NativeLibrary_getVulkanApiVersion)

    fun getGpuModel(): String = backendCall(Backend.stub::NativeLibrary_getGpuModel)


    /**
     * Returns a summary of detailed information about the CPU.
     */
    fun getCpuSummary(): String = backendCall(Backend.stub::NativeLibrary_getCpuSummary)


    /**
     * Checks for available updates.
     */
    fun checkForUpdate(): UpdateResult? {
        val result = backendCall(Backend.stub::NativeLibrary_checkForUpdate)
        if (result.size < 4) {
            return null
        }
        return UpdateResult(
            tag = result[0],
            title = result[1],
            body = result[2],
            url = result[3],
            assets = result.drop(4).toMutableList()
        )
    }

    /**
     * Returns whether the update checker is enabled through CMAKE options.
     */
    fun isUpdateCheckerEnabled(): Boolean = backendCall(Backend.stub::NativeLibrary_isUpdateCheckerEnabled)


    /**
     * Returns the build version generated by CMake (BUILD_VERSION).
     */
    fun getBuildVersion(): String = backendCall(Backend.stub::NativeLibrary_getBuildVersion)


    /**
     *  playtime tracking
     */
    fun playTimeManagerInit() {
        backendCall(Backend.stub::NativeLibrary_playTimeManagerInit)
    }

    fun playTimeManagerStart() {
        backendCall(Backend.stub::NativeLibrary_playTimeManagerStart)
    }

    fun playTimeManagerStop() {
        backendCall(Backend.stub::NativeLibrary_playTimeManagerStop)
    }

    fun playTimeManagerGetPlayTime(programId: String): Long = backendCall(Backend.stub::NativeLibrary_playTimeManagerGetPlayTime, programId)

    fun playTimeManagerResetProgramPlayTime(programId: String) {
        backendCall(Backend.stub::NativeLibrary_playTimeManagerResetProgramPlayTime, programId)
    }

    fun playTimeManagerSetPlayTime(programId: String, playTimeSeconds: Long) {
        backendCall(Backend.stub::NativeLibrary_playTimeManagerSetPlayTime, programId, playTimeSeconds)
    }


    @Keep
    @JvmStatic
    fun addNetPlayMessage(type: Int, message: String) {
        val emulationActivity = sEmulationActivity.get()
        if (emulationActivity != null) {
            emulationActivity.addNetPlayMessages(type, message)
        } else {
            NetPlayManager.addNetPlayMessage(type, message)
        }
    }

    @Keep
    @JvmStatic
    fun clearChat() {
        NetPlayManager.clearChat()
    }

    fun initMultiplayer() {
        backendCall(Backend.stub::NativeLibrary_initMultiplayer)
    }


    @Keep
    @JvmStatic
    fun exitEmulationActivity(resultCode: Int) {
        val Success = 0
        val ErrorNotInitialized = 1
        val ErrorGetLoader = 2
        val ErrorSystemFiles = 3
        val ErrorSharedFont = 4
        val ErrorVideoCore = 5
        val ErrorUnknown = 6
        val ErrorLoader = 7

        val captionId: Int
        var descriptionId: Int
        when (resultCode) {
            ErrorVideoCore -> {
                captionId = R.string.loader_error_video_core
                descriptionId = R.string.loader_error_video_core_description
            }

            else -> {
                captionId = R.string.loader_error_encrypted
                descriptionId = R.string.loader_error_encrypted_roms_description
                if (!reloadKeys()) {
                    descriptionId = R.string.loader_error_encrypted_keys_description
                }
            }
        }

        val emulationActivity = sEmulationActivity.get()
        if (emulationActivity == null) {
            Log.warning("[NativeLibrary] EmulationActivity is null, can't exit.")
            return
        }

        val builder = MaterialAlertDialogBuilder(emulationActivity)
            .setTitle(captionId)
            .setMessage(
                Html.fromHtml(
                    emulationActivity.getString(descriptionId),
                    Html.FROM_HTML_MODE_LEGACY
                )
            )
            .setPositiveButton(android.R.string.ok) { _: DialogInterface?, _: Int ->
                emulationActivity.finish()
            }
            .setOnDismissListener { emulationActivity.finish() }
        emulationActivity.runOnUiThread {
            val alert = builder.create()
            alert.show()
            (alert.findViewById<View>(android.R.id.message) as TextView).movementMethod =
                LinkMovementMethod.getInstance()
        }
    }

    fun setEmulationActivity(emulationActivity: EmulationActivity?) {
        Log.debug("[NativeLibrary] Registering EmulationActivity.")
        sEmulationActivity = WeakReference(emulationActivity)
    }

    fun clearEmulationActivity() {
        Log.debug("[NativeLibrary] Unregistering EmulationActivity.")
        sEmulationActivity.clear()
    }

    @Keep
    @JvmStatic
    fun onEmulationStarted() {
        sEmulationActivity.get()!!.onEmulationStarted()
    }

    @Keep
    @JvmStatic
    fun onEmulationStopped(status: Int) {
        sEmulationActivity.get()!!.onEmulationStopped(status)
    }

    @Keep
    @JvmStatic
    fun onProgramChanged(programIndex: Int) {
        sEmulationActivity.get()!!.onProgramChanged(programIndex)
    }

    /**
     * Logs the Yuzu version, Android version and, CPU.
     */
    fun logDeviceInfo() {
        backendCall(Backend.stub::NativeLibrary_logDeviceInfo)
    }


    /**
     * Submits inline keyboard text. Called on input for buttons that result text.
     * @param text Text to submit to the inline software keyboard implementation.
     */
    fun submitInlineKeyboardText(text: String?) {
        backendCall(Backend.stub::NativeLibrary_submitInlineKeyboardText, text ?: "")
    }


    /**
     * Submits inline keyboard input. Used to indicate keys pressed that are not text.
     * @param key_code Android Key Code associated with the keyboard input.
     */
    fun submitInlineKeyboardInput(key_code: Int) {
        backendCall(Backend.stub::NativeLibrary_submitInlineKeyboardInput, key_code)
    }


    /**
     * Gets the launch path for a given applet. It is the caller's responsibility to also
     * set the system's current applet ID before trying to launch the nca given by this function.
     *
     * @param id The applet entry ID
     * @return The applet's launch path
     */
    fun getAppletLaunchPath(id: Long): String = backendCall(Backend.stub::NativeLibrary_getAppletLaunchPath, id)


    /**
     * Sets the system's current applet ID before launching.
     *
     * @param appletId One of the ids in the Service::AM::Applets::AppletId enum
     */
    fun setCurrentAppletId(appletId: Int) {
        backendCall(Backend.stub::NativeLibrary_setCurrentAppletId, appletId)
    }


    /**
     * Launch external URL when Web applet and opens browser
     *
     * @param String URL
     */
    @Keep
    @JvmStatic
    fun openExternalUrl(url: String) {
        WebBrowser.openExternal(url)
    }

    /**
     * Sets the cabinet mode for launching the cabinet applet.
     *
     * @param cabinetMode One of the modes that corresponds to the enum in Service::NFP::CabinetMode
     */
    fun setCabinetMode(cabinetMode: Int) {
        backendCall(Backend.stub::NativeLibrary_setCabinetMode, cabinetMode)
    }


    /**
     * Checks whether NAND contents are available and valid.
     *
     * @return 'true' if firmware is available
     */
    fun isFirmwareAvailable(): Boolean = backendCall(Backend.stub::NativeLibrary_isFirmwareAvailable)


    /**
     * Gets the firmware version.
     *
     * @return Reported firmware version
     */
    fun firmwareVersion(): String = backendCall(Backend.stub::NativeLibrary_firmwareVersion)


    /**
     * Check if a game requires firmware to be playable.
     *
     * @param programId The game's Program ID.
     * @return Whether or not the game requires firmware to be playable.
     */
    fun gameRequiresFirmware(programId: String): Boolean = backendCall(Backend.stub::NativeLibrary_gameRequiresFirmware, programId)


    /**
     * Installs keys from the specified path.
     *
     * @param path The path to install keys from.
     * @param ext What extension the keys should have.
     * @return The result code.
     */
    fun installKeys(path: String, ext: String): Int = backendCall(Backend.stub::NativeLibrary_installKeys, path, ext)


    /**
     * @return Whether this GPU can run the Lossless Scaling frame generation shaders,
     *         which are built against the Vulkan memory model.
     */
    fun supportsFrameGeneration(): Boolean = backendCall(Backend.stub::NativeLibrary_supportsFrameGeneration)


    /**
     * @return Path the user-supplied Lossless Scaling library is expected at.
     */
    fun getLosslessDllPath(): String = backendCall(Backend.stub::NativeLibrary_getLosslessDllPath)


    /**
     * Parses the installed Lossless Scaling library and checks that every shader the
     * frame generation chain needs is present.
     *
     * @return The result code, matching the losslessDllResults array.
     */
    fun validateLosslessDll(): Int = backendCall(Backend.stub::NativeLibrary_validateLosslessDll)


    /**
     * Translates the frame generation shaders out of the installed Lossless Scaling library
     * and writes them to the SPIR-V cache. Slow, so call it off the main thread.
     *
     * @return The result code, matching the losslessDllResults array.
     */
    fun prepareLosslessDll(): Int = backendCall(Backend.stub::NativeLibrary_prepareLosslessDll)


    /**
     * Deletes the installed Lossless Scaling library.
     *
     * @return Whether the library is gone after the call.
     */
    fun removeLosslessDll(): Boolean = backendCall(Backend.stub::NativeLibrary_removeLosslessDll)


    /**
     * Checks the PatchManager for any addons that are available
     *
     * @param path Path to game file. Can be a [Uri].
     * @param programId String representation of a game's program ID
     * @return Array of available patches
     */
    fun getPatchesForFile(path: String, programId: String): Array<Patch> {
        val raw = backendCall(Backend.stub::NativeLibrary_getPatchesForFile, path, programId)
        return Array(raw.size) { index ->
            val entry = raw[index]
            Patch(
                entry.enabled,
                entry.name,
                entry.version,
                entry.type.number,
                entry.programId.toString(),
                entry.titleId.toString(),
                entry.numericVersion,
                entry.source
            )
        }
    }


    /**
     * Removes an update for a given [programId]
     * @param programId String representation of a game's program ID
     */
    fun removeUpdate(programId: String) {
        backendCall(Backend.stub::NativeLibrary_removeUpdate, programId)
    }


    /**
     * Removes all DLC for a  [programId]
     * @param programId String representation of a game's program ID
     */
    fun removeDLC(programId: String) {
        backendCall(Backend.stub::NativeLibrary_removeDLC, programId)
    }


    /**
     * Removes a mod installed for a given [programId]
     * @param programId String representation of a game's program ID
     * @param name The name of a mod as given by [getPatchesForFile]. This corresponds with the name
     * of the mod's directory in a game's load folder.
     */
    fun removeMod(programId: String, name: String) {
        backendCall(Backend.stub::NativeLibrary_removeMod, programId, name)
    }


    /**
     * Verifies all installed content
     * @param callback UI callback for verification progress. Return true in the callback to cancel.
     * @return Array of content that failed verification. Successful if empty.
     */
    fun verifyInstalledContents(
        callback: (max: Long, progress: Long) -> Boolean
    ): Array<String> {
        progressCallback = WeakReference(callback)
        return backendCall(Backend.stub::NativeLibrary_verifyInstalledContents)
    }

    /**
     * Verifies the contents of a game
     * @param path String path to a game
     * @param callback UI callback for verification progress. Return true in the callback to cancel.
     * @return Int that is meant to be converted to a [GameVerificationResult]
     */
    fun verifyGameContents(
        path: String,
        callback: (max: Long, progress: Long) -> Boolean
    ): Int {
        progressCallback = WeakReference(callback)
        return backendCall(Backend.stub::NativeLibrary_verifyGameContents, path)
    }

    /**
     * Gets the save location for a specific game
     *
     * @param programId String representation of a game's program ID
     * @return Save data path that may not exist yet
     */
    fun getSavePath(programId: String): String = backendCall(Backend.stub::NativeLibrary_getSavePath, programId)


    /**
     * Gets the root save directory for the default profile as either
     * /user/save/account/<user id raw string> or /user/save/000...000/<user id>
     *
     * @param future If true, returns the /user/save/account/... directory
     * @return Save data path that may not exist yet
     */
    fun getDefaultProfileSaveDataRoot(future: Boolean): String = backendCall(Backend.stub::NativeLibrary_getDefaultProfileSaveDataRoot, future)


    /**
     * Adds a file to the manual filesystem provider in our EmulationSession instance
     * @param path Path to the file we're adding. Can be a string representation of a [Uri] or
     * a normal path
     */
    fun addFileToFilesystemProvider(path: String) {
        backendCall(Backend.stub::NativeLibrary_addFileToFilesystemProvider, path)
    }


    /**
     * Adds a game-folder file to the manual filesystem provider, respecting the internal gate for
     * game-folder external-content mounting.
     */
    fun addGameFolderFileToFilesystemProvider(path: String) {
        backendCall(Backend.stub::NativeLibrary_addGameFolderFileToFilesystemProvider, path)
    }


    /**
     * Clears all files added to the manual filesystem provider in our EmulationSession instance
     */
    fun clearFilesystemProvider() {
        backendCall(Backend.stub::NativeLibrary_clearFilesystemProvider)
    }


    /**
     * Gets the current virtual amiibo state reported by the core.
     *
     * @return Native enum value for the current amiibo state.
     */
    fun getVirtualAmiiboState(): Int = backendCall(Backend.stub::NativeLibrary_getVirtualAmiiboState)


    /**
     * Loads amiibo data into the currently running emulation session.
     *
     * @param data Raw amiibo file contents.
     * @return Native enum value representing the load result.
     */
    fun loadAmiibo(data: ByteArray): Int = backendCall(Backend.stub::NativeLibrary_loadAmiibo, data)


    /**
     * Checks if all necessary keys are present for decryption
     */
    fun areKeysPresent(): Boolean = backendCall(Backend.stub::NativeLibrary_areKeysPresent)


    /**
     * Updates the device power state to global variables
     */
    fun updatePowerState(percentage: Int, isCharging: Boolean, hasBattery: Boolean) {
        backendCall(Backend.stub::NativeLibrary_updatePowerState, percentage, isCharging, hasBattery)
    }


    /**
     * Profile manager native calls
     */
    fun getAllUsers(): Array<String>? = backendCall(Backend.stub::NativeLibrary_getAllUsers)

    fun getUserUsername(uuid: String): String? = backendCall(Backend.stub::NativeLibrary_getUserUsername, uuid)

    fun canCreateUser(): Boolean = backendCall(Backend.stub::NativeLibrary_canCreateUser)

    fun createUser(uuid: String, username: String): Boolean = backendCall(Backend.stub::NativeLibrary_createUser, uuid, username)

    fun updateUserUsername(uuid: String, username: String): Boolean = backendCall(Backend.stub::NativeLibrary_updateUserUsername, uuid, username)

    fun removeUser(uuid: String): Boolean = backendCall(Backend.stub::NativeLibrary_removeUser, uuid)

    fun getCurrentUser(): String? = backendCall(Backend.stub::NativeLibrary_getCurrentUser)

    fun setCurrentUser(uuid: String): Boolean = backendCall(Backend.stub::NativeLibrary_setCurrentUser, uuid)

    fun getUserImagePath(uuid: String): String? = backendCall(Backend.stub::NativeLibrary_getUserImagePath, uuid)

    fun saveUserImage(uuid: String, imagePath: String): Boolean = backendCall(Backend.stub::NativeLibrary_saveUserImage, uuid, imagePath)

    fun reloadProfiles() {
        backendCall(Backend.stub::NativeLibrary_reloadProfiles)
    }

    fun getFirmwareAvatarCount(): Int = backendCall(Backend.stub::NativeLibrary_getFirmwareAvatarCount)

    fun getFirmwareAvatarImage(index: Int): ByteArray? = backendCall(Backend.stub::NativeLibrary_getFirmwareAvatarImage, index)

    fun getDefaultAccountBackupJpeg(): ByteArray = backendCall(Backend.stub::NativeLibrary_getDefaultAccountBackupJpeg)

}
