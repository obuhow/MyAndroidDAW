package com.daw.ui.studio

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class VoiceProfileNativeBandsTest {
    @Test
    fun transportUsesIdentityNotListOrderAndDoesNotInventAutoOrCalibration() {
        val chest = VoiceProfile("chest", "Chest", vocalBands = listOf(StyleBand(frequencyHz = 700f)))
        val falsetto = VoiceProfile("falsetto", "Air", keysBands = listOf(StyleUnmaskBand(frequencyHz = 2000f)))
        val authored = PresetVoiceProfiles("falsetto", listOf(falsetto, chest))
        val bands = authored.toNativeBands()
        assertEquals(3, bands.presentMask)
        assertEquals(2, bands.active)
        assertEquals(0, bands.mode)
        assertArrayEquals(floatArrayOf(700f, 2f, -18f, 3f, 5f, 50f, -6f, 1f), bands.chestVocal, 0f)
        assertEquals(0, bands.chestKeys.size)
        assertEquals(0, bands.falsettoVocal.size)
        assertEquals(2000f, bands.falsettoKeys[0], 0f)
        assertEquals(0, authored.copy(active = null).toNativeBands().active)
        val disabled = M5StyleSettings(voiceProfile = authored).sessionConfiguration()
        assertEquals(false, disabled.enabled)
        assertEquals(authored, disabled.voiceProfiles)
        val roundTrip = StylePresetParser.parse(StylePresetSerializer.toJson(
            StylePreset(presetName = "Profiles", m5 = M5StyleSettings(voiceProfile = authored)),
        )).getOrThrow()
        assertEquals(authored, roundTrip.m5.voiceProfile)
        val unspecified = authored.copy(active = null)
        assertEquals(unspecified, StylePresetParser.parse(StylePresetSerializer.toJson(
            StylePreset(presetName = "Unspecified", m5 = M5StyleSettings(voiceProfile = unspecified)),
        )).getOrThrow().m5.voiceProfile)
    }

    @Test
    fun rejectsUnknownDuplicateMissingSelectionAndOversizedBands() {
        val chest = VoiceProfile("chest", "Chest")
        for (invalid in listOf(
            PresetVoiceProfiles("falsetto", listOf(chest)),
            PresetVoiceProfiles(profiles = listOf(chest, chest)),
            PresetVoiceProfiles(profiles = listOf(chest.copy(id = "unknown"))),
            PresetVoiceProfiles(profiles = listOf(chest.copy(vocalBands = List(9) { StyleBand() }))),
            PresetVoiceProfiles(profiles = listOf(chest.copy(keysBands = List(7) { StyleUnmaskBand() }))),
            PresetVoiceProfiles(mode = "implicit-auto"),
        )) assertThrows(IllegalArgumentException::class.java) { invalid.toNativeBands() }
    }

    @Test
    fun explicitAutoRoundTripsWithoutInventingCalibrationOrManualSelection() {
        val auto = PresetVoiceProfiles(mode = "auto")
        val preset = StylePreset(presetName = "Auto intent", m5 = M5StyleSettings(voiceProfile = auto))
        val json = StylePresetSerializer.toJson(preset)
        val restored = StylePresetParser.parse(json).getOrThrow().m5.voiceProfile
        assertEquals(auto, restored)
        assertEquals(1, restored.toNativeBands().mode)
        assertEquals(0, restored.toNativeBands().presentMask)
        assertEquals(0, restored.toNativeBands().active)
        val retainedManual = PresetVoiceProfiles("chest", listOf(VoiceProfile("chest", "Chest")), "auto")
        assertEquals(1, retainedManual.toNativeBands().mode)
        assertEquals(1, retainedManual.toNativeBands().active)
        json.getJSONObject("style").getJSONObject("voiceProfile").remove("mode")
        assertEquals("manual", StylePresetParser.parse(json).getOrThrow().m5.voiceProfile.mode)
        json.getJSONObject("style").getJSONObject("voiceProfile").put("mode", "implicit-auto")
        assertEquals(false, StylePresetParser.parse(json).isValid)
    }
}
