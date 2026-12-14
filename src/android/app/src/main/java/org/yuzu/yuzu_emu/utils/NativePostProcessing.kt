// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import org.yuzu.yuzu_emu.Backend
import org.yuzu.yuzu_emu.backendCall

import org.json.JSONArray
import org.json.JSONObject

object NativePostProcessing {
    const val KIND_BOOL = 0
    const val KIND_INT = 1
    const val KIND_FLOAT = 2

    const val UI_HIDDEN = 0
    const val UI_SLIDER = 1
    const val UI_DRAG = 2
    const val UI_COMBO = 3
    const val UI_RADIO = 4
    const val UI_CHECKBOX = 5
    const val UI_COLOR = 6
    const val UI_INPUT_BOX = 7

    fun getCatalogJson() =
        backendCall(Backend.stub::NativePostProcessing_getCatalogJson)

    fun getChainJson() =
        backendCall(Backend.stub::NativePostProcessing_getChainJson)

    fun append(file: String, technique: String) =
        backendCall(Backend.stub::NativePostProcessing_append, file, technique)

    fun replace(index: Int, file: String, technique: String) =
        backendCall(Backend.stub::NativePostProcessing_replace, index, file, technique)

    fun remove(index: Int) =
        backendCall(Backend.stub::NativePostProcessing_remove, index)

    fun move(index: Int, delta: Int) =
        backendCall(Backend.stub::NativePostProcessing_move, index, delta)

    fun resetValues(index: Int) =
        backendCall(Backend.stub::NativePostProcessing_resetValues, index)

    fun getValue(index: Int, uniform: String, component: Int) =
        backendCall(Backend.stub::NativePostProcessing_getValue, index, uniform, component)

    fun hasValue(index: Int, uniform: String) =
        backendCall(Backend.stub::NativePostProcessing_hasValue, index, uniform)

    fun setValue(index: Int, uniform: String, component: Int, value: Float) =
        backendCall(
            Backend.stub::NativePostProcessing_setValue,
            index,
            uniform,
            component,
            value
        )


    fun store() =
        backendCall(Backend.stub::NativePostProcessing_store)

    fun reload() =
        backendCall(Backend.stub::NativePostProcessing_reload)

    fun clearChain() =
        backendCall(Backend.stub::NativePostProcessing_clearChain)

    fun getPresetsJson() =
        backendCall(Backend.stub::NativePostProcessing_getPresetsJson)

    fun getActivePreset() =
        backendCall(Backend.stub::NativePostProcessing_getActivePreset)

    fun isPresetModified() =
        backendCall(Backend.stub::NativePostProcessing_isPresetModified)

    fun applyPreset(name: String) =
        backendCall(Backend.stub::NativePostProcessing_applyPreset, name)

    fun savePreset(name: String, description: String) =
        backendCall(Backend.stub::NativePostProcessing_savePreset, name, description)

    fun deletePreset(name: String) =
        backendCall(Backend.stub::NativePostProcessing_deletePreset, name)

    fun clearPreset() =
        backendCall(Backend.stub::NativePostProcessing_clearPreset)

    fun isEnabled() =
        backendCall(Backend.stub::NativePostProcessing_isEnabled)

    fun setEnabled(enabled: Boolean) =
        backendCall(Backend.stub::NativePostProcessing_setEnabled, enabled)


    fun persist() {
        val perGame = NativeConfig.isPerGameConfigLoaded()
        store()
        if (perGame) {
            NativeConfig.savePerGameConfig()
        } else {
            NativeConfig.saveGlobalConfig()
        }
    }


    fun getShaderDirectory() =
        backendCall(Backend.stub::NativePostProcessing_getShaderDirectory)


    data class Uniform(
        val name: String,
        val label: String,
        val tooltip: String,
        val category: String,
        val kind: Int,
        val uiType: Int,
        val components: Int,
        val min: Float,
        val max: Float,
        val step: Float,
        val items: List<String>,
        val defaults: List<Float>
    ) {
        val steps: Int
            get() {
                val span = max - min
                if (step <= 0f) {
                    return 1
                }
                val count = Math.round(span / step)
                if (count < 1) {
                    return 1
                }
                return count
            }

        fun describe(position: Int): String {
            val value = min + position * step
            if (kind == NativePostProcessing.KIND_FLOAT) {
                return String.format("%.3f", value)
            }
            return Math.round(value).toString()
        }

        fun defaultAt(component: Int): Float {
            if (component < defaults.size) {
                return defaults[component]
            }
            return 0f
        }
    }

    data class Effect(
        val file: String,
        val name: String,
        val label: String,
        val description: String,
        val error: String,
        val techniques: List<String>,
        val uniforms: List<Uniform>
    ) {
        val valid: Boolean
            get() = error.isEmpty() && techniques.isNotEmpty()
    }

    data class ChainEntry(val file: String, val technique: String)

    data class Preset(
        val name: String,
        val description: String,
        val bundled: Boolean
    )

    fun presets(): List<Preset> {
        val out = mutableListOf<Preset>()
        val array = JSONArray(getPresetsJson())
        for (i in 0 until array.length()) {
            val obj = array.getJSONObject(i)
            out.add(
                Preset(
                    name = obj.optString("name"),
                    description = obj.optString("description"),
                    bundled = obj.optBoolean("bundled")
                )
            )
        }
        return out
    }

    fun catalog(): List<Effect> {
        val out = mutableListOf<Effect>()
        val array = JSONArray(getCatalogJson())
        for (i in 0 until array.length()) {
            val obj = array.getJSONObject(i)
            out.add(
                Effect(
                    file = obj.optString("file"),
                    name = obj.optString("name"),
                    label = obj.optString("label"),
                    description = obj.optString("description"),
                    error = obj.optString("error"),
                    techniques = obj.optJSONArray("techniques").toStringList(),
                    uniforms = obj.optJSONArray("uniforms").toUniformList()
                )
            )
        }
        return out
    }

    fun chain(): List<ChainEntry> {
        val out = mutableListOf<ChainEntry>()
        val array = JSONArray(getChainJson())
        for (i in 0 until array.length()) {
            val obj = array.getJSONObject(i)
            out.add(ChainEntry(obj.optString("file"), obj.optString("technique")))
        }
        return out
    }

    fun findEffect(file: String): Effect? = catalog().firstOrNull { it.file == file }

    private fun JSONArray?.toStringList(): List<String> {
        if (this == null) {
            return emptyList()
        }
        val out = mutableListOf<String>()
        for (i in 0 until length()) {
            out.add(optString(i))
        }
        return out
    }

    private fun JSONArray?.toFloatList(): List<Float> {
        if (this == null) {
            return emptyList()
        }
        val out = mutableListOf<Float>()
        for (i in 0 until length()) {
            out.add(optDouble(i, 0.0).toFloat())
        }
        return out
    }

    private fun JSONArray?.toUniformList(): List<Uniform> {
        if (this == null) {
            return emptyList()
        }
        val out = mutableListOf<Uniform>()
        for (i in 0 until length()) {
            val obj: JSONObject = optJSONObject(i) ?: continue
            out.add(
                Uniform(
                    name = obj.optString("name"),
                    label = obj.optString("label"),
                    tooltip = obj.optString("tooltip"),
                    category = obj.optString("category"),
                    kind = obj.optInt("kind", KIND_FLOAT),
                    components = obj.optInt("components", 1),
                    uiType = obj.optInt("ui_type", UI_HIDDEN),
                    min = obj.optDouble("ui_min", 0.0).toFloat(),
                    max = obj.optDouble("ui_max", 1.0).toFloat(),
                    step = obj.optDouble("ui_step", 0.01).toFloat(),
                    items = obj.optJSONArray("items").toStringList(),
                    defaults = obj.optJSONArray("default_value").toFloatList()
                )
            )
        }
        return out
    }
}
