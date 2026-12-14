// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "crash_handler.h"

#include <android/log.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {

constexpr char kLogTag[] = "EDEN-CRASH";
constexpr int kMaxFrames = 64;
constexpr size_t kAltStackSize = 128 * 1024;

void* g_alt_stack = nullptr;

const char* SignalName(int signal) {
    switch (signal) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGABRT:
        return "SIGABRT";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    default:
        return "UNKNOWN";
    }
}

void WriteLog(const char* text) {
    __android_log_write(ANDROID_LOG_FATAL, kLogTag, text);
    // stderr is normally discarded by the Android runtime, but keeping it makes
    // the same trace visible when the backend is started from a shell.
    (void)write(STDERR_FILENO, text, std::strlen(text));
}

void CrashHandler(int sig, siginfo_t* info, [[maybe_unused]] void* context) {
    char line[512];
    const int tid = static_cast<int>(syscall(__NR_gettid));
    const void* fault = info != nullptr ? info->si_addr : nullptr;
    const int code = info != nullptr ? info->si_code : 0;

    std::snprintf(line, sizeof(line),
                  "\n*** EDEN NATIVE CRASH *** signal=%d (%s) code=%d fault=%p tid=%d\n", sig,
                  SignalName(sig), code, fault, tid);
    WriteLog(line);

    void* frames[kMaxFrames];
    const int frame_count = backtrace(frames, kMaxFrames);
    for (int i = 0; i < frame_count; ++i) {
        Dl_info dl_info{};
        const char* symbol = "?";
        std::uintptr_t offset = 0;

        if (dladdr(frames[i], &dl_info) != 0) {
            const auto address = reinterpret_cast<std::uintptr_t>(frames[i]);
            const auto load_base = reinterpret_cast<std::uintptr_t>(dl_info.dli_fbase);
            if (dl_info.dli_sname != nullptr) {
                symbol = dl_info.dli_sname;
                offset = address - reinterpret_cast<std::uintptr_t>(dl_info.dli_saddr);
            } else if (dl_info.dli_fname != nullptr) {
                // Report the offset from the module load base so the frame can be resolved
                // against the unstripped library with a symbolizer.
                symbol = dl_info.dli_fname;
                if (load_base != 0) {
                    offset = address - load_base;
                }
            }
        }

        std::snprintf(line, sizeof(line), "#%02d pc %016llx %s+0x%llx\n", i,
                      static_cast<unsigned long long>(
                          reinterpret_cast<std::uintptr_t>(frames[i])),
                      symbol, static_cast<unsigned long long>(offset));
        WriteLog(line);
    }

    // Reset the disposition and return. The pending signal is delivered with
    // the default action after this handler returns, which lets debuggerd
    // collect the usual tombstone and symbolized backtrace.
    signal(sig, SIG_DFL);
    raise(sig);
}

} // namespace

void InstallCrashHandler() {
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;

    stack_t alt_stack{};
    g_alt_stack = mmap(nullptr, kAltStackSize, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_alt_stack != MAP_FAILED) {
        alt_stack.ss_sp = g_alt_stack;
        alt_stack.ss_size = kAltStackSize;
        sigaltstack(&alt_stack, nullptr);
    } else {
        g_alt_stack = nullptr;
    }

    struct sigaction action{};
    action.sa_sigaction = CrashHandler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);

    for (const int signal : {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE}) {
        sigaction(signal, &action, nullptr);
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "native crash handler installed: pid=%d", getpid());
}
