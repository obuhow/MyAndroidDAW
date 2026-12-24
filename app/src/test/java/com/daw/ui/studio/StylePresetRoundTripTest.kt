package com.daw.ui.studio

import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * Spec 014 §9: round-trip of the style preset JSON document itself.
 *
 * The contract is semantic, not byte-for-byte: formatting and key order are
 * irrelevant, unknown fields are ignored by the parser by contract and may be
 * lost. What must survive is every known v4 field, band/formant order and the
 * production payload built from the model.
 */
class StylePresetRoundTripTest {

    private fun readPreset(file: String): String {
        val candidates = listOf(
            "app/src/main/assets/presets/style/$file.json",
            "src/main/assets/presets/style/$file.json",
        )
        for (c in candidates) {
            val f = File(c)
            if (f.exists()) return f.readText()
        }
        return File("src/main/assets/presets/style/$file.json").readText()
    }

    private fun parse(json: String): StylePreset =
        StylePresetParser.parse(json).getOrThrow()

    private fun roundTrip(json: String): Pair<StylePreset, StylePreset> {
        val original = parse(json)
        val serialized = StylePresetSerializer.serializeToString(original)
        val reparsed = parse(serialized)
        return original to reparsed
    }

    /** The payload actually handed to JNI when a preset is applied. */
    private fun assertSameProductionPayload(expected: StylePreset, actual: StylePreset) {
        val a = expected.toNativePayload()
        val b = actual.toNativePayload()
        assertEquals(a.dynamicEnabled, b.dynamicEnabled)
        assertEquals(a.unmaskEnabled, b.unmaskEnabled)
        assertEquals(a.unmaskMode, b.unmaskMode)
        assertEquals(a.reverbEnabled, b.reverbEnabled)
        assertArrayEquals(a.dynamicBands, b.dynamicBands, 0f)
        assertArrayEquals(a.unmaskBands, b.unmaskBands, 0f)
        assertArrayEquals(a.reverb, b.reverb, 0f)
    }

    private fun assertFullRoundTrip(json: String): Pair<StylePreset, StylePreset> {
        val (original, reparsed) = roundTrip(json)
        assertEquals(original, reparsed)
        assertSameProductionPayload(original, reparsed)
        return original to reparsed
    }

    @Test
    fun factoryPresetsRoundTrip() {
        for (file in listOf("dry_punchy", "intimate_vocal", "vintage_warmth", "wide_ambient")) {
            val fixture = readPreset(file)
            assertEquals(4, JSONObject(fixture).getInt("schemaVersion"))
            val (original, _) = assertFullRoundTrip(fixture)
            assertEquals(STYLE_PRESET_SCHEMA_VERSION, original.schemaVersion)
            assertEquals(M5StyleSettings(), original.m5)
            assertTrue("$file presetName", original.presetName.isNotBlank())
        }
    }

    @Test
    fun m5FactoryPresetsRoundTripWithoutCalibrationPayload() {
        for (file in listOf("chest_felt", "falsetto_air", "ghost_duet", "bellows_room")) {
            val fixture = readPreset(file)
            assertEquals(5, JSONObject(fixture).getInt("schemaVersion"))
            val (original, reparsed) = assertFullRoundTrip(fixture)
            assertTrue(original.m5.adaptiveAcoustics.enabled)
            assertFalse(JSONObject(fixture).has("m5VoiceCalibration"))
            assertFalse(JSONObject(fixture).getJSONObject("style").has("m5VoiceCalibration"))
            assertEquals(original, reparsed)
        }
    }

    @Test
    fun serializerEmitsEveryKnownV4Field() {
        val preset = parse(readPreset("dry_punchy"))
        val json = StylePresetSerializer.serialize(preset)
        for (key in listOf("schemaVersion", "presetName", "author", "description", "createdAt", "style")) {
            assertTrue("missing $key", json.has(key))
        }
        val style = json.getJSONObject("style")
        val vde = style.getJSONObject("vocalDynamicEq")
        assertTrue(vde.has("enabled") && vde.has("bands"))
        for (i in 0 until vde.getJSONArray("bands").length()) {
            val band = vde.getJSONArray("bands").getJSONObject(i)
            for (key in listOf(
                "frequencyHz", "q", "thresholdDb", "ratio", "attackMs",
                "releaseMs", "depthDb", "isActive",
            )) assertTrue("vocal band $i missing $key", band.has(key))
        }
        val su = style.getJSONObject("synthUnmasking")
        assertTrue(su.has("enabled") && su.has("mode") && su.has("vocalFormants") && su.has("bands"))
        for (i in 0 until su.getJSONArray("bands").length()) {
            val band = su.getJSONArray("bands").getJSONObject(i)
            for (key in listOf(
                "frequencyHz", "q", "thresholdDb", "ratio", "attackMs",
                "releaseMs", "maxReductionDb", "isActive",
            )) assertTrue("unmask band $i missing $key", band.has(key))
        }
        val reverb = style.getJSONObject("smartReverb")
        for (key in listOf(
            "enabled", "wetHpfFreqHz", "wetLpfFreqHz", "preDelayMs", "duckThresholdDb",
            "duckRatio", "duckAttackMs", "duckReleaseMs", "decayTime", "damping",
            "wetGainDb", "dryGainDb",
        )) assertTrue("reverb missing $key", reverb.has(key))
    }

    @Test
    fun wideAmbientWetGainPlus2() {
        val p = parse(readPreset("wide_ambient"))
        assertEquals(2f, p.smartReverb.wetGainDb, 0f)
        val (original, reparsed) = assertFullRoundTrip(readPreset("wide_ambient"))
        assertEquals(2f, original.smartReverb.wetGainDb, 0f)
        assertEquals(2f, reparsed.smartReverb.wetGainDb, 0f)
    }

    @Test
    fun mixedActiveBandsRoundTrip() {
        val json = """{"schemaVersion":4,"presetName":"M","style":{"vocalDynamicEq":{"bands":[{"isActive":false},{"isActive":true}]},"synthUnmasking":{"mode":"sidechain_dynamic","bands":[{"isActive":true},{"isActive":false}]}}}"""
        val (original, reparsed) = assertFullRoundTrip(json)
        assertEquals(listOf(false, true), original.vocalDynamicEqBands.map { it.isActive })
        assertEquals(listOf(false, true), reparsed.vocalDynamicEqBands.map { it.isActive })
        assertEquals(listOf(true, false), original.unmaskingBands.map { it.isActive })
        assertEquals(listOf(true, false), reparsed.unmaskingBands.map { it.isActive })
    }

    @Test
    fun bothUnmaskingModesRoundTrip() {
        for (mode in listOf("static_carve", "sidechain_dynamic")) {
            val json = """{"schemaVersion":4,"presetName":"M","style":{"synthUnmasking":{"mode":"$mode","bands":[{"maxReductionDb":-3}]}}}"""
            val (original, reparsed) = assertFullRoundTrip(json)
            assertEquals(mode, original.unmaskingMode)
            assertEquals(mode, reparsed.unmaskingMode)
            val expectedMode = if (mode == "static_carve") 1 else 2
            assertEquals(expectedMode, reparsed.toNativePayload().unmaskMode)
        }
    }

    @Test
    fun bandAndFormantOrderPreserved() {
        val json = """{"schemaVersion":4,"presetName":"O","style":{"vocalDynamicEq":{"bands":[{"frequencyHz":3000},{"frequencyHz":150},{"frequencyHz":600}]},"synthUnmasking":{"mode":"sidechain_dynamic","vocalFormants":[2650,720,1240],"bands":[{"frequencyHz":2650},{"frequencyHz":720}]}}}"""
        val (original, reparsed) = assertFullRoundTrip(json)
        val bandOrder = listOf(3000f, 150f, 600f)
        assertEquals(bandOrder, original.vocalDynamicEqBands.map { it.frequencyHz })
        assertEquals(bandOrder, reparsed.vocalDynamicEqBands.map { it.frequencyHz })
        val unmaskOrder = listOf(2650f, 720f)
        assertEquals(unmaskOrder, original.unmaskingBands.map { it.frequencyHz })
        assertEquals(unmaskOrder, reparsed.unmaskingBands.map { it.frequencyHz })
        val formants = listOf(2650, 720, 1240)
        assertEquals(formants, original.vocalFormants)
        assertEquals(formants, reparsed.vocalFormants)
    }

    @Test
    fun metadataPreserved() {
        val json = """{"schemaVersion":4,"presetName":"Meta","author":"Автор","description":"Описание","createdAt":"2026-12-02T14:30:00Z","style":{}}"""
        val (original, reparsed) = assertFullRoundTrip(json)
        assertEquals("Meta", reparsed.presetName)
        assertEquals("Автор", reparsed.author)
        assertEquals("Описание", reparsed.description)
        assertEquals("2026-12-02T14:30:00Z", reparsed.createdAt)
        assertEquals(original, reparsed)
    }

    @Test
    fun unicodeAndEscapingRoundTrip() {
        val name = "Пресет \"тест\" \\\\ slash\nnewline"
        val desc = "Строка с unicode: café 日本語 🎛"
        val json = JSONObject()
            .put("schemaVersion", 4)
            .put("presetName", name)
            .put("description", desc)
            .put("style", JSONObject())
            .toString()
        val (_, reparsed) = assertFullRoundTrip(json)
        assertEquals(name, reparsed.presetName)
        assertEquals(desc, reparsed.description)
    }

    @Test
    fun boundaryValuesRoundTrip() {
        val json = """
        {"schemaVersion":4,"presetName":"B","style":{
          "vocalDynamicEq":{"bands":[{"frequencyHz":20,"q":0.1,"thresholdDb":-60,"ratio":0.1,"attackMs":0.1,"releaseMs":1,"depthDb":-24,"isActive":true}]},
          "synthUnmasking":{"mode":"static_carve","bands":[{"frequencyHz":200,"q":0.5,"thresholdDb":-60,"ratio":1,"attackMs":0.5,"releaseMs":5,"maxReductionDb":-12,"isActive":true}]},
          "smartReverb":{"wetHpfFreqHz":20,"wetLpfFreqHz":20000,"preDelayMs":0,"duckThresholdDb":-60,"duckRatio":0.1,"duckAttackMs":0.1,"duckReleaseMs":1,"decayTime":0.1,"damping":0,"wetGainDb":-60,"dryGainDb":12}
        }}
        """.trimIndent()
        assertFullRoundTrip(json)
    }

    @Test
    fun missingOptionalFieldsUseDefaults() {
        val (original, reparsed) = assertFullRoundTrip("""{"schemaVersion":4,"presetName":"D","style":{}}""")
        assertEquals("", original.author)
        assertEquals("", original.createdAt)
        assertTrue(original.vocalDynamicEqEnabled)
        assertTrue(original.unmaskingEnabled)
        assertEquals("sidechain_dynamic", original.unmaskingMode)
        assertTrue(original.smartReverb.enabled)
        assertEquals(original, reparsed)
    }

    @Test
    fun disabledSectionsRoundTrip() {
        val json = """{"schemaVersion":4,"presetName":"Off","style":{"vocalDynamicEq":{"enabled":false},"synthUnmasking":{"enabled":false,"mode":"static_carve"},"smartReverb":{"enabled":false}}}"""
        val (original, reparsed) = assertFullRoundTrip(json)
        assertFalse(reparsed.vocalDynamicEqEnabled)
        assertFalse(reparsed.unmaskingEnabled)
        assertFalse(reparsed.smartReverb.enabled)
        assertFalse(reparsed.toNativePayload().dynamicEnabled)
        assertFalse(reparsed.toNativePayload().unmaskEnabled)
        assertFalse(reparsed.toNativePayload().reverbEnabled)
        assertEquals(original, reparsed)
    }

    @Test
    fun unknownFieldsAreIgnoredAndMayBeLost() {
        // Contract from Spec 014 §5: unknown fields are ignored. They are not
        // part of the model and therefore do not survive the round-trip.
        val json = """{"schemaVersion":4,"presetName":"U","futureTop":true,"style":{"futureStyle":1,"vocalDynamicEq":{"enabled":true,"bands":[],"futureBand":2},"synthUnmasking":{"mode":"sidechain_dynamic"},"smartReverb":{"futureReverb":3}}}"""
        val original = parse(json)
        val serialized = StylePresetSerializer.serialize(original)
        assertFalse(serialized.has("futureTop"))
        val style = serialized.getJSONObject("style")
        assertFalse(style.has("futureStyle"))
        assertFalse(style.getJSONObject("vocalDynamicEq").has("futureBand"))
        assertFalse(style.getJSONObject("smartReverb").has("futureReverb"))
        val reparsed = parse(serialized.toString())
        assertEquals(original, reparsed)
        assertSameProductionPayload(original, reparsed)
    }

    @Test
    fun invalidModelRejected() {
        val invalidModels = listOf(
            StylePreset(presetName = "", schemaVersion = 3),
            StylePreset(presetName = "x", schemaVersion = 6),
            StylePreset(presetName = "x", smartReverb = StyleSmartReverb(wetGainDb = Float.NaN)),
            StylePreset(presetName = "x", vocalDynamicEqBands = listOf(StyleBand(frequencyHz = 10f))),
            StylePreset(presetName = "x", unmaskingBands = listOf(StyleUnmaskBand(maxReductionDb = 5f))),
        )
        for (invalid in invalidModels) {
            assertFalse(StylePresetParser.validate(invalid))
            assertNull(StylePresetSerializer.serializeOrNull(invalid))
            try {
                StylePresetSerializer.serialize(invalid)
                throw AssertionError("expected IllegalArgumentException for $invalid")
            } catch (e: IllegalArgumentException) {
                // expected: no invalid document may be produced
            }
        }
    }

    @Test
    fun validModelAlwaysSerializesToParsableJson() {
        val preset = parse(readPreset("intimate_vocal"))
        val text = StylePresetSerializer.serializeToString(preset)
        val result = StylePresetParser.parse(text)
        assertTrue(result.isValid)
        assertNotNull(result.preset)
    }
}
