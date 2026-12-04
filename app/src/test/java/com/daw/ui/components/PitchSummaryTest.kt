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

    @Test
    fun meanDeviationIsSigned() {
        // O4: the mean keeps its sign — positive is sung sharp, negative flat.
        val sharp = summarizePitch(
            listOf(frame(0, 60, 20f, 0.9f), frame(1, 60, 10f, 0.9f)),
        )
        val flat = summarizePitch(
            listOf(frame(0, 60, -20f, 0.9f), frame(1, 60, -10f, 0.9f)),
        )

        assertEquals(15f, sharp.meanCents, 1e-4f)
        assertEquals(-15f, flat.meanCents, 1e-4f)
    }

    @Test
    fun robustPitchRangeIgnoresFarOutliers() {
        // N3: a take mostly around C3 (48) with a few detections at F#6 (90)
        // must not stretch the roll over three octaves.
        val frames = List(60) { frame(it.toLong(), 48, 0f, 0.9f) } +
            listOf(
                frame(60, 90, 0f, 0.9f),
                frame(61, 89, 0f, 0.9f),
                frame(62, 91, 0f, 0.9f),
            )
        val range = robustPitchRange(frames)

        requireNotNull(range)
        assertTrue(range.first >= 42)
        assertTrue(range.last <= 54)
        assertTrue(range.last - range.first <= 12)
    }

    @Test
    fun robustPitchRangeKeepsTheRealMelodySpan() {
        // A normal take spanning C4..G4 keeps its full range plus ±3 headroom.
        val frames = List(40) { frame(it.toLong(), 60 + (it % 8), 0f, 0.9f) }
        val range = robustPitchRange(frames)

        requireNotNull(range)
        assertEquals(57, range.first)
        assertEquals(70, range.last)
    }

    // ── P3: mean absolute deviation ────────────────────────────────────────────

    @Test
    fun oppositeDeviationsDoNotCancelToZero() {
        val frames = listOf(
            frame(0, 60, 20f, 0.9f),
            frame(1, 60, -20f, 0.9f),
        )

        assertEquals(20f, meanAbsDeviationCents(frames, isMpm = true), 1e-3f)
        assertEquals(20f, meanAbsDeviationCents(frames, isMpm = false), 1e-3f)
    }

    @Test
    fun meanDeviationUsesOnlyFramesAboveTheAlgorithmGate() {
        val frames = listOf(
            frame(0, 60, 10f, 0.9f), // both algorithms
            frame(1, 60, 30f, 0.7f), // YIN only
            frame(2, 60, 90f, 0.5f), // neither
            frame(3, 60, 90f, 0.95f, voiced = false), // never
        )

        assertEquals(10f, meanAbsDeviationCents(frames, isMpm = true), 1e-3f)
        assertEquals(20f, meanAbsDeviationCents(frames, isMpm = false), 1e-3f)
    }

    @Test
    fun meanDeviationIsZeroWithoutConfidentFrames() {
        assertEquals(0f, meanAbsDeviationCents(listOf(frame(0, 60, 40f, 0.3f)), isMpm = true), 1e-3f)
        assertEquals(0f, meanAbsDeviationCents(emptyList(), isMpm = false), 1e-3f)
    }
}
