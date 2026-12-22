package com.daw.ui.studio

import org.json.JSONArray
import org.json.JSONObject

/** One field definition is used for decoding, encoding and validation of in-memory edits. */
internal object AdaptiveAcousticsJson {
    val keys = setOf("adaptiveAcoustics", "voiceProfile", "keysRoles", "keysTailReturn")

    fun read(
        json: JSONObject,
        warnings: MutableList<String> = mutableListOf(),
        stored: Boolean = false,
    ): M5StyleSettings =
        Fields(json, "style", warnings).settings(M5StyleSettings(), stored)

    fun writeInto(json: JSONObject, settings: M5StyleSettings, stored: Boolean = false) {
        Fields(json, "style").settings(settings, stored)
    }

    fun validate(settings: M5StyleSettings, stored: Boolean = false): Boolean =
        runCatching { writeInto(JSONObject(), settings, stored) }.isSuccess

    private fun Fields.settings(value: M5StyleSettings, stored: Boolean) = M5StyleSettings(
        adaptiveAcoustics = section("adaptiveAcoustics") { adaptive(value.adaptiveAcoustics, stored) },
        voiceProfile = section("voiceProfile") { voiceProfiles(value.voiceProfile) },
        keysRoles = section("keysRoles") {
            val roles = value.keysRoles
            PresetKeysRoles(
                bool("enabled", roles.enabled), number("bassProtect01", roles.bassProtect01, 0f..1f),
                number("riffMaxCutDb", roles.riffMaxCutDb, 0f..12f), number("riffDuckDb", roles.riffDuckDb, 0f..6f),
                choice("defaultRole", roles.defaultRole, "bass", "riff"),
            )
        },
        keysTailReturn = section("keysTailReturn") {
            val tail = value.keysTailReturn
            PresetKeysTailReturn(
                bool("enabled", tail.enabled), number("followAmount01", tail.followAmount01, 0f..1f),
                number("maxShiftCents", tail.maxShiftCents, 0f..50f), integer("holdMs", tail.holdMs, 100..1500),
                number("returnLevelDb", tail.returnLevelDb, -24f..0f),
            )
        },
    )

    private fun Fields.adaptive(value: AdaptiveAcoustics, stored: Boolean) = AdaptiveAcoustics(
        enabled = bool("enabled", value.enabled),
        microTuner = section("microTuner") {
            val tuner = value.microTuner
            PresetMicroTuner(
                bool("enabled", tuner.enabled), number("followAmount01", tuner.followAmount01, 0f..1f),
                number("fusionFrictionCents", tuner.fusionFrictionCents, 0f..12f),
                number("maxShiftCents", tuner.maxShiftCents, 0f..50f),
                number("slewCentsPerSec", tuner.slewCentsPerSec, 0f..Float.MAX_VALUE),
                bool("justIntonation", tuner.justIntonation), choice("jiScope", tuner.jiScope, "track_global", "note_event"),
            )
        },
        timbralMirror = section("timbralMirror") {
            val mirror = value.timbralMirror
            PresetTimbralMirror(
                bool("enabled", mirror.enabled), number("deepLowMaxDb", mirror.deepLowMaxDb, 0f..4f),
                number("airMaxDb", mirror.airMaxDb, 0f..4f), number("lowerMidMaxCutDb", mirror.lowerMidMaxCutDb, 0f..4f),
                number("articulationMaxDb", mirror.articulationMaxDb, 0f..4f),
                number("smoothingMs", mirror.smoothingMs, 15f..30f),
            )
        },
        sympatheticResonator = section("sympatheticResonator") {
            val resonance = value.sympatheticResonator
            PresetResonator(
                bool("enabled", resonance.enabled), integer("maxVoices", resonance.maxVoices, 4..8),
                choice("mode", resonance.mode, "modal_biquad"), number("q", resonance.q, 80f..300f),
                number("wetGainDb", resonance.wetGainDb, -24f..-12f),
            )
        },
        breathGroove = section("breathGroove") {
            val breath = value.breathGroove
            PresetBreathGroove(
                bool("enabled", breath.enabled), number("maxDuckDb", breath.maxDuckDb, 0f..2.5f),
                bool("bellowsPolarity", breath.bellowsPolarity), number("tremoloDepth", breath.tremoloDepth, 0f..1f),
                integer("tremoloDivision", breath.tremoloDivision, setOf(1, 2, 4)),
                integer("stereoPhaseDeg", breath.stereoPhaseDeg, setOf(0, 90, 180)),
                number("microDetuneMs", breath.microDetuneMs, 0f..0.2f),
            )
        },
        glue = section("glue") {
            val glue = value.glue
            PresetGlue(
                bool("enabled", glue.enabled), number("driveDb", glue.driveDb, 0f..12f),
                number("bias", glue.bias, 0f..0.3f), number("mix", glue.mix, 0f..1f),
                bool("oversample2x", glue.oversample2x),
            )
        },
        ghostHarmony = section("ghostHarmony") {
            val ghost = value.ghostHarmony
            // Retain values written by the old codec only on the persistence path.
            val minimum = if (stored) 0 else MIN_GHOST_SUSTAIN_MS
            PresetGhostHarmony(
                bool("enabled", ghost.enabled), number("levelDb", ghost.levelDb, -30f..-24f),
                number("lpfHz", ghost.lpfHz, 2500f..4000f),
                integer("minSustainMs", ghost.minSustainMs, minimum..Int.MAX_VALUE),
                bool("justIntonation", ghost.justIntonation), bool("allowSixths", ghost.allowSixths),
                optionalIntegers("allowedIntervals", ghost.allowedIntervals, GHOST_INTERVALS),
            )
        },
    )

    private fun Fields.voiceProfiles(value: PresetVoiceProfiles): PresetVoiceProfiles {
        val profiles = elements("profiles", value.profiles, 2, ::profile)
        val active = optionalText("active", value.active)
        val mode = choice("mode", value.mode, "manual", "auto")
        val ids = profiles.map { it.id }
        require(ids.distinct().size == ids.size) { "style.voiceProfile: duplicate profile IDs" }
        require(active == null || active in ids) {
            "style.voiceProfile.active: must identify a stored profile"
        }
        return PresetVoiceProfiles(active, profiles, mode)
    }

    private fun profile(fields: Fields, value: VoiceProfile?) = with(fields) {
        val profile = value ?: VoiceProfile("", "")
        val id = choice("id", profile.id, "chest", "falsetto")
        val name = text("name", profile.name).ifBlank { if (id == "chest") "Грудной" else "Фальцет" }
        val formants = numbers("formantsHz", profile.formantsHz, 3, 200f..4000f)
        val boom = bool("boom", profile.boom)
        val resonance = bool("resonance", profile.resonance)
        val sibilance = bool("sibilance", profile.sibilance)
        val vocal = bands("vocalBands", profile.vocalBands, StylePresetSerializer::dynamicBandsJson) {
            StylePresetParser.readProfileVocalBands(it)
        }
        val keys = bands("keysBands", profile.keysBands, StylePresetSerializer::unmaskBandsJson) {
            StylePresetParser.readProfileKeysBands(it)
        }
        val clip = text("measuredFromClipId", profile.measuredFromClipId)
        require(clip.none { it == '/' || it == '\\' || it == ':' || it.isISOControl() }) {
            "style.voiceProfile.measuredFromClipId: expected a clip ID"
        }
        VoiceProfile(id, name, formants, boom, resonance, sibilance, vocal, keys, clip)
    }

    private class Fields(
        private val json: JSONObject,
        private val path: String,
        private val warnings: MutableList<String>? = null,
    ) {
        private val reading = warnings != null
        private val known = mutableSetOf<String>()

        private fun field(key: String, value: Any?): Any? {
            known += key
            if (reading) return if (json.has(key)) json.get(key) else value
            if (value != null) json.put(key, value)
            return value
        }

        private fun unknownFields() {
            warnings?.let { list -> json.keys().forEach { if (it !in known) list += "$path.$it: unknown field" } }
        }

        fun bool(key: String, default: Boolean) = field(key, default) as? Boolean ?: invalid(key, "boolean")
        fun text(key: String, default: String) = field(key, default) as? String ?: invalid(key, "string")
        fun optionalText(key: String, default: String?): String? = field(key, default)?.let {
            it as? String ?: invalid(key, "string")
        }

        fun choice(key: String, default: String, vararg choices: String) = text(key, default).also {
            if (it !in choices) invalid(key, choices.joinToString(" | "))
        }

        private fun checkedNumber(key: String, raw: Any?, range: ClosedFloatingPointRange<Float>): Float {
            val number = (raw as? Number)?.toDouble() ?: invalid(key, "number")
            // JSON decimals in the spec use base 10; compare against the authored endpoints.
            if (number !in range.start.toString().toDouble()..range.endInclusive.toString().toDouble() &&
                number != range.start.toDouble() && number != range.endInclusive.toDouble()
            ) invalid(key, "number in $range")
            return number.toFloat().takeIf { it.isFinite() } ?: invalid(key, "finite number")
        }

        fun number(key: String, default: Float, range: ClosedFloatingPointRange<Float>) =
            checkedNumber(key, field(key, default), range)

        fun integer(key: String, default: Int, values: IntRange) = integer(key, default) { it in values }

        fun integer(key: String, default: Int, values: Set<Int>) = integer(key, default) { it in values }

        private fun integer(key: String, default: Int, supported: (Int) -> Boolean): Int {
            val int = exactInteger(key, field(key, default))
            if (!supported(int)) invalid(key, "supported integer")
            return int
        }

        private fun exactInteger(key: String, raw: Any?): Int {
            val number = raw as? Number ?: invalid(key, "integer")
            return try {
                number.toString().toBigDecimalOrNull()?.intValueExact() ?: invalid(key, "integer")
            } catch (_: ArithmeticException) {
                invalid(key, "integer")
            }
        }

        fun optionalIntegers(key: String, values: List<Int>?, allowed: Set<Int>): List<Int>? {
            val raw = field(key, values?.let { JSONArray(it) }) ?: return null
            val array = raw as? JSONArray ?: invalid(key, "array")
            if (array.length() > allowed.size) invalid(key, "a subset of $allowed")
            val result = List(array.length()) { exactInteger("$key[$it]", array.get(it)) }
            if (result.any { it !in allowed } || result.distinct().size != result.size) {
                invalid(key, "a subset of $allowed")
            }
            return result
        }

        fun <T> section(key: String, block: Fields.() -> T): T {
            val child = field(key, JSONObject()) as? JSONObject ?: invalid(key, "object")
            val fields = Fields(child, "$path.$key", warnings)
            return fields.block().also { fields.unknownFields() }
        }

        fun numbers(key: String, values: List<Float>, limit: Int, range: ClosedFloatingPointRange<Float>): List<Float> {
            val array = field(key, JSONArray(values)) as? JSONArray ?: invalid(key, "array")
            if (array.length() > limit) invalid(key, "at most $limit values")
            return List(array.length()) { checkedNumber("$key[$it]", array.get(it), range) }
        }

        fun <T> elements(key: String, values: List<T>, limit: Int, codec: (Fields, T?) -> T): List<T> {
            val array = field(key, JSONArray()) as? JSONArray ?: invalid(key, "array")
            if (!reading) values.forEach { value ->
                val child = JSONObject()
                codec(Fields(child, "$path.$key"), value)
                array.put(child)
            }
            if (array.length() > limit) invalid(key, "at most $limit entries")
            return if (!reading) values else List(array.length()) { index ->
                val child = array.optJSONObject(index) ?: invalid("$key[$index]", "object")
                val fields = Fields(child, "$path.$key[$index]", warnings)
                codec(fields, null).also { fields.unknownFields() }
            }
        }

        fun <T> bands(key: String, values: List<T>, encode: (List<T>) -> JSONArray, decode: (JSONArray) -> List<T>): List<T> {
            val array = field(key, encode(values)) as? JSONArray ?: invalid(key, "array")
            if (array.length() > 3) invalid(key, "at most 3 bands")
            warnings?.let {
                StylePresetParser.warnBandFields(array, "$path.$key", if (key == "vocalBands") "depthDb" else "maxReductionDb", it)
            }
            return decode(array)
        }

        private fun invalid(key: String, expected: String): Nothing =
            throw IllegalArgumentException("$path.$key: expected $expected")
    }
}
