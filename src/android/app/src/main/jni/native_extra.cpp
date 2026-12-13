// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Binder methods that eden's Kotlin surface exposes but suyu's IPC patch never
// had. Each one is implemented against the eden core API that the original
// `Java_...` functions used, so no JNIEnv is needed in the backend process.

#include <array>
#include <string>
#include <vector>

#include "binder.h"
#include "common/logging.h"
#include "common/thread.h"
#include "core/core.h"
#include "native.h"

void Binder::NativeLibrary_getRuntimeCheats(std::vector<uint8_t>* ret) {    // The Kotlin side receives an opaque payload here; it is a UTF-8 JSON array
    // describing the runtime cheats, which the frontend shim decodes back into
    // NativeLibrary.RuntimeCheat objects.
    const auto cheats = EmulationSession::GetInstance().System().GetRuntimeCheats();

    std::string json = "[";
    bool first = true;
    for (const auto& cheat : cheats) {
        if (!first) {
            json += ',';
        }
        first = false;

        std::string name;
        for (const char c : cheat.name) {
            if (c == '"' || c == '\\') {
                name += '\\';
            }
            name += c;
        }

        json += R"({"id":)" + std::to_string(cheat.id) + R"(,"name":")" + name +
                R"(","enabled":)" + (cheat.enabled ? "true" : "false") +
                R"(,"isMaster":)" + (cheat.is_master ? "true" : "false") +
                R"(,"type":)" + std::to_string(static_cast<int>(cheat.type)) +
                R"(,"parentId":)" + std::to_string(cheat.parent_id) + "}";
    }
    json += "]";

    *ret = std::vector<uint8_t>(json.begin(), json.end());
    return;
}

void Binder::NativeConfig_setUnsignedShort(const std::string& key, int32_t value) {
    NativeConfig_setShort(key, static_cast<char16_t>(static_cast<u16>(value)));
    return;
}

void Binder::NativeLibrary_setRuntimeCheatEnabled(int32_t id, bool enabled, bool* ret) {
    *ret = EmulationSession::GetInstance().System().SetCheatEnabled(static_cast<u32>(id), enabled);
    return;
}

void Binder::NativeLibrary_refreshThreadPolicies() {
    Common::RefreshThreadPolicies();
    return;
}

void Binder::NativeLibrary_supportsFrameGeneration(bool* ret) {
    *ret = false;
    return;
}

void Binder::NativeLibrary_getLosslessDllPath(std::string* ret) {
    *ret = "";
    return;
}

void Binder::NativeLibrary_prepareLosslessDll(int32_t* ret) {
    // Frame generation is unavailable in the Android backend build.
    *ret = 0;
    return;
}

void Binder::NativeLibrary_validateLosslessDll(int32_t* ret) {
    *ret = 0;
    return;
}

void Binder::NativeLibrary_removeLosslessDll(bool* ret) {
    *ret = false;
    return;
}

void Binder::NativeConfig_getUnsignedShort(const std::string& key, bool needsGlobal, int32_t* ret) {
    // getSetting<u16> lives in native_config.cpp's translation unit; the public
    // u16 getter there is NativeConfig_getShort, so reuse its semantics.
    char16_t short_value = 0;
    NativeConfig_getShort(key, needsGlobal, &short_value);
    if (short_value == static_cast<char16_t>(-1)) {
        *ret = -1;
        return;
    }
    *ret = static_cast<int32_t>(short_value);
    return;
}

// --- Post processing (Reshade) -------------------------------------------
// ENABLE_RESHADE is off for the Android backend, so every entry point degrades
// to the "no chain / no preset" answer the frontend expects.

void Binder::NativePostProcessing_getCatalogJson(std::string* ret) {
    *ret = "[]";
    return;
}

void Binder::NativePostProcessing_getChainJson(std::string* ret) {
    *ret = "[]";
    return;
}

void Binder::NativePostProcessing_append(const std::string&, const std::string&) {}
void Binder::NativePostProcessing_replace(int32_t, const std::string&, const std::string&) {}
void Binder::NativePostProcessing_remove(int32_t) {}
void Binder::NativePostProcessing_move(int32_t, int32_t) {}
void Binder::NativePostProcessing_resetValues(int32_t) {}

void Binder::NativePostProcessing_getValue(int32_t, const std::string&, int32_t, float* ret) {
    *ret = 0.0f;
    return;
}

void Binder::NativePostProcessing_hasValue(int32_t, const std::string&, bool* ret) {
    *ret = false;
    return;
}

void Binder::NativePostProcessing_setValue(int32_t, const std::string&, int32_t, float) {}
void Binder::NativePostProcessing_store() {}
void Binder::NativePostProcessing_reload() {}
void Binder::NativePostProcessing_clearChain() {}

void Binder::NativePostProcessing_getShaderDirectory(std::string* ret) {
    *ret = "";
    return;
}

void Binder::NativePostProcessing_getPresetsJson(std::string* ret) {
    *ret = "[]";
    return;
}

void Binder::NativePostProcessing_getActivePreset(std::string* ret) {
    *ret = "";
    return;
}

void Binder::NativePostProcessing_isPresetModified(bool* ret) {
    *ret = false;
    return;
}

void Binder::NativePostProcessing_applyPreset(const std::string&, bool* ret) {
    *ret = false;
    return;
}

void Binder::NativePostProcessing_savePreset(const std::string&, const std::string&, bool* ret) {
    *ret = false;
    return;
}

void Binder::NativePostProcessing_deletePreset(const std::string&, bool* ret) {
    *ret = false;
    return;
}

void Binder::NativePostProcessing_clearPreset() {}

void Binder::NativePostProcessing_isEnabled(bool* ret) {
    *ret = false;
    return;
}

void Binder::NativePostProcessing_setEnabled(bool) {}
