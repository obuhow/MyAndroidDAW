package com.daw.ui.studio

import com.daw.ui.components.m5StatusText
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Test

class ProjectVoiceSectionsTest {
    private val sections = listOf(ProjectVoiceSection(0, 100, "chest"),
        ProjectVoiceSection(100, Long.MAX_VALUE, "falsetto"))

    @Test
    fun exactInt64AdjacentIntervalsRoundTripAndStayOutsidePortableStyle() {
        val json = JSONObject().also { it.writeVoiceSections(sections) }
        assertEquals(sections, JSONObject(json.toString()).readVoiceSections())
        assertArrayEquals(longArrayOf(0, 100, 1, 100, Long.MAX_VALUE, 2), sections.toNativeVoiceSections())
        assertEquals(emptyList<ProjectVoiceSection>(), JSONObject().readVoiceSections())
        val state = ProjectSnapshot(emptyList(), emptyList(), 120.0, TimeSignatureUi(4, 4), 0f,
            voiceSections = sections)
        val preset = StylePresetSerializer.toJson(state.styleForSave().copy(presetName = "Portable")).toString()
        assertFalse(preset.contains("voiceProfileSections"))
        assertFalse(preset.contains("startSample"))
        assertEquals(sections, state.withoutStylePreset().voiceSections)
        assertEquals("M5 выключен", m5StatusText(M5StyleSettings(), null,
            M5SessionConfiguration(voiceSections = sections)))
    }

    @Test
    fun invalidGeometryIdentityOrderAndCountAreRejected() {
        for (invalid in listOf(
            listOf(ProjectVoiceSection(-1, 100, "chest")),
            listOf(ProjectVoiceSection(1, 1, "chest")),
            listOf(ProjectVoiceSection(2, 1, "chest")),
            listOf(ProjectVoiceSection(0, 1, "auto")),
            listOf(ProjectVoiceSection(0, 10, "chest"), ProjectVoiceSection(9, 20, "falsetto")),
            sections.reversed(),
            List(MAX_VOICE_SECTIONS + 1) { ProjectVoiceSection(it.toLong(), it + 1L, "chest") },
        )) {
            assertThrows(IllegalArgumentException::class.java) { invalid.toNativeVoiceSections() }
            assertThrows(IllegalArgumentException::class.java) { JSONObject().writeVoiceSections(invalid) }
        }
        val limit = List(MAX_VOICE_SECTIONS) { ProjectVoiceSection(it.toLong(), it + 1L, "chest") }
        assertEquals(limit, JSONObject().also { it.writeVoiceSections(limit) }.readVoiceSections())
    }

    @Test
    fun malformedJsonDoesNotCoerceSamplePositions() {
        for (value in listOf<Any>(1.5, 1.0, "1", true, JSONObject.NULL)) {
            val record = JSONObject().put("startSample", value).put("endSample", 10).put("profile", "chest")
            val json = JSONObject().put("voiceProfileSections", JSONArray().put(record))
            assertThrows(IllegalArgumentException::class.java) { json.readVoiceSections() }
        }
        for (value in listOf<Any>(JSONObject.NULL, "[]", JSONObject())) {
            val json = JSONObject().put("voiceProfileSections", value)
            assertThrows(Exception::class.java) { json.readVoiceSections() }
        }
    }
}
