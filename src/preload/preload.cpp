// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// Reserves the whole guest address space at a fixed, identity-mapped location.
// This library is injected into the backend process with LD_PRELOAD, so its
// constructor runs before main() and before any other allocation can claim the
// low address range; the backend's main() then takes over its exports. Switch
// titles require exclusive use of the 2^38 (NCE) / 2^39 address space, which
// cannot be guaranteed with a dynamically chosen mmap base.

#include <sys/mman.h>

#include <android/log.h>
#include <cerrno>
#include <cstring>

#define HUGE_PAGE_SIZE 0x200000 // 2MiB Page Size
#define PAGE_SIZE 0x1000

#ifdef HAS_NCE
#define VIRTUAL_RESERVE_SIZE (1ULL << 38)
#else
#define VIRTUAL_RESERVE_SIZE (1ULL << 39)
#endif

__attribute__((visibility("default"))) void*  virtual_base = MAP_FAILED;
__attribute__((visibility("default"))) size_t virtual_last = VIRTUAL_RESERVE_SIZE;

static __attribute__((constructor, visibility("hidden"))) void preload() {
    int last_error = 0;
    for (uintptr_t i = PAGE_SIZE; i <= HUGE_PAGE_SIZE && MAP_FAILED == virtual_base; i <<= 1) {
        virtual_base = mmap((void*)i, virtual_last - i, PROT_NONE,
                            MAP_NORESERVE | MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANON, -1, 0);
        if (MAP_FAILED == virtual_base) {
            last_error = errno;
        }
    }

    if (MAP_FAILED == virtual_base) {
        __android_log_print(ANDROID_LOG_ERROR, "EdenPreload",
                            "failed to reserve %zu bytes at low addresses: %s",
                            (size_t)virtual_last, strerror(last_error));
    } else {
        __android_log_print(ANDROID_LOG_INFO, "EdenPreload", "identity arena reserved at %p",
                            virtual_base);
    }
}
