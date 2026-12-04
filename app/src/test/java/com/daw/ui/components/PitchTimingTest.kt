package com.daw.ui.components

import org.junit.Assert.assertEquals
import org.junit.Test

class PitchTimingTest {
    private val timeline = PitchTimeline(
        clipStartFrame = 8L * 48_000, // bar 5.1 at 120 BPM in 4/4
        trimStartFrame = 0L,
        hopSize = 480, // 10 ms at 48 kHz
        sampleRate = 48_000,
        bpm = 120.0,
        beatsPerBar = 4,
    )

    @Test
    fun frameAtTwoPointFiveEightSecondsLandsOnBarSixSecondBeat() {
        // 8.00 s (bar 5.1) + 2.58 s = 10.58 s -> bar 6, beat 2.
        assertEquals(10.58, timeline.secondsOf(258), 1e-9)
        assertEquals(BarBeat(bar = 6, beat = 2), timeline.barBeatOf(258))
    }

    @Test
    fun trimStartIsAddedToTheFramePosition() {
        val trimmed = timeline.copy(trimStartFrame = 48_000L) // 1 s pre-roll

        assertEquals(11.58, trimmed.secondsOf(258), 1e-9)
        assertEquals(BarBeat(bar = 6, beat = 4), trimmed.barBeatOf(258))
    }

    @Test
    fun hopSizeDefinesFrameDuration() {
        assertEquals(480L, timeline.clipFrameOf(1))
        assertEquals(8L * 48_000 + 4_800L, timeline.absoluteFrameOf(10))
    }
}
