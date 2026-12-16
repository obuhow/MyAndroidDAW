package com.daw.ui.studio

import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.abs

/**
 * Spec 014: the measured vocal analysis of a clip.
 *
 * The formants come from the recording itself (LTAS of the clip), not from the style
 * preset: the preset only stores the *expected* formants of the voice it was written
 * for. The three flags are the M4 problem zones (150-300 Hz, 500-1000 Hz, 6-9 kHz).
 */
data class VoiceAnalysisUi(
    /** The clip the analysis belongs to; an empty id means "not bound to a clip". */
    val clipId: String = "",
    val sampleRate: Int = 48000,
    /** Measured formant peaks in Hz. */
    val formants: List<Float> = emptyList(),
    val boom: Boolean = false,
    val resonance: Boolean = false,
    val sibilance: Boolean = false,
    val vocalBands: List<StyleBand> = emptyList(),
    val keysBands: List<StyleUnmaskBand> = emptyList(),
) {
    val hasFormants: Boolean get() = formants.isNotEmpty()

    /** One-line summary for the UI. */
    fun summary(): String {
        if (formants.isEmpty()) return "Голос не проанализирован"
        val zones = buildList {
            if (boom) add("бубнёж")
            if (resonance) add("резонанс")
            if (sibilance) add("сибилянты")
        }
        val zoneText = if (zones.isEmpty()) "проблемных зон нет" else zones.joinToString(", ")
        return "Форманты: ${formants.joinToString(", ") { it.toInt().toString() }} Гц · $zoneText"
    }
}

/** Parser of the JSON document produced by the native voice analyser. */
object VoiceAnalysisParser {

    /** Parses the native document; returns null when it is malformed or empty. */
    fun parse(json: String?): VoiceAnalysisUi? {
        if (json.isNullOrBlank()) return null
        return runCatching { parse(JSONObject(json)) }.getOrNull()
    }

    /** Parses an already decoded document. */
    fun parse(obj: JSONObject): VoiceAnalysisUi {
        val formants = mutableListOf<Float>()
        obj.optJSONArray("formants")?.let { arr: JSONArray ->
            for (i in 0 until arr.length()) {
                val peak = arr.optJSONObject(i) ?: continue
                val hz = peak.optDouble("hz", 0.0).toFloat()
                if (hz > 0f) formants += hz
            }
        }
        val zones = obj.optJSONObject("zones")
        return VoiceAnalysisUi(
            sampleRate = obj.optInt("sampleRate", 48000),
            formants = formants,
            boom = zones?.optBoolean("boom", false) ?: false,
            resonance = zones?.optBoolean("resonance", false) ?: false,
            sibilance = zones?.optBoolean("sibilance", false) ?: false,
            vocalBands = obj.optJSONArray("dynamicBands")?.let(StylePresetParser::readProfileVocalBands).orEmpty(),
            keysBands = obj.optJSONArray("sidechainBands")?.let(StylePresetParser::readProfileKeysBands).orEmpty(),
        )
    }

    /** Serialises the analysis for `project.json`. */
    fun toJson(analysis: VoiceAnalysisUi): JSONObject {
        val formants = JSONArray()
        analysis.formants.forEach { formants.put(it.toDouble()) }
        return JSONObject()
            .put("sampleRate", analysis.sampleRate)
            .put("formants", formants)
            .put(
                "zones",
                JSONObject()
                    .put("boom", analysis.boom)
                    .put("resonance", analysis.resonance)
                    .put("sibilance", analysis.sibilance),
            )
    }

    /** Reads the analysis from a project document (legacy projects have none). */
    fun fromJson(obj: JSONObject?): VoiceAnalysisUi? {
        if (obj == null) return null
        val formants = mutableListOf<Float>()
        obj.optJSONArray("formants")?.let { arr: JSONArray ->
            for (i in 0 until arr.length()) {
                val hz = arr.optDouble(i, 0.0).toFloat()
                if (hz > 0f) formants += hz
            }
        }
        if (formants.isEmpty()) return null
        val zones = obj.optJSONObject("zones")
        return VoiceAnalysisUi(
            clipId = obj.optString("clipId", ""),
            sampleRate = obj.optInt("sampleRate", 48000),
            formants = formants,
            boom = zones?.optBoolean("boom", false) ?: false,
            resonance = zones?.optBoolean("resonance", false) ?: false,
            sibilance = zones?.optBoolean("sibilance", false) ?: false,
        )
    }
}

/**
 * Spec 014: how well a style preset fits the measured voice (0..1).
 *
 * Every formant of the preset is matched with the closest measured formant; a preset
 * whose expected formants lie far from the recording scores low.
 */
fun stylePresetMatchScore(analysis: VoiceAnalysisUi?, preset: StylePreset): Float {
    if (analysis == null || analysis.formants.isEmpty() || preset.vocalFormants.isEmpty()) {
        return 0f
    }
    var sum = 0f
    for (expected in preset.vocalFormants) {
        val closest = analysis.formants.minOf { abs(it - expected) }
        sum += (1f - closest / 600f).coerceAtLeast(0f)
    }
    return sum / preset.vocalFormants.size
}

/**
 * Spec 014: the style preset that fits the measured voice best.
 *
 * Returns null when there is no analysis or when no preset declares formants.
 */
fun matchStylePreset(analysis: VoiceAnalysisUi?, presets: List<StylePreset>): StylePreset? {
    if (analysis == null || analysis.formants.isEmpty()) return null
    var best: StylePreset? = null
    var bestScore = 0f
    for (preset in presets) {
        val score = stylePresetMatchScore(analysis, preset)
        if (score > bestScore) {
            bestScore = score
            best = preset
        }
    }
    return best
}
