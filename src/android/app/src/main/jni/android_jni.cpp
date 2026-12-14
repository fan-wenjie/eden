// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <jni.h>
#include <fcntl.h>
#include <unistd.h>
#include <csignal>
#include <cstdlib>
#include "android_protocol.h"
#include "crash_handler.h"
#include "present/front_present.h"
#include "sensor_input.h"

namespace jni {

    static std::string ToString(JNIEnv *env, jstring value) {
        if (value == nullptr) {
            return {};
        }
        const char *chars = env->GetStringUTFChars(value, nullptr);
        std::string result = chars != nullptr ? chars : "";
        if (chars != nullptr) {
            env->ReleaseStringUTFChars(value, chars);
        }
        return result;
    }

    static jint JNICALL recvFileDescriptor(JNIEnv *env, jclass clazz, jint fd) {
        return ::recvFileDescriptor(fd);
    }

    static void JNICALL sendFileDescriptor(JNIEnv *env, jclass clazz, jint fd, jint value) {
        return ::sendFileDescriptor(fd, value);
    }

    static jbyteArray JNICALL recvMessage(JNIEnv *env, jclass clazz, jint fd,
                                          jintArray header) {
        std::string payload;
        const int32_t code = RecvMessage(fd, &payload);
        const jint values[2] = {code, static_cast<jint>(payload.size())};
        env->SetIntArrayRegion(header, 0, 2, values);
        if (payload.empty()) {
            return nullptr;
        }
        jbyteArray array = env->NewByteArray(static_cast<jsize>(payload.size()));
        env->SetByteArrayRegion(array, 0, static_cast<jsize>(payload.size()),
                                reinterpret_cast<const jbyte*>(payload.data()));
        return array;
    }

    static void JNICALL startPresent(JNIEnv *env, jclass clazz, jint fd) {
        Vulkan::FrontPresent::Start(fd);
    }

    static void JNICALL presentSurfaceChanged(JNIEnv *env, jclass clazz, jobject surface,
                                              jint width, jint height) {
        Vulkan::FrontPresent::SetSurface(env, surface, static_cast<uint32_t>(width),
                                         static_cast<uint32_t>(height));
    }

    static void JNICALL presentSurfaceDestroyed(JNIEnv *env, jclass clazz) {
        Vulkan::FrontPresent::ClearSurface();
    }

    static void JNICALL sendMessage(JNIEnv *env, jclass clazz, jint fd, jint num,
                                    jbyteArray payload) {
        std::string data;
        if (payload != nullptr) {
            const jsize length = env->GetArrayLength(payload);
            data.resize(static_cast<size_t>(length));
            env->GetByteArrayRegion(payload, 0, length,
                                    reinterpret_cast<jbyte*>(data.data()));
        }
        SendMessage(fd, num, data);
    }

    // Starts sampling the device gyroscope/accelerometer in this process and
    // forwarding the samples to the backend over the motion pipe. The Kotlin
    // side only supplies the metadata that the NDK sensor API does not expose.
    static void JNICALL startMotion(JNIEnv *env, jclass clazz, jint fd, jstring package_name,
                                    jfloat gyro_max_range, jlong gyro_max_delay_us,
                                    jfloat accel_max_range, jlong accel_max_delay_us) {
        Eden::Android::SensorInput::Config config{
            .gyro_max_range = static_cast<float>(gyro_max_range),
            .gyro_max_delay_us = static_cast<std::int64_t>(gyro_max_delay_us),
            .accel_max_range = static_cast<float>(accel_max_range),
            .accel_max_delay_us = static_cast<std::int64_t>(accel_max_delay_us),
        };
        Eden::Android::SensorInput::Start(fd, ToString(env, package_name), config);
    }

    static void JNICALL stopMotion(JNIEnv *env, jclass clazz) {
        Eden::Android::SensorInput::Stop();
    }

    static void JNICALL setMotionOrientation(JNIEnv *env, jclass clazz, jint rotation) {
        Eden::Android::SensorInput::SetOrientation(rotation);
    }
}

static int createBackend() {
    static const char* key = "EDEN_BACKEND_ID";
    const char* str = getenv(key);
    if (!str || *str < '0' || *str > '9') return 0;
    int fd = 0, socket[2];
    while (*str >= '0' && *str <= '9')
        fd = fd * 10 - '0' + *str++;
    unsetenv(key);
    socketpair(AF_UNIX, SOCK_STREAM, 0, socket);
    if (jint pid = fork()) {
        dup2(socket[0], fd);
        close(socket[0]);
        close(socket[1]);
        return pid;
    }

    /* backend process */
    char *argv = nullptr;
    close(socket[0]);
    if (socket[1] != fileDescriptorFd) {
        dup2(socket[1], fileDescriptorFd);
        close(socket[1]);
    }
    for (int i = fileDescriptorFd + 1; i < socket[1] || i <= fd; ++i) {
        int flag = fcntl(fd, F_GETFL);
        if (!(flag & FD_CLOEXEC))
            fcntl(fd, F_SETFL, flag | FD_CLOEXEC);
    }
    return fexecve(fd, &argv, environ);
}

extern "C" jint JNI_OnLoad(JavaVM *jvm, void *reserved) {
    InstallCrashHandler();
    static const JNINativeMethod methods[] =
            {
                    {"nativeRecvFileDescriptor", "(I)I",                                 (void *) &jni::recvFileDescriptor},
                    {"nativeSendFileDescriptor", "(II)V",                                (void *) &jni::sendFileDescriptor},
                    {"nativeRecvMessage",        "(I[I)[B",                              (void *) &jni::recvMessage},
                    {"nativeSendMessage",        "(II[B)V",                              (void *) &jni::sendMessage},
                    {"nativeStartPresent",       "(I)V",                                 (void *) &jni::startPresent},
                    {"nativePresentSurfaceChanged", "(Landroid/view/Surface;II)V",          (void *) &jni::presentSurfaceChanged},
                    {"nativePresentSurfaceDestroyed", "()V",                             (void *) &jni::presentSurfaceDestroyed},
                    {"nativeStartMotion",        "(ILjava/lang/String;FJFJ)V",            (void *) &jni::startMotion},
                    {"nativeStopMotion",         "()V",                                  (void *) &jni::stopMotion},
                    {"nativeSetMotionOrientation", "(I)V",                               (void *) &jni::setMotionOrientation},
            };
    signal(SIGPIPE, SIG_IGN);
    if (!createBackend()) return JNI_ERR;
    JNIEnv *env;
    if (jvm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK)
        return JNI_ERR;
    jclass clazz = env->FindClass("org/yuzu/yuzu_emu/JniLibrary");
    if (env->RegisterNatives(clazz, methods, sizeof(methods) / sizeof(*methods)) < 0)
        return JNI_ERR;
    return JNI_VERSION_1_6;
}
