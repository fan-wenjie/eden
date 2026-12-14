// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Installs a best-effort native crash logger for the current process. The
// handler writes the signal, fault address and a raw backtrace to logcat under
// the EDEN-CRASH tag, then re-raises the signal so debuggerd still produces a
// normal tombstone.
void InstallCrashHandler();
