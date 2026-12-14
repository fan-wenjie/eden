// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu

import android.os.RemoteException

// Runs a backend call and funnels a broken IPC connection through the same
// fatal path as the rest of the frontend. Backend.handleException() exits the
// process, so the rethrow only exists to satisfy the compiler.
inline fun <R> backendCall(call: () -> R): R =
    try {
        call()
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }

inline fun <A, R> backendCall(call: (A) -> R, a: A): R =
    try {
        call(a)
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }

inline fun <A, B, R> backendCall(call: (A, B) -> R, a: A, b: B): R =
    try {
        call(a, b)
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }

inline fun <A, B, C, R> backendCall(call: (A, B, C) -> R, a: A, b: B, c: C): R =
    try {
        call(a, b, c)
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }

inline fun <A, B, C, D, R> backendCall(call: (A, B, C, D) -> R, a: A, b: B, c: C, d: D): R =
    try {
        call(a, b, c, d)
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }

inline fun <A, B, C, D, E, R> backendCall(
    call: (A, B, C, D, E) -> R,
    a: A,
    b: B,
    c: C,
    d: D,
    e: E
): R =
    try {
        call(a, b, c, d, e)
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }

inline fun <A, B, C, D, E, F, R> backendCall(
    call: (A, B, C, D, E, F) -> R,
    a: A,
    b: B,
    c: C,
    d: D,
    e: E,
    f: F
): R =
    try {
        call(a, b, c, d, e, f)
    } catch (e: RemoteException) {
        Backend.handleException(e)
        throw e
    }
