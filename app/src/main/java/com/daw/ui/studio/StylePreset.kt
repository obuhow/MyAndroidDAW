package com.daw.ui.studio

import org.json.JSONArray
import org.json.JSONObject

/**
 * Author style preset (Spec 014, schema v4).
 *
 * Stores the three smart-mixing subsystems (vocal dynamic EQ, synth unmasking
 * and smart reverb) as a single immutable value object. Parsing follows the
 * same `org.json` template as Spec 008 project persistence.
 */
data class StyleBand(
    val frequencyHz: Float = 1000f,
    val q: Float = 2f,
    val thresholdDb: Float = -18f,
    val ratio: Float = 3f,
    val attackMs: Float = 5f,
    val releaseMs: Float = 50f,
    val depthDb: Float = -6f,
    val isActive: Boolean = true,
)

data class StyleUnmaskBand(
    val frequencyHz: Float = 1000f,
    val q: Float = 3f,
    val thresholdDb: Float = -18f,
    val ratio: Float = 3f,
    val attackMs: Float = 5f,
    val releaseMs: Float = 50f,
    val maxReductionDb: Float = -6f,
    val isActive: Boolean = true,
)

data class StyleSmartReverb(
    val enabled: Boolean = true,
    val wetHpfFreqHz: Float = 500f,
    val wetLpfFreqHz: Float = 6000f,
    val preDelayMs: Float = 25f,
    val duckThresholdDb: Float = -20f,
    val duckRatio: Float = 3f,
    val duckAttackMs: Float = 5f,
    val duckReleaseMs: Float = 150f,
    val decayTime: Float = 1.8f,
    val damping: Float = 0.3f,
    val wetGainDb: Float = -12f,
    val dryGainDb: Float = 0f,
)

data class StylePreset(
    val schemaVersion: Int = 4,
    val presetName: String = "",
    val author: String = "",
    val description: String = "",
    val createdAt: String = "",
    val vocalDynamicEqEnabled: Boolean = true,
    val vocalDynamicEqBands: List<StyleBand> = emptyList(),
    val unmaskingEnabled: Boolean = true,
    val unmaskingMode: String = "sidechain_dynamic",
    val vocalFormants: List<Int> = emptyList(),
    val unmaskingBands: List<StyleUnmaskBand> = emptyList(),
    val smartReverb: StyleSmartReverb = StyleSmartReverb(),
) {
    fun processingLines(): List<String> {
        val lines = mutableListOf<String>()
        // Vocal
        if (vocalDynamicEqEnabled) {
            vocalDynamicEqBands.forEach { b ->
                lines.add("Вокал: ${b.frequencyHz.toInt()} Гц, до ${b.depthDb.toInt()} дБ")
            }
        } else {
            lines.add("Вокал: Dynamic EQ выкл.")
        }
        // Keys
        if (unmaskingEnabled) {
            if (unmaskingMode == "static_carve") {
                val freqs = unmaskingBands.map { it.frequencyHz.toInt() }.joinToString("/")
                val depth = unmaskingBands.firstOrNull()?.maxReductionDb ?: 0f
                lines.add("Клавиши: статические вырезы $freqs Гц, ${depth.toInt()} дБ")
            } else {
                val freqs = unmaskingBands.map { it.frequencyHz.toInt() }.joinToString("/")
                lines.add("Клавиши: sidechain от вокала $freqs Гц")
            }
            if (vocalFormants.isNotEmpty()) {
                lines.add("Форманты вокала: ${vocalFormants.joinToString(", ")} Гц")
            }
        } else {
            lines.add("Клавиши: unmasking выкл.")
        }
        // Reverb
        val sr = smartReverb
        if (sr.enabled) {
            lines.add("Реверб: SmartReverb, затухание ${"%.1f".format(sr.decayTime)} с, предзадержка ${sr.preDelayMs.toInt()} мс, ducking ${if (sr.duckRatio > 1f) "вкл." else "выкл."}")
            lines.add("Срезы: ${sr.wetHpfFreqHz.toInt()}–${sr.wetLpfFreqHz.toInt()} Гц")
        } else {
            lines.add("Реверб: обычный")
        }
        return lines
    }
}

object StylePresetParser {
    fun parse(json: JSONObject): StylePreset? {
        if (json.optInt("schemaVersion", 0) != 4) return null
        val style = json.optJSONObject("style") ?: return null
        val vde = style.optJSONObject("vocalDynamicEq")
        val vdeEnabled = vde?.optBoolean("enabled", true) ?: true
        val bands = parseBands(vde?.optJSONArray("bands"))
        val su = style.optJSONObject("synthUnmasking")
        val suEnabled = su?.optBoolean("enabled", true) ?: true
        val mode = su?.optString("mode", "sidechain_dynamic") ?: "sidechain_dynamic"
        val formants = parseFormants(su?.optJSONArray("vocalFormants"))
        val ubands = parseUnmaskBands(su?.optJSONArray("bands"))
        val sr = style.optJSONObject("smartReverb")
        val reverb = parseReverb(sr)
        val preset = StylePreset(
            schemaVersion = 4,
            presetName = json.optString("presetName", ""),
            author = json.optString("author", ""),
            description = json.optString("description", ""),
            createdAt = json.optString("createdAt", ""),
            vocalDynamicEqEnabled = vdeEnabled,
            vocalDynamicEqBands = bands,
            unmaskingEnabled = suEnabled,
            unmaskingMode = mode,
            vocalFormants = formants,
            unmaskingBands = ubands,
            smartReverb = reverb,
        )
        return if (validate(preset)) preset else null
    }

    fun validate(preset: StylePreset): Boolean {
        if (preset.presetName.isBlank()) return false
        if (preset.unmaskingMode !in listOf("static_carve", "sidechain_dynamic")) return false
        for (b in preset.vocalDynamicEqBands) {
            if (b.frequencyHz !in 20f..20000f) return false
            if (b.q < 0.1f) return false
            if (b.ratio < 1f) return false
        }
        for (b in preset.unmaskingBands) {
            if (b.frequencyHz !in 20f..20000f) return false
            if (b.q < 0.1f) return false
        }
        val r = preset.smartReverb
        if (r.wetHpfFreqHz !in 20f..20000f) return false
        if (r.wetLpfFreqHz !in 20f..20000f) return false
        if (r.preDelayMs !in 0f..100f) return false
        if (r.duckRatio < 1f) return false
        if (r.decayTime <= 0f) return false
        return true
    }

    private fun parseFormants(arr: JSONArray?): List<Int> {
        if (arr == null) return emptyList()
        val out = ArrayList<Int>()
        for (i in 0 until arr.length()) {
            out.add(arr.optInt(i, 0))
        }
        return out
    }

    private fun parseBands(arr: JSONArray?): List<StyleBand> {
        if (arr == null) return emptyList()
        val out = ArrayList<StyleBand>()
        for (i in 0 until arr.length()) {
            val o = arr.optJSONObject(i) ?: continue
            out.add(
                StyleBand(
                    frequencyHz = o.optDouble("frequencyHz", 1000.0).toFloat(),
                    q = o.optDouble("q", 2.0).toFloat(),
                    thresholdDb = o.optDouble("thresholdDb", -18.0).toFloat(),
                    ratio = o.optDouble("ratio", 3.0).toFloat(),
                    attackMs = o.optDouble("attackMs", 5.0).toFloat(),
                    releaseMs = o.optDouble("releaseMs", 50.0).toFloat(),
                    depthDb = o.optDouble("depthDb", -6.0).toFloat(),
                    isActive = o.optBoolean("isActive", true),
                ),
            )
        }
        return out
    }

    private fun parseUnmaskBands(arr: JSONArray?): List<StyleUnmaskBand> {
        if (arr == null) return emptyList()
        val out = ArrayList<StyleUnmaskBand>()
        for (i in 0 until arr.length()) {
            val o = arr.optJSONObject(i) ?: continue
            out.add(
                StyleUnmaskBand(
                    frequencyHz = o.optDouble("frequencyHz", 1000.0).toFloat(),
                    q = o.optDouble("q", 3.0).toFloat(),
                    thresholdDb = o.optDouble("thresholdDb", -18.0).toFloat(),
                    ratio = o.optDouble("ratio", 3.0).toFloat(),
                    attackMs = o.optDouble("attackMs", 5.0).toFloat(),
                    releaseMs = o.optDouble("releaseMs", 50.0).toFloat(),
                    maxReductionDb = o.optDouble("maxReductionDb", -6.0).toFloat(),
                    isActive = o.optBoolean("isActive", true),
                ),
            )
        }
        return out
    }

    private fun parseReverb(o: JSONObject?): StyleSmartReverb {
        if (o == null) return StyleSmartReverb()
        return StyleSmartReverb(
            enabled = o.optBoolean("enabled", true),
            wetHpfFreqHz = o.optDouble("wetHpfFreqHz", 500.0).toFloat(),
            wetLpfFreqHz = o.optDouble("wetLpfFreqHz", 6000.0).toFloat(),
            preDelayMs = o.optDouble("preDelayMs", 25.0).toFloat(),
            duckThresholdDb = o.optDouble("duckThresholdDb", -20.0).toFloat(),
            duckRatio = o.optDouble("duckRatio", 3.0).toFloat(),
            duckAttackMs = o.optDouble("duckAttackMs", 5.0).toFloat(),
            duckReleaseMs = o.optDouble("duckReleaseMs", 150.0).toFloat(),
            decayTime = o.optDouble("decayTime", 1.8).toFloat(),
            damping = o.optDouble("damping", 0.3).toFloat(),
            wetGainDb = o.optDouble("wetGainDb", -12.0).toFloat(),
            dryGainDb = o.optDouble("dryGainDb", 0.0).toFloat(),
        )
    }
}