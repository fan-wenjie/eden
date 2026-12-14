# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(preload SHARED preload.cpp)

target_link_libraries(preload PRIVATE log)
