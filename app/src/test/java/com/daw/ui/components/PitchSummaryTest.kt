package com.daw.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PitchSummaryTest {
    private fun frame(
        index: Long,
        midi: Int,
        cents: Float,
        confidence: Float,
        voiced: Boolean = true,
    ) = PitchFrame(
        frameIndex = index,
        voiced = voiced,
        freqHz = 440f,
        midiNote = midi,
        cents = cents,
        confidence = confidence,
    )

    @Test
    fun mpmAndYinUseTheirOwnConfidenceGates() {
        val frames = listOf(
            frame(0, 60, 0f, 0.9f), // both
            frame(1, 62, 0f, 0.7f), // YIN only
            frame(2, 64, 0f, 0.5f), // neither
            frame(3, 66, 0f, 0.95f, voiced = false), // never
        )

        assertEquals(1, confidentPitchFrames(frames, isMpm = true).size)
        assertEquals(2, confidentPitchFrames(frames, isMpm = false).size)
    }

    @Test
    fun summaryIsEmptyWithoutFrames() {
        val summary = summarizePitch(emptyList())

        assertFalse(summary.hasData)
        assertEquals(0, summary.inTunePct)
    }

    @Test
    fun percentilesIgnoreASingleOutlier() {
        val frames = List(99) { frame(it.toLong(), 60, 0f, 0.9f) } +
            frame(99, 30, 0f, 0.9f)
        val summary = summarizePitch(frames)

        assertEquals(60, summary.minNote)
        assertEquals(60, summary.maxNote)
    }

    @Test
    fun inTuneAndMeanDeviationUseAbsoluteCents() {
        val frames = listOf(
            frame(0, 60, 0f, 0.9f),
            frame(1, 60, 10f, 0.9f),
            frame(2, 60, 30f, 0.9f),
            frame(3, 60, -40f, 0.9f),
        )
        val summary = summarizePitch(frames)

        assertTrue(summary.hasData)
        assertEquals(50, summary.inTunePct) // |0| and |10| are within ±15 ¢
        assertEquals(20f, summary.meanAbsCents, 1e-4f)
    }
}
