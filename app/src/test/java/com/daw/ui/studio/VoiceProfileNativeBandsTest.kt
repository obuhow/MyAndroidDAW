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
        )) assertThrows(IllegalArgumentException::class.java) { invalid.toNativeBands() }
    }
}
