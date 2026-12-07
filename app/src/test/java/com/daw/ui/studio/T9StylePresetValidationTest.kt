package com.daw.ui.studio

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class T9StylePresetValidationTest {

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

    @Test
    fun brokenJsonInvalid() {
        val r1 = StylePresetParser.parse("{")
        assertTrue(r1.errors.isNotEmpty())
        assertNull(r1.preset)
        val r2 = StylePresetParser.parse("""{"schemaVersion":4,"presetName":"x","style":{}}""")
        // extra bracket via string parse
        val r3 = StylePresetParser.parse("{{}")
        assertTrue(r3.errors.isNotEmpty())
        assertNull(r3.preset)
    }

    @Test
    fun typeErrorStringInsteadOfNumber() {
        val json = """
        {
          "schemaVersion": 4,
          "presetName": "X",
          "style": {
            "vocalDynamicEq": { "enabled": true, "bands": [ { "frequencyHz": "100" } ] }
          }
        }
        """.trimIndent()
        val r = StylePresetParser.parse(json)
        assertTrue(r.errors.isNotEmpty())
        assertNull(r.preset)
    }

    @Test
    fun typeErrorNumberInsteadOfBoolean() {
        val json = """
        {
          "schemaVersion": 4,
          "presetName": "X",
          "style": {
            "vocalDynamicEq": { "enabled": 1, "bands": [] }
          }
        }
        """.trimIndent()
        val r = StylePresetParser.parse(json)
        assertTrue(r.errors.isNotEmpty())
        assertNull(r.preset)
    }

    @Test
    fun rangeErrorsThree() {
        val json = """
        {
          "schemaVersion": 4,
          "presetName": "X",
          "style": {
            "vocalDynamicEq": { "enabled": true, "bands": [ { "frequencyHz": 0, "ratio": 100 } ] },
            "smartReverb": { "decayTime": 99 }
          }
        }
        """.trimIndent()
        val r = StylePresetParser.parse(json)
        assertEquals(3, r.errors.size)
        assertNull(r.preset)
    }

    @Test
    fun wrongSchemaVersion() {
        val json = """{"schemaVersion":3,"presetName":"X","style":{}}"""
        val r = StylePresetParser.parse(json)
        assertTrue(r.errors.isNotEmpty())
        assertNull(r.preset)
    }

    @Test
    fun unknownFieldValid() {
        val json = """
        {
          "schemaVersion": 4,
          "presetName": "X",
          "style": {},
          "foo": 123,
          "bar": "baz"
        }
        """.trimIndent()
        val r = StylePresetParser.parse(json)
        assertTrue(r.errors.isEmpty())
        assertNotNull(r.preset)
    }

    @Test
    fun factoryPresetsValid() {
        val wetLevels = mapOf(
            "dry_punchy" to -20f,
            "intimate_vocal" to -7f,
            "vintage_warmth" to -3f,
            "wide_ambient" to 2f,
        )
        for ((name, wetGainDb) in wetLevels) {
            val json = readPreset(name)
            val result = StylePresetParser.parse(org.json.JSONObject(json))
            assertTrue(result.errors.isEmpty())
            assertNotNull(result.preset)
            val reverb = requireNotNull(result.preset).smartReverb
            assertEquals(wetGainDb, reverb.wetGainDb, 0f)
            assertEquals(name != "dry_punchy", reverb.enabled)
        }
    }

    @Test
    fun applyInvalidDoesNotChangeState() {
        val json = """
        {
          "schemaVersion": 4,
          "presetName": "BadPreset",
          "style": { "smartReverb": { "decayTime": 99 } }
        }
        """.trimIndent()
        var calls = 0
        val err = StylePresetParser.applyIfValid(json, { calls++ })
        assertNotNull(err)
        assertTrue(err!!.contains("Пресет не применён: BadPreset."))
        assertEquals(0, calls)
    }
}
