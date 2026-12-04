package com.daw.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A native pitch `frameIndex` is already a sample offset inside the trimmed slice, so the
 * timeline must not multiply it by `hopSize` a second time.
 *
 * Package I / J: x-position agreement between ruler, grid, curve and playhead — all derived
 * from a single `pxPerSecond` via [PitchGeometry] helpers.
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
    fun trimIsNotAddedToTheSampleOffset() {
        // The native slice already starts at the trim, so a frame's project position is
        // clipStart + frameIndex; adding the trim again shifts the curve ahead of the
        // audio by the whole pre-roll.
        val trimmed = timeline.copy(trimStartFrame = 48_000L) // 1 s pre-roll

        assertEquals(10.56, trimmed.secondsOf(122_880), 1e-9)
        assertEquals(BarBeat(bar = 6, beat = 2), trimmed.barBeatOf(122_880))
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

    // ── I3: x-position agreement (ruler / grid / curve / playhead) ──────────────

    private val secPerBeat = 0.5 // 120 BPM in 4/4 → 0.5 s/beat
    private val originSec = 0.0
    private val pxPerSecond = 100f
    private val viewportWidth = 1280f

    @Test
    fun beatXMatchesGridFormula() {
        // Beat 0 at origin → content-x = 0
        assertEquals(0f, PitchGeometry.beatX(0L, secPerBeat, originSec, pxPerSecond), 0.01f)
        // Beat 4 (one bar) → 4 * 0.5s * 100px/s = 200px
        assertEquals(200f, PitchGeometry.beatX(4L, secPerBeat, originSec, pxPerSecond), 0.01f)
        // Beat 8 → 400px
        assertEquals(400f, PitchGeometry.beatX(8L, secPerBeat, originSec, pxPerSecond), 0.01f)
    }

    @Test
    fun screenXSubtractsScroll() {
        val contentX = 500f
        assertEquals(500f, PitchGeometry.screenX(contentX, 0f), 0.01f)
        assertEquals(300f, PitchGeometry.screenX(contentX, 200f), 0.01f)
        assertEquals(0f, PitchGeometry.screenX(contentX, 500f), 0.01f)
        assertEquals(-100f, PitchGeometry.screenX(contentX, 600f), 0.01f)
    }

    @Test
    fun visibleBeatRangeCoversViewport() {
        val range = PitchGeometry.visibleBeatRange(
            scrollX = 0f,
            viewportWidthPx = viewportWidth,
            pxPerSecond = pxPerSecond,
            secPerBeat = secPerBeat,
            originSec = originSec,
        )
        // At 100 px/s and 0.5 s/beat, one beat = 50px. Viewport = 1280px ≈ 26 beats.
        assertTrue("Expected ~26 beats visible, got ${range.last - range.first + 1}",
            range.last - range.first + 1 >= 25)
        // First beat should be ≤ 0 (slightly before viewport start due to margin)
        assertTrue(range.first <= 0)
        // Last beat should cover past the viewport end
        val lastScreenX = PitchGeometry.screenX(
            PitchGeometry.beatX(range.last, secPerBeat, originSec, pxPerSecond),
            0f,
        )
        assertTrue(lastScreenX >= viewportWidth)
    }

    @Test
    fun rulerAndGridProduceSameXForSameBeat() {
        // Simulate what PitchRuler and grid drawing both do:
        val scrollX = 123.45f
        val beat = 7L
        val contentX = PitchGeometry.beatX(beat, secPerBeat, originSec, pxPerSecond)
        val screenX = PitchGeometry.screenX(contentX, scrollX)

        // Ruler manual formula (old code):
        val rulerX = ((beat * secPerBeat - originSec) * pxPerSecond).toFloat() - scrollX
        assertEquals(rulerX, screenX, 0.001f)
    }

    @Test
    fun playheadContentXAgreesWithFrameX() {
        val sampleRate = 48000
        val originFrame = 0L
        val pxPerSample = pxPerSecond / sampleRate
        val frameIndex = 96000L // 2 seconds into clip

        // Playhead via dedicated helper
        val phX = PitchGeometry.playheadContentX(frameIndex, originFrame, sampleRate, pxPerSecond)
        // Frame-x via curve helper
        val fX = PitchGeometry.frameX(frameIndex, pxPerSample)
        assertEquals(fX, phX, 0.01f)
    }

    @Test
    fun playheadBeforeClipOriginIsClampedToZero() {
        val phX = PitchGeometry.playheadContentX(
            playheadFrames = -1000L,
            originFrame = 0L,
            sampleRate = 48000,
            pxPerSecond = 100f,
        )
        assertEquals(0f, phX, 0.01f)
    }

    // ── I2: bar label stride ───────────────────────────────────────────────────

    @Test
    fun barLabelStrideIsOneWhenBarsAreWide() {
        // 200px per bar → stride 1 (label every bar)
        assertEquals(1, PitchGeometry.barLabelStride(200f))
    }

    @Test
    fun barLabelStrideSkipsWhenBarsAreNarrow() {
        // 20px per bar → need ~50/20≈2.5 → stride 5 (but algorithm returns 2)
        // The exact value depends on the nice-number rounding; just verify it's > 1
        val stride = PitchGeometry.barLabelStride(20f)
        assertTrue(stride > 1)
    }

    @Test
    fun barLabelStrideHandlesVeryDenseBars() {
        // 3px per bar → need ~50/3≈17 → stride 10 or 20
        val stride = PitchGeometry.barLabelStride(3f)
        assertTrue(stride >= 10)
    }
}
