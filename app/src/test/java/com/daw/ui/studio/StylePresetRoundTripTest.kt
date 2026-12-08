package com.daw.ui.studio

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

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

    private fun assertRoundTrip(file: String) {
        val originalText = readPreset(file)
        val original = StylePresetParser.parse(originalText).preset
        assertNotNull(original)
        val serialized = StylePresetSerializer.serialize(original!!)
        val reparsed = StylePresetParser.parse(serialized.toString()).preset
        assertNotNull(reparsed)
        assertEquals(original, reparsed)
        // payload equality
        assertEquals(original.toNativePayload().dynamicBands.toList(), reparsed!!.toNativePayload().dynamicBands.toList())
        assertEquals(original.toNativePayload().unmaskBands.toList(), reparsed.toNativePayload().unmaskBands.toList())
        assertEquals(original.toNativePayload().reverb.toList(), reparsed.toNativePayload().reverb.toList())
    }

    @Test
    fun factoryPresetsRoundTrip() {
        assertRoundTrip("dry_punchy")
        assertRoundTrip("intimate_vocal")
        assertRoundTrip("vintage_warmth")
        assertRoundTrip("wide_ambient")
    }

    @Test
    fun wideAmbientWetGainPlus2() {
        val p = StylePresetParser.parse(readPreset("wide_ambient")).preset!!
        assertEquals(2f, p.smartReverb.wetGainDb, 0f)
        val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
        assertEquals(2f, rt.smartReverb.wetGainDb, 0f)
    }

    @Test
    fun mixedActiveBandsRoundTrip() {
        val json = """{"schemaVersion":4,"presetName":"M","style":{"vocalDynamicEq":{"bands":[{"isActive":false},{"isActive":true}]},"synthUnmasking":{"mode":"sidechain_dynamic","bands":[{"isActive":true},{"isActive":false}]}}}"""
        val p = StylePresetParser.parse(json).preset!!
        val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
        assertEquals(p.vocalDynamicEqBands.map { it.isActive }, rt.vocalDynamicEqBands.map { it.isActive })
        assertEquals(p.unmaskingBands.map { it.isActive }, rt.unmaskingBands.map { it.isActive })
    }

    @Test
    fun bothUnmaskingModesRoundTrip() {
        for (mode in listOf("static_carve", "sidechain_dynamic")) {
            val json = """{"schemaVersion":4,"presetName":"M","style":{"synthUnmasking":{"mode":"$mode","bands":[{"maxReductionDb":-3}]}}}"""
            val p = StylePresetParser.parse(json).preset!!
            val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
            assertEquals(mode, rt.unmaskingMode)
        }
    }

    @Test
    fun formantOrderPreserved() {
        val json = """{"schemaVersion":4,"presetName":"M","style":{"synthUnmasking":{"vocalFormants":[720,1240,2650]}}}"""
        val p = StylePresetParser.parse(json).preset!!
        val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
        assertEquals(listOf(720, 1240, 2650), rt.vocalFormants)
    }

    @Test
    fun unicodeAndEscapingRoundTrip() {
        val name = "Пресет \"тест\" \\\\ slash"
        val desc = "Строка с unicode: café"
        val json = JSONObject()
            .put("schemaVersion", 4)
            .put("presetName", name)
            .put("description", desc)
            .put("style", JSONObject())
            .toString()
        val p = StylePresetParser.parse(json).preset!!
        val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
        assertEquals(name, rt.presetName)
        assertEquals(desc, rt.description)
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
        val p = StylePresetParser.parse(json).preset!!
        val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
        assertEquals(p, rt)
    }

    @Test
    fun missingOptionalFieldsDefaults() {
        val json = """{"schemaVersion":4,"presetName":"D","style":{}}"""
        val p = StylePresetParser.parse(json).preset!!
        val rt = StylePresetParser.parse(StylePresetSerializer.serialize(p).toString()).preset!!
        assertEquals(p, rt)
    }

    @Test
    fun invalidModelRejected() {
        val invalid = StylePreset(presetName = "", schemaVersion = 3)
        assertNull(StylePresetSerializer.serializeOrNull(invalid))
        try {
            StylePresetSerializer.serialize(invalid)
            throw AssertionError("expected exception")
        } catch (e: IllegalArgumentException) {
            // ok
        }
    }
}
