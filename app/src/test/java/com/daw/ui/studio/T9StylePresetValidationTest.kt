package com.daw.ui.studio

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class T9StylePresetValidationTest {

    @Test
    fun nativePayloadPreservesInactiveBandsAndAllComponents() {
        val preset = requireNotNull(StylePresetParser.parse(
            """{"schemaVersion":4,"presetName":"T","style":{"vocalDynamicEq":{"bands":[{"isActive":false},{"isActive":true}]},"synthUnmasking":{"bands":[{"isActive":false}]},"smartReverb":{"wetGainDb":-9}}}""",
        ).preset)
        val payload = preset.toNativePayload()
        assertEquals(16, payload.dynamicBands.size)
        assertEquals(0f, payload.dynamicBands[7], 0f)
        assertEquals(1f, payload.dynamicBands[15], 0f)
        assertEquals(0f, payload.unmaskBands[7], 0f)
        assertEquals(-9f, payload.reverb[9], 0f)
    }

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
        val trailing = StylePresetParser.parse("""{"schemaVersion":4,"presetName":"x","style":{}}{}""")
        assertNull(trailing.preset)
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
    fun unmaskingRangesFollowSpec012() {
        val outOfRange = StylePresetParser.parse(
            """{"schemaVersion":4,"presetName":"X","style":{"synthUnmasking":{"bands":[{"frequencyHz":199,"q":0.49,"ratio":0.99,"attackMs":0.49,"releaseMs":4.99,"maxReductionDb":-18.01}]}}}""",
        )
        assertNull(outOfRange.preset)
        assertEquals(6, outOfRange.errors.size)

        val inclusiveBoundaries = StylePresetParser.parse(
            """{"schemaVersion":4,"presetName":"X","style":{"synthUnmasking":{"bands":[{"frequencyHz":200,"q":0.5,"ratio":1,"attackMs":0.5,"releaseMs":5,"maxReductionDb":-18},{"frequencyHz":8000,"q":10,"ratio":20,"attackMs":200,"releaseMs":1000,"maxReductionDb":0}]}}}""",
        )
        assertTrue(inclusiveBoundaries.errors.toString(), inclusiveBoundaries.errors.isEmpty())
        assertNotNull(inclusiveBoundaries.preset)
    }

    @Test
    fun programmaticUnmaskingModelsUseTheSameRangesAsJson() {
        val preset = StylePresetParser.parse(
            """{"schemaVersion":4,"presetName":"X","style":{"synthUnmasking":{"bands":[{}]}}}""",
        ).getOrThrow()
        val band = preset.unmaskingBands.single()
        for (invalid in listOf(
            band.copy(frequencyHz = 8001f), band.copy(q = 10.01f),
            band.copy(ratio = 0.99f), band.copy(attackMs = 0.49f),
            band.copy(releaseMs = 1001f), band.copy(maxReductionDb = -18.01f),
            band.copy(frequencyHz = Float.NaN), band.copy(q = Float.POSITIVE_INFINITY),
        )) {
            assertTrue(invalid.toString(), !StylePresetParser.validate(preset.copy(unmaskingBands = listOf(invalid))))
        }
    }

    @Test
    fun staticCarveUsesSpec012StaticGainLimit() {
        fun parse(gain: String) = StylePresetParser.parse(
            """{"schemaVersion":4,"presetName":"X","style":{"synthUnmasking":{"mode":"static_carve","bands":[{"maxReductionDb":$gain}]}}}""",
        )
        assertNull(parse("-12.01").preset)
        assertNotNull(parse("-12").preset)
    }

    @Test
    fun unmaskingRejectsMalformedFieldTypesAndUnknownModes() {
        val cases = listOf(
            """"mode":0""" to "mode",
            """"mode":"off"""" to "mode",
            """"bands":{}""" to "bands",
            """"bands":[null]""" to "bands[0]",
            """"bands":[{"isActive":"false"}]""" to "isActive",
            """"bands":[{"frequencyHz":1e1000}]""" to "frequencyHz",
            """"vocalFormants":[720.5]""" to "vocalFormants[0]",
            """"vocalFormants":[720,720,720,720,720,720,720]""" to "vocalFormants",
        )
        for ((fields, field) in cases) {
            val result = StylePresetParser.parse(
                """{"schemaVersion":4,"presetName":"X","style":{"synthUnmasking":{$fields}}}""",
            )
            assertNull(fields, result.preset)
            assertTrue(result.errors.toString(), result.errors.any { field in it })
        }
    }

    @Test
    fun unmaskingRejectsOverCapacityAndInvalidFinalBand() {
        for ((bands, expected) in listOf(
            List(7) { "{}" } to "at most 6",
            (List(5) { "{}" } + """{"isActive":1}""") to "bands[5].isActive",
        )) {
            val result = StylePresetParser.parse(
                """{"schemaVersion":4,"presetName":"X","style":{"synthUnmasking":{"bands":[${bands.joinToString()}]}}}""",
            )
            assertNull(result.preset)
            assertTrue(result.errors.toString(), result.errors.any { expected in it })
        }
    }

    @Test
    fun wrongSchemaVersion() {
        val json = """{"schemaVersion":3,"presetName":"X","style":{}}"""
        val r = StylePresetParser.parse(json)
        assertTrue(r.errors.isNotEmpty())
        assertNull(r.preset)
    }

    @Test
    fun fractionalSchemaVersionRejected() {
        val r = StylePresetParser.parse("""{"schemaVersion":4.5,"presetName":"X","style":{}}""")
        assertTrue(r.errors.any { it.contains("schemaVersion") && it.contains("integer 4") })
        assertNull(r.preset)
    }

    @Test
    fun arraysOverNativeCapacityRejectedWithoutTruncation() {
        val bands = (0..8).joinToString(",") { """{"frequencyHz":${100 + it}}""" }
        val r = StylePresetParser.parse(
            """{"schemaVersion":4,"presetName":"X","style":{"vocalDynamicEq":{"bands":[$bands]}}}""",
        )
        assertTrue(r.errors.any { it.contains("vocalDynamicEq.bands") && it.contains("at most 8") })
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
