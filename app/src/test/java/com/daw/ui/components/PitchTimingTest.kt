package com.daw.ui.components

import org.junit.Assert.assertEquals
import org.junit.Test

/**
 * A native pitch `frameIndex` is already a sample offset inside the trimmed slice, so the
 * timeline must not multiply it by `hopSize` a second time.
 */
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
    fun sampleOffsetIsTimeInsideTheClip() {
        // 122 880 samples = 2.56 s inside the clip, 8.00 s in the project.
        assertEquals(10.56, timeline.secondsOf(122_880), 1e-9)
        assertEquals(BarBeat(bar = 6, beat = 2), timeline.barBeatOf(122_880))
    }

    @Test
    fun trimStartIsAddedToTheSampleOffset() {
        val trimmed = timeline.copy(trimStartFrame = 48_000L) // 1 s pre-roll

        assertEquals(11.56, trimmed.secondsOf(122_880), 1e-9)
        assertEquals(BarBeat(bar = 6, beat = 4), trimmed.barBeatOf(122_880))
    }

    @Test
    fun hopSizeIsNotMultipliedIntoThePosition() {
        assertEquals(480L, timeline.clipFrameOf(480))
        assertEquals(8L * 48_000 + 480L, timeline.absoluteFrameOf(480))
    }

    @Test
    fun secondBarStartsAtTwoSecondsAt120Bpm44() {
        // Bar 2.1 is exactly 2.0 s into the clip at 120 BPM in 4/4.
        val clipStart = timeline.copy(clipStartFrame = 0L)

        assertEquals(2.0, clipStart.secondsOf(96_000), 1e-9)
        assertEquals(BarBeat(bar = 2, beat = 1), clipStart.barBeatOf(96_000))
    }
}
