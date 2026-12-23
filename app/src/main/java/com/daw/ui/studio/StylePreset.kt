package com.daw.ui.studio

import org.json.JSONArray
import org.json.JSONObject
import org.json.JSONTokener

/**
 * Author style preset (Spec 014, schema v4/v5).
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

const val STYLE_PRESET_SCHEMA_VERSION = 5

data class StylePreset(
    val schemaVersion: Int = STYLE_PRESET_SCHEMA_VERSION,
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
    val m5: M5StyleSettings = M5StyleSettings(),
    val presetOrigin: String = "user",
    /** Absent means do not touch destination track EQ or send during import. */
    val portableRoleMix: List<PortableRoleMixEntry>? = null,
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

/** Fixed-layout JNI payload: one record per band, with isActive as the final 0/1 field. */
internal data class StylePresetNativePayload(
    val dynamicBands: FloatArray,
    val unmaskBands: FloatArray,
    val reverb: FloatArray,
    val dynamicEnabled: Boolean,
    val unmaskEnabled: Boolean,
    val unmaskMode: Int,
    val reverbEnabled: Boolean,
)

internal fun StylePreset.toNativePayload(): StylePresetNativePayload = StylePresetNativePayload(
    dynamicBands = vocalDynamicEqBands.flatMap { listOf(it.frequencyHz, it.q, it.thresholdDb, it.ratio,
        it.attackMs, it.releaseMs, it.depthDb, if (it.isActive) 1f else 0f) }.toFloatArray(),
    unmaskBands = unmaskingBands.flatMap { listOf(it.frequencyHz, it.q, it.thresholdDb, it.ratio,
        it.attackMs, it.releaseMs, it.maxReductionDb, if (it.isActive) 1f else 0f) }.toFloatArray(),
    reverb = smartReverb.let { floatArrayOf(it.wetHpfFreqHz, it.wetLpfFreqHz, it.preDelayMs,
        it.duckThresholdDb, it.duckRatio, it.duckAttackMs, it.duckReleaseMs, it.decayTime,
        it.damping, it.wetGainDb, it.dryGainDb) },
    dynamicEnabled = vocalDynamicEqEnabled,
    unmaskEnabled = unmaskingEnabled,
    unmaskMode = if (unmaskingMode == "static_carve") 1 else 2,
    reverbEnabled = smartReverb.enabled,
)

/**
 * Control-path commands used when a project has no author style.
 *
 * This deliberately excludes master reverb and style intensity: both belong to the
 * target project and are restored independently.
 */
internal data class ClearStyleCommands(
    val dynamicEqEnabled: Boolean = false,
    val unmaskingMode: Int = 0,
    val smartReverbEnabled: Boolean = false,
    val styleBypass: Boolean = false,
)

internal fun clearStyleCommands(): ClearStyleCommands = ClearStyleCommands()

/**
 * Result of parsing a style preset JSON document.
 *
 * `preset` is non-null only when the document is fully valid. `errors` contains
 * every problem found (type errors and range errors alike); an empty list means
 * the preset is valid.
 */
data class StylePresetParseResult(
    val preset: StylePreset? = null,
    val errors: List<String> = emptyList(),
    val warnings: List<String> = emptyList(),
) {
    val isValid: Boolean get() = preset != null && errors.isEmpty()
    val isSuccess: Boolean get() = isValid
    val isFailure: Boolean get() = !isValid
    fun getOrNull(): StylePreset? = preset
    fun getOrThrow(): StylePreset =
        preset ?: throw IllegalArgumentException(errors.joinToString("; "))
}

// Aliases kept for callers/tests that use a different name for the same result.
typealias StylePresetValidationResult = StylePresetParseResult
typealias StylePresetResult = StylePresetParseResult
typealias PresetParseResult = StylePresetParseResult
typealias PresetValidationResult = StylePresetParseResult

object StylePresetParser {
    // Nested aliases (some callers/tests use StylePresetParser.ParseResult etc.).
    data class ParseResult(
        val preset: StylePreset? = null,
        val errors: List<String> = emptyList(),
    ) {
        val isValid: Boolean get() = preset != null && errors.isEmpty()
        val isSuccess: Boolean get() = isValid
        val isFailure: Boolean get() = !isValid
        fun getOrNull(): StylePreset? = preset
        fun getOrThrow(): StylePreset =
            preset ?: throw IllegalArgumentException(errors.joinToString("; "))
    }

    data class Result(
        val preset: StylePreset? = null,
        val errors: List<String> = emptyList(),
    ) {
        val isValid: Boolean get() = preset != null && errors.isEmpty()
        val isSuccess: Boolean get() = isValid
        val isFailure: Boolean get() = !isValid
        fun getOrNull(): StylePreset? = preset
        fun getOrThrow(): StylePreset =
            preset ?: throw IllegalArgumentException(errors.joinToString("; "))
    }

    data class ValidationResult(
        val preset: StylePreset? = null,
        val errors: List<String> = emptyList(),
    ) {
        val isValid: Boolean get() = preset != null && errors.isEmpty()
        val isSuccess: Boolean get() = isValid
        val isFailure: Boolean get() = !isValid
        fun getOrNull(): StylePreset? = preset
        fun getOrThrow(): StylePreset =
            preset ?: throw IllegalArgumentException(errors.joinToString("; "))
    }

    private val UNMASK_MODES = listOf("static_carve", "sidechain_dynamic")
    private val unmaskFrequency = 200f..8000f
    private val unmaskQ = 0.5f..10f
    private val unmaskThreshold = -60f..0f
    private val unmaskRatio = 1f..20f
    private val unmaskAttack = 0.5f..200f
    private val unmaskRelease = 5f..1000f

    // The v4 record carries the dynamic fields in both modes. For Static Carve
    // maxReductionDb maps to StaticCarveBand.gainDb rather than a detector limit.
    private fun unmaskCutRange(mode: String) = if (mode == "static_carve") -12f..0f else -18f..0f

    private fun typeName(v: Any?): String = when (v) {
        null -> "null"
        is Boolean -> "boolean"
        is Int -> "int"
        is Long -> "long"
        is Double -> "number"
        is Float -> "number"
        is Number -> "number"
        is String -> "string"
        is JSONArray -> "array"
        is JSONObject -> "object"
        else -> v::class.simpleName ?: "unknown"
    }

    fun parse(json: JSONObject): StylePresetParseResult = parseStored(json, stored = false)

    internal fun parseStored(json: JSONObject, stored: Boolean = true): StylePresetParseResult {
        val errors = mutableListOf<String>()
        val path = ""

        // schemaVersion
        val schemaVersion: Int? = if (json.has("schemaVersion")) {
            val v = json.get("schemaVersion")
            if (v is Boolean || v !is Number) {
                errors.add("schemaVersion: expected number, got ${typeName(v)}")
                null
            } else {
                val number = v.toDouble()
                val n = number.toInt()
                if (number != 4.0 && number != STYLE_PRESET_SCHEMA_VERSION.toDouble()) {
                    errors.add("schemaVersion: expected integer 4 or 5, got $number")
                }
                n
            }
        } else {
            errors.add("schemaVersion: required field missing")
            null
        }

        // presetName
        val presetName = readString(json, "presetName", errors, "presetName", required = true)

        // optional strings
        val author = readString(json, "author", errors, "author")
        val description = readString(json, "description", errors, "description")
        val createdAt = readString(json, "createdAt", errors, "createdAt")

        // style object
        val styleObj: JSONObject? = if (json.has("style")) {
            val v = json.get("style")
            if (v !is JSONObject) {
                errors.add("style: expected object, got ${typeName(v)}")
                null
            } else v
        } else {
            errors.add("style: required field missing")
            null
        }

        // vocalDynamicEq
        val vdeObj: JSONObject? = if (styleObj != null && styleObj.has("vocalDynamicEq")) {
            val v = styleObj.get("vocalDynamicEq")
            if (v !is JSONObject) {
                errors.add("style.vocalDynamicEq: expected object, got ${typeName(v)}")
                null
            } else v
        } else null
        val vdeEnabled = readBoolean(vdeObj, "enabled", errors, "style.vocalDynamicEq.enabled", default = true)
        val vdeBandsArr: JSONArray? = readArray(vdeObj, "bands", errors, "style.vocalDynamicEq.bands")
        val vdeBands = parseBands(vdeBandsArr, errors, "style.vocalDynamicEq.bands")

        // synthUnmasking
        val suObj: JSONObject? = if (styleObj != null && styleObj.has("synthUnmasking")) {
            val v = styleObj.get("synthUnmasking")
            if (v !is JSONObject) {
                errors.add("style.synthUnmasking: expected object, got ${typeName(v)}")
                null
            } else v
        } else null
        val suEnabled = readBoolean(suObj, "enabled", errors, "style.synthUnmasking.enabled", default = true)
        val mode = readMode(suObj, errors, "style.synthUnmasking.mode")
        val formantsArr: JSONArray? = readArray(suObj, "vocalFormants", errors, "style.synthUnmasking.vocalFormants")
        val formants = parseFormants(formantsArr, errors, "style.synthUnmasking.vocalFormants")
        val suBandsArr: JSONArray? = readArray(suObj, "bands", errors, "style.synthUnmasking.bands")
        val suBands = parseUnmaskBands(suBandsArr, errors, "style.synthUnmasking.bands", mode)

        // smartReverb
        val srObj: JSONObject? = if (styleObj != null && styleObj.has("smartReverb")) {
            val v = styleObj.get("smartReverb")
            if (v !is JSONObject) {
                errors.add("style.smartReverb: expected object, got ${typeName(v)}")
                null
            } else v
        } else null
        val reverb = parseReverb(srObj, errors)
        val warnings = mutableListOf<String>()
        val legacy = schemaVersion == 4
        val m5 = if (!legacy && styleObj != null) {
            runCatching { AdaptiveAcousticsJson.read(styleObj, warnings, stored) }.getOrElse {
                errors += it.message ?: "style: invalid M5 settings"
                M5StyleSettings()
            }
        } else M5StyleSettings()
        val portableRoleMix = if (!legacy && styleObj != null && styleObj.has("portableRoleMix")) {
            parsePortableRoleMix(styleObj.get("portableRoleMix"), errors, warnings)
        } else null
        val origin = if (legacy) "user" else readString(styleObj, "presetOrigin", errors, "style.presetOrigin", default = "user")
        warnUnknown(json, setOf("schemaVersion", "presetName", "author", "description", "createdAt", "style"), "", warnings)
        val m4Keys = setOf("vocalDynamicEq", "synthUnmasking", "smartReverb")
        warnUnknown(
            styleObj,
            if (legacy) m4Keys else m4Keys + AdaptiveAcousticsJson.keys + setOf("presetOrigin", "portableRoleMix"),
            "style.",
            warnings,
        )
        warnUnknown(vdeObj, setOf("enabled", "bands"), "style.vocalDynamicEq.", warnings)
        warnUnknown(suObj, setOf("enabled", "mode", "vocalFormants", "bands"), "style.synthUnmasking.", warnings)
        warnUnknown(srObj, StylePresetSerializer.reverbJson(StyleSmartReverb()).keys().asSequence().toSet(), "style.smartReverb.", warnings)
        warnBandFields(vdeBandsArr, "style.vocalDynamicEq.bands", "depthDb", warnings)
        warnBandFields(suBandsArr, "style.synthUnmasking.bands", "maxReductionDb", warnings)

        if (errors.isNotEmpty()) {
            return StylePresetParseResult(null, errors.toList())
        }

        val preset = StylePreset(
            presetName = presetName,
            author = author,
            description = description,
            createdAt = createdAt,
            vocalDynamicEqEnabled = vdeEnabled,
            vocalDynamicEqBands = vdeBands,
            unmaskingEnabled = suEnabled,
            unmaskingMode = mode,
            vocalFormants = formants,
            unmaskingBands = suBands,
            smartReverb = reverb,
            m5 = m5,
            portableRoleMix = portableRoleMix,
            presetOrigin = origin,
        )
        return if (validate(preset, stored)) StylePresetParseResult(preset, warnings = warnings)
        else StylePresetParseResult(null, listOf("style: preset values failed validation"))
    }

    fun parse(jsonText: String): StylePresetParseResult = parseStored(jsonText, stored = false)

    internal fun parseStored(jsonText: String, stored: Boolean = true): StylePresetParseResult {
        return try {
            val tokens = JSONTokener(jsonText)
            val json = JSONObject(tokens)
            if (tokens.nextClean() != '\u0000') {
                StylePresetParseResult(null, listOf("JSON parse error: unexpected trailing content"))
            } else parseStored(json, stored)
        } catch (e: Exception) {
            StylePresetParseResult(null, listOf("JSON parse error: ${e.message ?: e::class.simpleName}"))
        }
    }

    fun parseOrNull(json: JSONObject): StylePreset? = parse(json).preset
    fun parseOrNull(jsonText: String): StylePreset? = parse(jsonText).preset

    fun validate(preset: StylePreset): Boolean = validate(preset, stored = false)

    internal fun validate(preset: StylePreset, stored: Boolean): Boolean {
        if (preset.schemaVersion != STYLE_PRESET_SCHEMA_VERSION) return false
        if (preset.presetOrigin !in setOf("factory", "user", "measured") ||
            !AdaptiveAcousticsJson.validate(preset.m5, stored)
        ) return false
        if (preset.presetName.isBlank()) return false
        if (preset.unmaskingMode !in UNMASK_MODES) return false
        if (preset.vocalDynamicEqBands.size > 8 || preset.unmaskingBands.size > 6) return false
        if (preset.vocalFormants.size > 6 || preset.vocalFormants.any { it !in 20..20000 }) return false
        if (preset.portableRoleMix != null) {
            if (preset.portableRoleMix.size > TrackRole.entries.size ||
                preset.portableRoleMix.map { it.role }.toSet().size != preset.portableRoleMix.size ||
                preset.portableRoleMix.any { it.eq == null && it.reverbSend == null }
            ) return false
            if (preset.portableRoleMix.any { it.reverbSend != null &&
                    (!it.reverbSend.isFinite() || it.reverbSend !in 0f..1f) }) return false
            if (preset.portableRoleMix.any { it.eq != null && !validChannelEq(it.eq) }) return false
        }
        fun finite(vararg values: Float): Boolean = values.all { it.isFinite() }
        for (b in preset.vocalDynamicEqBands) {
            if (!finite(b.frequencyHz, b.q, b.thresholdDb, b.ratio, b.attackMs, b.releaseMs, b.depthDb)) return false
            if (b.frequencyHz !in 20f..20000f) return false
            if (b.q !in 0.1f..20f) return false
            if (b.thresholdDb !in -60f..0f) return false
            if (b.ratio !in 0.1f..20f) return false
            if (b.attackMs !in 0.1f..200f) return false
            if (b.releaseMs !in 1f..2000f) return false
            if (b.depthDb !in -24f..12f) return false
        }
        for (b in preset.unmaskingBands) {
            if (b.frequencyHz !in unmaskFrequency || b.q !in unmaskQ ||
                b.thresholdDb !in unmaskThreshold || b.ratio !in unmaskRatio ||
                b.attackMs !in unmaskAttack || b.releaseMs !in unmaskRelease ||
                b.maxReductionDb !in unmaskCutRange(preset.unmaskingMode)
            ) return false
        }
        val r = preset.smartReverb
        if (!finite(r.wetHpfFreqHz, r.wetLpfFreqHz, r.preDelayMs, r.duckThresholdDb,
                r.duckRatio, r.duckAttackMs, r.duckReleaseMs, r.decayTime, r.damping,
                r.wetGainDb, r.dryGainDb)) return false
        if (r.wetHpfFreqHz !in 20f..2000f) return false
        if (r.wetLpfFreqHz !in 1000f..20000f) return false
        if (r.preDelayMs !in 0f..200f) return false
        if (r.duckThresholdDb !in -60f..0f) return false
        if (r.duckRatio !in 0.1f..20f) return false
        if (r.duckAttackMs !in 0.1f..200f) return false
        if (r.duckReleaseMs !in 1f..2000f) return false
        if (r.decayTime !in 0.1f..20f) return false
        if (r.damping !in 0f..1f) return false
        if (r.wetGainDb !in -60f..12f) return false
        if (r.dryGainDb !in -60f..12f) return false
        return true
    }

    private fun validChannelEq(eq: ChannelEqUi): Boolean {
        fun finite(vararg values: Float): Boolean = values.all { it.isFinite() }
        return finite(eq.hpfFreqHz, eq.lowGainDb, eq.midGainDb, eq.midFreqHz, eq.highGainDb) &&
            eq.hpfFreqHz in 20f..300f && eq.lowGainDb in -12f..12f &&
            eq.midGainDb in -12f..12f && eq.midFreqHz in 250f..6000f &&
            eq.highGainDb in -12f..12f
    }

    // ---------- helpers ----------

    internal fun warnUnknown(obj: JSONObject?, known: Set<String>, path: String, warnings: MutableList<String>) {
        obj?.keys()?.forEach { if (it !in known) warnings += "$path$it: unknown field" }
    }

    internal fun warnBandFields(array: JSONArray?, path: String, depthKey: String, warnings: MutableList<String>) {
        val known = setOf("frequencyHz", "q", "thresholdDb", "ratio", "attackMs", "releaseMs", "isActive", depthKey)
        for (index in 0 until (array?.length() ?: 0)) {
            warnUnknown(array?.optJSONObject(index), known, "$path[$index].", warnings)
        }
    }

    internal fun readProfileVocalBands(array: JSONArray): List<StyleBand> {
        val errors = mutableListOf<String>()
        return parseBands(array, errors, "style.voiceProfile.vocalBands").also {
            require(errors.isEmpty()) { errors.joinToString("; ") }
        }
    }

    internal fun readProfileKeysBands(array: JSONArray): List<StyleUnmaskBand> {
        val errors = mutableListOf<String>()
        return parseUnmaskBands(array, errors, "style.voiceProfile.keysBands", "sidechain_dynamic").also {
            require(errors.isEmpty()) { errors.joinToString("; ") }
        }
    }

    private fun readString(
        obj: JSONObject?,
        key: String,
        errors: MutableList<String>,
        path: String,
        required: Boolean = false,
        default: String = "",
    ): String {
        if (obj == null) return default
        if (!obj.has(key)) {
            if (required) errors.add("$path: required field missing")
            return default
        }
        val v = obj.get(key)
        if (v !is String) {
            errors.add("$path: expected string, got ${typeName(v)}")
            return default
        }
        if (required && v.isBlank()) errors.add("$path: must not be blank")
        return v
    }

    private fun readBoolean(
        obj: JSONObject?,
        key: String,
        errors: MutableList<String>,
        path: String,
        default: Boolean,
    ): Boolean {
        if (obj == null || !obj.has(key)) return default
        val v = obj.get(key)
        if (v !is Boolean) {
            errors.add("$path: expected boolean, got ${typeName(v)}")
            return default
        }
        return v
    }

    private fun readArray(
        obj: JSONObject?,
        key: String,
        errors: MutableList<String>,
        path: String,
    ): JSONArray? {
        if (obj == null || !obj.has(key)) return null
        val v = obj.get(key)
        if (v !is JSONArray) {
            errors.add("$path: expected array, got ${typeName(v)}")
            return null
        }
        return v
    }

    private fun readFloat(
        obj: JSONObject?,
        key: String,
        default: Float,
        errors: MutableList<String>,
        path: String,
        range: ClosedFloatingPointRange<Float>? = null,
    ): Float {
        if (obj == null || !obj.has(key)) return default
        val v = obj.get(key)
        if (v is Boolean || v !is Number) {
            errors.add("$path: expected number, got ${typeName(v)}")
            return default
        }
        val number = v.toDouble()
        val f = number.toFloat()
        if (!number.isFinite() || !f.isFinite()) {
            errors.add("$path: expected finite number, got $number")
            return default
        }
        if (range != null && f !in range) {
            errors.add("$path: out of range ${range.start}..${range.endInclusive}, got $f")
        }
        return f
    }

    private fun readMode(obj: JSONObject?, errors: MutableList<String>, path: String): String {
        if (obj == null || !obj.has("mode")) return "sidechain_dynamic"
        val v = obj.get("mode")
        if (v !is String) {
            errors.add("$path: expected string, got ${typeName(v)}")
            return "sidechain_dynamic"
        }
        if (v !in UNMASK_MODES) {
            errors.add("$path: invalid mode '$v', expected one of ${UNMASK_MODES.joinToString()}")
        }
        return v
    }

    private fun parseFormants(arr: JSONArray?, errors: MutableList<String>, path: String): List<Int> {
        if (arr == null) return emptyList()
        if (arr.length() > 6) {
            errors.add("$path: expected array of at most 6 frequencies (SidechainUnmasker capacity), got ${arr.length()}")
        }
        val out = mutableListOf<Int>()
        for (i in 0 until arr.length()) {
            val v = arr.get(i)
            if (v is Boolean || v !is Number) {
                errors.add("$path[$i]: expected number, got ${typeName(v)}")
                continue
            }
            val number = v.toDouble()
            if (!number.isFinite() || number != number.toInt().toDouble()) {
                errors.add("$path[$i]: expected finite integer frequency in 20..20000 Hz")
                continue
            }
            val n = number.toInt()
            if (n !in 20..20000) {
                errors.add("$path[$i]: out of range 20..20000, got $n")
            }
            out.add(n)
        }
        return out
    }

    private fun parseBands(arr: JSONArray?, errors: MutableList<String>, path: String): List<StyleBand> {
        if (arr == null) return emptyList()
        if (arr.length() > 8) {
            errors.add("$path: expected array of at most 8 bands (DynamicBiquadEQ capacity), got ${arr.length()}")
        }
        val out = mutableListOf<StyleBand>()
        for (i in 0 until arr.length()) {
            val el = arr.opt(i)
            if (el !is JSONObject) {
                errors.add("$path[$i]: expected object, got ${typeName(el)}")
                continue
            }
            val o = el
            val p = "$path[$i]"
            out.add(
                StyleBand(
                    frequencyHz = readFloat(o, "frequencyHz", 1000f, errors, "$p.frequencyHz", 20f..20000f),
                    q = readFloat(o, "q", 2f, errors, "$p.q", 0.1f..20f),
                    thresholdDb = readFloat(o, "thresholdDb", -18f, errors, "$p.thresholdDb", -60f..0f),
                    ratio = readFloat(o, "ratio", 3f, errors, "$p.ratio", 0.1f..20f),
                    attackMs = readFloat(o, "attackMs", 5f, errors, "$p.attackMs", 0.1f..200f),
                    releaseMs = readFloat(o, "releaseMs", 50f, errors, "$p.releaseMs", 1f..2000f),
                    depthDb = readFloat(o, "depthDb", -6f, errors, "$p.depthDb", -24f..12f),
                    isActive = readBoolean(o, "isActive", errors, "$p.isActive", default = true),
                ),
            )
        }
        return out
    }

    private fun parseUnmaskBands(
        arr: JSONArray?, errors: MutableList<String>, path: String, mode: String,
    ): List<StyleUnmaskBand> {
        if (arr == null) return emptyList()
        if (arr.length() > 6) {
            errors.add("$path: expected array of at most 6 bands (SidechainUnmasker capacity), got ${arr.length()}")
        }
        val out = mutableListOf<StyleUnmaskBand>()
        for (i in 0 until arr.length()) {
            val el = arr.opt(i)
            if (el !is JSONObject) {
                errors.add("$path[$i]: expected object, got ${typeName(el)}")
                continue
            }
            val o = el
            val p = "$path[$i]"
            out.add(
                StyleUnmaskBand(
                    frequencyHz = readFloat(o, "frequencyHz", 1000f, errors, "$p.frequencyHz", unmaskFrequency),
                    q = readFloat(o, "q", 3f, errors, "$p.q", unmaskQ),
                    thresholdDb = readFloat(o, "thresholdDb", -18f, errors, "$p.thresholdDb", unmaskThreshold),
                    ratio = readFloat(o, "ratio", 3f, errors, "$p.ratio", unmaskRatio),
                    attackMs = readFloat(o, "attackMs", 5f, errors, "$p.attackMs", unmaskAttack),
                    releaseMs = readFloat(o, "releaseMs", 50f, errors, "$p.releaseMs", unmaskRelease),
                    maxReductionDb = readFloat(o, "maxReductionDb", -6f, errors, "$p.maxReductionDb", unmaskCutRange(mode)),
                    isActive = readBoolean(o, "isActive", errors, "$p.isActive", default = true),
                ),
            )
        }
        return out
    }

    private fun parseReverb(o: JSONObject?, errors: MutableList<String>): StyleSmartReverb {
        if (o == null) return StyleSmartReverb()
        val path = "style.smartReverb"
        return StyleSmartReverb(
            enabled = readBoolean(o, "enabled", errors, "$path.enabled", default = true),
            wetHpfFreqHz = readFloat(o, "wetHpfFreqHz", 500f, errors, "$path.wetHpfFreqHz", 20f..2000f),
            wetLpfFreqHz = readFloat(o, "wetLpfFreqHz", 6000f, errors, "$path.wetLpfFreqHz", 1000f..20000f),
            preDelayMs = readFloat(o, "preDelayMs", 25f, errors, "$path.preDelayMs", 0f..200f),
            duckThresholdDb = readFloat(o, "duckThresholdDb", -20f, errors, "$path.duckThresholdDb", -60f..0f),
            duckRatio = readFloat(o, "duckRatio", 3f, errors, "$path.duckRatio", 0.1f..20f),
            duckAttackMs = readFloat(o, "duckAttackMs", 5f, errors, "$path.duckAttackMs", 0.1f..200f),
            duckReleaseMs = readFloat(o, "duckReleaseMs", 150f, errors, "$path.duckReleaseMs", 1f..2000f),
            decayTime = readFloat(o, "decayTime", 1.8f, errors, "$path.decayTime", 0.1f..20f),
            damping = readFloat(o, "damping", 0.3f, errors, "$path.damping", 0f..1f),
            wetGainDb = readFloat(o, "wetGainDb", -12f, errors, "$path.wetGainDb", -60f..12f),
            dryGainDb = readFloat(o, "dryGainDb", 0f, errors, "$path.dryGainDb", -60f..12f),
        )
    }

    private fun parsePortableRoleMix(
        value: Any,
        errors: MutableList<String>,
        warnings: MutableList<String>,
    ): List<PortableRoleMixEntry>? {
        if (value !is JSONArray) {
            errors += "style.portableRoleMix: expected array, got ${typeName(value)}"
            return null
        }
        if (value.length() > TrackRole.entries.size) {
            errors += "style.portableRoleMix: expected at most ${TrackRole.entries.size} roles"
        }
        val result = mutableListOf<PortableRoleMixEntry>()
        for (index in 0 until value.length()) {
            val item = value.optJSONObject(index)
            val path = "style.portableRoleMix[$index]"
            if (item == null) {
                errors += "$path: expected object"
                continue
            }
            val roleName = readString(item, "role", errors, "$path.role", required = true)
            val role = TrackRole.entries.firstOrNull { it.name == roleName }
            if (role == null) {
                errors += "$path.role: unknown role '$roleName'"
            }
            val hasEq = item.has("eq")
            val hasSend = item.has("reverbSend")
            if (!hasEq && !hasSend) errors += "$path: expected eq or reverbSend"
            val eq = if (hasEq) parsePortableEq(item.get("eq"), errors, "$path.eq", warnings) else null
            val send = if (hasSend) readFloat(item, "reverbSend", 0f, errors, "$path.reverbSend", 0f..1f) else null
            warnUnknown(item, setOf("role", "eq", "reverbSend"), "$path.", warnings)
            if (role != null) result += PortableRoleMixEntry(role, eq, send)
        }
        if (result.map { it.role }.toSet().size != result.size) {
            errors += "style.portableRoleMix: each role may occur only once"
        }
        return result
    }

    private fun parsePortableEq(
        value: Any,
        errors: MutableList<String>,
        path: String,
        warnings: MutableList<String>,
    ): ChannelEqUi? {
        if (value !is JSONObject) {
            errors += "$path: expected object, got ${typeName(value)}"
            return null
        }
        val requiredFields = setOf(
            "enabled", "hpfEnabled", "hpfFreqHz", "lowGainDb", "midGainDb", "midFreqHz", "highGainDb",
        )
        requiredFields.filterNot(value::has).forEach { field ->
            errors += "$path.$field: required field missing"
        }
        val eq = ChannelEqUi(
            enabled = readBoolean(value, "enabled", errors, "$path.enabled", false),
            hpfEnabled = readBoolean(value, "hpfEnabled", errors, "$path.hpfEnabled", false),
            hpfFreqHz = readFloat(value, "hpfFreqHz", 80f, errors, "$path.hpfFreqHz", 20f..300f),
            lowGainDb = readFloat(value, "lowGainDb", 0f, errors, "$path.lowGainDb", -12f..12f),
            midGainDb = readFloat(value, "midGainDb", 0f, errors, "$path.midGainDb", -12f..12f),
            midFreqHz = readFloat(value, "midFreqHz", 1000f, errors, "$path.midFreqHz", 250f..6000f),
            highGainDb = readFloat(value, "highGainDb", 0f, errors, "$path.highGainDb", -12f..12f),
        )
        warnUnknown(value, setOf("enabled", "hpfEnabled", "hpfFreqHz", "lowGainDb", "midGainDb", "midFreqHz", "highGainDb"), "$path.", warnings)
        return eq
    }

    /**
     * Applies [json] only when it parses into a valid preset. Returns a non-null
     * error message (in the UI form "Пресет не применён: <name>. <reason>")
     * when the preset is invalid; in that case [applier] is never called and
     * [onSuccess] is not invoked, so the caller's state stays unchanged.
     */
    fun applyIfValid(
        json: String,
        applier: (String) -> Unit,
        onSuccess: ((StylePreset) -> Unit)? = null,
    ): String? {
        val attemptedName = runCatching { JSONObject(json).optString("presetName", "") }
            .getOrNull()?.takeIf { it.isNotBlank() } ?: "пресет"
        val result = parse(json)
        val preset = result.preset
        if (preset == null) {
            val reason = result.errors.firstOrNull() ?: "невалидный пресет"
            return "Пресет не применён: $attemptedName. $reason"
        }
        applier(json)
        onSuccess?.invoke(preset)
        return null
    }

    /** Alias kept for callers that name the operation differently. */
    fun applyStylePresetIfValid(
        json: String,
        applier: (String) -> Unit,
        onSuccess: ((StylePreset) -> Unit)? = null,
    ): String? = applyIfValid(json, applier, onSuccess)

    /** Top-level style of application: returns error text or null on success. */
    fun applyPreset(
        json: String,
        applier: (String) -> Unit,
        onSuccess: ((StylePreset) -> Unit)? = null,
    ): String? = applyIfValid(json, applier, onSuccess)

    // Minimal production serializer aliases.
    fun serialize(preset: StylePreset): JSONObject = StylePresetSerializer.serialize(preset)
    fun serializeOrNull(preset: StylePreset): JSONObject? = StylePresetSerializer.serializeOrNull(preset)
    fun toJson(preset: StylePreset): JSONObject = StylePresetSerializer.serialize(preset)
    fun toJsonOrNull(preset: StylePreset): JSONObject? = StylePresetSerializer.serializeOrNull(preset)
    fun serializeToString(preset: StylePreset): String = StylePresetSerializer.serializeToString(preset)
    fun toJsonString(preset: StylePreset): String = StylePresetSerializer.toJsonString(preset)
}


/** Top-level helper for applying a preset only when it is valid. */
fun applyStylePresetIfValid(
    json: String,
    applier: (String) -> Unit,
    onSuccess: ((com.daw.ui.studio.StylePreset) -> Unit)? = null,
): String? = com.daw.ui.studio.StylePresetParser.applyIfValid(json, applier, onSuccess)

/**
 * Minimal production serializer for the StylePreset v4 document.
 *
 * It is the inverse of [StylePresetParser]: it emits the same schema, performs
 * validation before producing any output, and never writes a model that
 * [StylePresetParser.validate] rejects. Unknown fields are intentionally not
 * preserved (they are ignored by the parser by contract).
 */
object StylePresetSerializer {
    fun validate(preset: StylePreset): Boolean = StylePresetParser.validate(preset)

    fun serialize(preset: StylePreset): JSONObject {
        return serializeStored(preset, stored = false)
    }

    internal fun serializeStored(preset: StylePreset, stored: Boolean = true): JSONObject {
        if (!StylePresetParser.validate(preset, stored)) {
            throw IllegalArgumentException("Invalid StylePreset: cannot serialize")
        }
        return toJsonUnchecked(preset, stored)
    }

    fun serializeOrNull(preset: StylePreset): JSONObject? =
        if (StylePresetParser.validate(preset)) toJsonUnchecked(preset) else null

    fun toJson(preset: StylePreset): JSONObject = serialize(preset)

    fun toJsonOrNull(preset: StylePreset): JSONObject? = serializeOrNull(preset)

    fun serializeToString(preset: StylePreset): String = serialize(preset).toString()

    fun toJsonString(preset: StylePreset): String = serialize(preset).toString()

    fun toString(preset: StylePreset): String = serialize(preset).toString()

    internal fun dynamicBandsJson(bands: List<StyleBand>): JSONArray {
        val vdeBands = JSONArray()
        bands.forEach { b ->
            vdeBands.put(
                JSONObject()
                    .put("frequencyHz", b.frequencyHz.toDouble())
                    .put("q", b.q.toDouble())
                    .put("thresholdDb", b.thresholdDb.toDouble())
                    .put("ratio", b.ratio.toDouble())
                    .put("attackMs", b.attackMs.toDouble())
                    .put("releaseMs", b.releaseMs.toDouble())
                    .put("depthDb", b.depthDb.toDouble())
                    .put("isActive", b.isActive),
            )
        }
        return vdeBands
    }

    internal fun unmaskBandsJson(bands: List<StyleUnmaskBand>): JSONArray {
        val unmaskBands = JSONArray()
        bands.forEach { b ->
            unmaskBands.put(
                JSONObject()
                    .put("frequencyHz", b.frequencyHz.toDouble())
                    .put("q", b.q.toDouble())
                    .put("thresholdDb", b.thresholdDb.toDouble())
                    .put("ratio", b.ratio.toDouble())
                    .put("attackMs", b.attackMs.toDouble())
                    .put("releaseMs", b.releaseMs.toDouble())
                    .put("maxReductionDb", b.maxReductionDb.toDouble())
                    .put("isActive", b.isActive),
            )
        }
        return unmaskBands
    }

    internal fun reverbJson(sr: StyleSmartReverb): JSONObject = JSONObject()
            .put("enabled", sr.enabled)
            .put("wetHpfFreqHz", sr.wetHpfFreqHz.toDouble())
            .put("wetLpfFreqHz", sr.wetLpfFreqHz.toDouble())
            .put("preDelayMs", sr.preDelayMs.toDouble())
            .put("duckThresholdDb", sr.duckThresholdDb.toDouble())
            .put("duckRatio", sr.duckRatio.toDouble())
            .put("duckAttackMs", sr.duckAttackMs.toDouble())
            .put("duckReleaseMs", sr.duckReleaseMs.toDouble())
            .put("decayTime", sr.decayTime.toDouble())
            .put("damping", sr.damping.toDouble())
            .put("wetGainDb", sr.wetGainDb.toDouble())
            .put("dryGainDb", sr.dryGainDb.toDouble())

    private fun toJsonUnchecked(preset: StylePreset, stored: Boolean = false): JSONObject {
        val vde = JSONObject()
            .put("enabled", preset.vocalDynamicEqEnabled)
            .put("bands", dynamicBandsJson(preset.vocalDynamicEqBands))
        val unmasking = JSONObject()
            .put("enabled", preset.unmaskingEnabled)
            .put("mode", preset.unmaskingMode)
            .put("vocalFormants", JSONArray(preset.vocalFormants))
            .put("bands", unmaskBandsJson(preset.unmaskingBands))
        val style = JSONObject()
            .put("vocalDynamicEq", vde)
            .put("synthUnmasking", unmasking)
            .put("smartReverb", reverbJson(preset.smartReverb))
            .put("presetOrigin", preset.presetOrigin)
        AdaptiveAcousticsJson.writeInto(style, preset.m5, stored)
        if (preset.schemaVersion >= 5 && preset.portableRoleMix != null) {
            val roleMix = JSONArray()
            preset.portableRoleMix.forEach { entry ->
                val item = JSONObject().put("role", entry.role.name)
                entry.eq?.let { eq ->
                    item.put(
                        "eq",
                        JSONObject()
                            .put("enabled", eq.enabled)
                            .put("hpfEnabled", eq.hpfEnabled)
                            .put("hpfFreqHz", eq.hpfFreqHz.toDouble())
                            .put("lowGainDb", eq.lowGainDb.toDouble())
                            .put("midGainDb", eq.midGainDb.toDouble())
                            .put("midFreqHz", eq.midFreqHz.toDouble())
                            .put("highGainDb", eq.highGainDb.toDouble()),
                    )
                }
                entry.reverbSend?.let { item.put("reverbSend", it.toDouble()) }
                roleMix.put(item)
            }
            style.put("portableRoleMix", roleMix)
        }

        return JSONObject()
            .put("schemaVersion", preset.schemaVersion)
            .put("presetName", preset.presetName)
            .put("author", preset.author)
            .put("description", preset.description)
            .put("createdAt", preset.createdAt)
            .put("style", style)
    }
}

// Compatibility shims: keep serializer reachable through the model.
fun StylePreset.toJson(): JSONObject = StylePresetSerializer.serialize(this)
fun StylePreset.serialize(): JSONObject = StylePresetSerializer.serialize(this)
fun StylePreset.toJSONObject(): JSONObject = StylePresetSerializer.serialize(this)
fun StylePreset.toJsonString(): String = StylePresetSerializer.toJsonString(this)
fun StylePreset.serializeOrNull(): JSONObject? = StylePresetSerializer.serializeOrNull(this)
