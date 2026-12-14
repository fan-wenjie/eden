// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu

import android.os.HandlerThread
import android.os.MessageQueue.OnFileDescriptorEventListener
import android.os.ParcelFileDescriptor
import android.os.RemoteException
import android.system.Os
import android.util.Log
import org.yuzu.yuzu_emu.utils.InputHandler
import java.io.FileDescriptor
import java.nio.ByteBuffer
import java.nio.ByteOrder

object Backend : HandlerThread("Backend"), OnFileDescriptorEventListener {

    lateinit var stub: BackendApi private set

    private val threadGroup = ThreadGroup("Backend")

    private val frontend = Frontend()

    private val dispatcher = FrontendDispatcher(frontend)

    private val messageFd = ThreadLocal<ParcelFileDescriptor>()

    private lateinit var fileDescriptorFd: ParcelFileDescriptor

    private lateinit var vibratorFd: ParcelFileDescriptor

    private lateinit var presentFd: ParcelFileDescriptor

    private var presentStarted = false

    /**
     * Write end of the frontend -> backend motion pipe. The native sensor
     * thread writes fixed-size samples into it and the backend feeds them to
     * the virtual gamepad, so motion does not go through IPC calls.
     */
    var motionFd: ParcelFileDescriptor? = null
        private set

    private val vibrationPayloadSize = 12

    fun sendFileDescriptor(fd: ParcelFileDescriptor) {
        nativeSendFileDescriptor(fileDescriptorFd.fd, fd.fd)
    }

    override fun onFileDescriptorEvents(fd: FileDescriptor, events: Int): Int {
        try {
            when (fd) {
                fileDescriptorFd.fileDescriptor -> {
                    val nativeFd = nativeRecvFileDescriptor(fileDescriptorFd.fd)
                    if (nativeFd < 0) {
                        YuzuApplication.application.exit()
                        return -1
                    }
                    val newFd = ParcelFileDescriptor.fromFd(nativeFd)
                    Thread(threadGroup) {
                        this.messageFd.set(newFd)
                        try {
                            serveCalls(newFd.fd)
                        } catch (e: RemoteException) {
                            e.printStackTrace()
                        }
                    }.start()
                }

                vibratorFd.fileDescriptor -> {
                    val buffer = ByteArray(vibrationPayloadSize)
                    var offset = 0
                    while (offset < buffer.size) {
                        val count = Os.read(
                            vibratorFd.fileDescriptor,
                            buffer,
                            offset,
                            buffer.size - offset
                        )
                        if (count <= 0) {
                            break
                        }
                        offset += count
                    }
                    if (offset == buffer.size) {
                        handleVibration(buffer)
                    }
                }
            }
        } catch (e: Exception) {
            e.printStackTrace()
        } finally {
            looper.queue.addOnFileDescriptorEventListener(fd, events, this)
        }
        return 0
    }

    private fun handleVibration(buffer: ByteArray) {
        val payload = ByteBuffer.wrap(buffer).order(ByteOrder.LITTLE_ENDIAN)
        val port = payload.getShort(0).toInt() and 0xFFFF
        val lowAmplitude = payload.getShort(2).toInt() and 0xFF
        val highAmplitude = payload.getShort(4).toInt() and 0xFF
        val duration = payload.getShort(10).toInt() and 0xFFFF
        val amplitude = maxOf(lowAmplitude, highAmplitude)

        if (duration == 0 || amplitude == 0) {
            return
        }

        val controller = InputHandler.androidControllers.values.firstOrNull {
            it.getPort() == port
        }
        if (controller != null && controller.getSupportsVibration()) {
            controller.vibrate(amplitude / 255.0f)
        } else {
            YuzuApplication.application.vibrate(
                duration.coerceIn(1, 1000).toLong(),
                amplitude.coerceIn(1, 255)
            )
        }
    }

    override fun onLooperPrepared() {
        val events = OnFileDescriptorEventListener.EVENT_INPUT
        val queue = this.looper.queue
        queue.addOnFileDescriptorEventListener(fileDescriptorFd.fileDescriptor, events, this)
        queue.addOnFileDescriptorEventListener(vibratorFd.fileDescriptor, events, this)
    }

    // Accepts calls from the backend on one of its per-thread sockets and
    // answers them with the frontend dispatcher.
    @kotlin.Throws(RemoteException::class)
    private fun serveCalls(fd: Int) {
        while (true) {
            val header = IntArray(2)
            val payload = nativeRecvMessage(fd, header)
            val code = header[0]
            if (code < 0) return
            if (code == 0) throw RemoteException("Backend disconnected")
            nativeSendMessage(fd, -code, dispatcher.dispatch(code, payload ?: ByteArray(0)))
        }
    }

    // Issues one backend call and blocks until its reply arrives. Calls from
    // the backend that arrive while waiting are served inline.
    @kotlin.Throws(RemoteException::class)
    fun transact(method: Int, request: ByteArray): ByteArray {
        val fd = messageFd.get()?.fd ?: let {
            val ret = arrayOf(ByteArray(0))
            NativeLibrary.postToMainLooper {
                ret[0] = transact(method, request)
            }
            return ret[0]
        }
        nativeSendMessage(fd, method, request)
        while (true) {
            val header = IntArray(2)
            val payload = nativeRecvMessage(fd, header)
            val code = header[0]
            if (code < 0) {
                if (code == -method) {
                    return payload ?: ByteArray(0)
                }
                throw RemoteException("Unexpected reply code $code")
            }
            if (code == 0) throw RemoteException("Backend disconnected")
            nativeSendMessage(fd, -code, dispatcher.dispatch(code, payload ?: ByteArray(0)))
        }
    }

    fun initialize(fd: ParcelFileDescriptor): Backend {
        this.fileDescriptorFd = fd
        // The backend hands its descriptors over in this exact order:
        // vibrator, present, motion.
        this.vibratorFd = ParcelFileDescriptor.fromFd(nativeRecvFileDescriptor(fd.fd))
        this.presentFd = ParcelFileDescriptor.fromFd(nativeRecvFileDescriptor(fd.fd))
        this.motionFd = ParcelFileDescriptor.fromFd(nativeRecvFileDescriptor(fd.fd))
        Log.i(
            "EdenFront",
            "backend fds: vibrator=${vibratorFd.fd} present=${presentFd.fd} motion=${motionFd?.fd}"
        )
        this.stub = BackendApi { method, request -> transact(method, request) }
        return this
    }

    /**
     * Frontend-initiated backend initialization. The backend sets up its
     * present socket first and then calls back [startPresent], so the
     * frontend's Vulkan present threads never race the backend's
     * PresentBackend::Start().
     */
    fun initializePresent() {
        if (!::stub.isInitialized) {
            return
        }
        stub.NativeLibrary_initializePresent()
    }

    /** Called only from the backend's NativeLibrary_startPresent callback. */
    @Synchronized
    fun startPresent() {
        if (presentStarted || !::presentFd.isInitialized) {
            return
        }
        presentStarted = true
        Log.i("EdenFront", "backend requested frontend present threads")
        nativeStartPresent(presentFd.fd)
    }

    fun handleException(e: Exception) {
        e.printStackTrace()
        NativeLibrary.stopMainLooper(-1)
        YuzuApplication.application.exit()
    }
}
