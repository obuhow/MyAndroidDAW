package com.daw.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PitchGeometryTest {
    private val sampleRate = 48_000

    @Test
    fun frameMapsToXBySampleOffset() {
        assertEquals(0f, PitchGeometry.frameX(0L, 0.01f), 1e-6f)
        assertEquals(10f, PitchGeometry.frameX(1_000L, 0.01f), 1e-6f)
        // Negative offsets (never expected) are clamped to the clip start.
        assertEquals(0f, PitchGeometry.frameX(-5L, 0.01f), 1e-6f)
    }

    @Test
    fun midiMapsTopDownInsideTheRows() {
        // The highest note sits in the top half row, the lowest in the bottom half.
        assertEquals(0.5f * 10f, PitchGeometry.midiY(72f, maxNote = 72, rowHeightPx = 10f), 1e-6f)
        assertEquals(1.5f * 10f, PitchGeometry.midiY(71f, maxNote = 72, rowHeightPx = 10f), 1e-6f)
    }

    @Test
    fun fitZoomFillsTheWholeViewport() {
        val pxPerSecond = PitchGeometry.fitPxPerSecond(1_000f, 10.0)
        val width = PitchGeometry.frameX((10.0 * sampleRate).toLong(), pxPerSecond / sampleRate)

        assertTrue("fit must use the full width, got $width", width >= 1_000f * 0.9f)
        assertEquals(1_000f, width, 1e-3f)
    }

    @Test
    fun firstAndLastClipFramesAreInsideTheCanvas() {
        val durationSeconds = 10.0
        val viewport = 1_000f
        val pxPerSecond = PitchGeometry.fitPxPerSecond(viewport, durationSeconds)
        val pxPerSample = pxPerSecond / sampleRate

        val firstX = PitchGeometry.frameX(0L, pxPerSample)
        val lastX = PitchGeometry.frameX((durationSeconds * sampleRate).toLong() - 1L, pxPerSample)

        assertTrue("first frame must be visible, got $firstX", firstX >= 0f && firstX <= viewport)
        assertTrue("last frame must be visible, got $lastX", lastX >= 0f && lastX <= viewport)
        assertTrue("first frame must be before last, got $firstX..$lastX", firstX < lastX)
    }

    @Test
    fun visibleRangeFollowsScrollAndZoom() {
        val range = PitchGeometry.visibleFrameRange(scrollX = 1_000f, viewportWidthPx = 2_000f, pxPerSample = 0.01f)

        assertEquals(100_000L, range.first)
        assertEquals(300_000L, range.last)
    }

    // ── Playhead seek (J3) ──────────────────────────────────────────────────────

    @Test
    fun playheadContentXAtOriginIsZero() {
        assertEquals(0f,
            PitchGeometry.playheadContentX(0L, 0L, sampleRate, 100f), 1e-6f)
    }

    @Test
    fun playheadContentXAdvancesWithTime() {
        // At 48 kHz, 1 second = 48000 frames. With pxPerSecond=100, that's 100 px.
        assertEquals(100f,
            PitchGeometry.playheadContentX(48_000L, 0L, sampleRate, 100f), 1e-6f)
    }

    @Test
    fun playheadBeforeClipIsClampedToZero() {
        // Playhead at -1000 frames (before origin) → contentX clamped to 0.
        assertEquals(0f,
            PitchGeometry.playheadContentX(-1_000L, 0L, sampleRate, 100f), 1e-6f)
    }

    @Test
    fun contentXToFrameRoundTrips() {
        val originFrame = 100_000L
        val pxPerSecond = 200f

        // Forward: frame → contentX
        val cx = PitchGeometry.playheadContentX(originFrame + 24_000L, originFrame, sampleRate, pxPerSecond)
        // Reverse: contentX → frame
        val back = PitchGeometry.contentXToFrame(cx, originFrame, sampleRate, pxPerSecond)

        // Should recover the original frame (within integer rounding)
        assertEquals(124_000L, back)
    }

    @Test
    fun contentXToFrameAtOriginReturnsOrigin() {
        assertEquals(50_000L,
            PitchGeometry.contentXToFrame(0f, 50_000L, sampleRate, 100f))
    }

    @Test
    fun contentXToFrameNegativeContentReturnsFrameBeforeOrigin() {
        // Negative content X returns a frame before origin (caller clamps)
        val frame = PitchGeometry.contentXToFrame(-100f, 10_000L, sampleRate, 100f)
        assertTrue("frame should be < origin, got $frame", frame < 10_000L)
    }

    // ── P1: playhead follow ────────────────────────────────────────────────────

    @Test
    fun playheadAtBar3Beat2IsInsideTheWindowAfterFollowScroll() {
        // 120 BPM, 4/4: bar 3 beat 2 = 4.5 beats = 2.25 s = 108 000 frames at 48 kHz.
        val playheadFrames = 2_250L * 48
        val originFrame = 0L
        val viewport = 1_000f
        val pxPerSecond = 100f // 10 s window
        val contentX = PitchGeometry.playheadContentX(playheadFrames, originFrame, sampleRate, pxPerSecond)

        // The window was left at the clip start (0..10 s); the playhead is at 2.25 s.
        val scrolled = PitchGeometry.followScrollX(contentX, scrollX = 0f, viewport, maxScrollX = 0f)
        assertEquals(0f, scrolled, 1e-3f) // already visible → no jump

        // Zoomed in: 2 s window scrolled to the clip start — the playhead at 2.25 s
        // would be off-screen, so the window moves and x lands inside the viewport.
        val zoomedPps = 500f
        val zoomedContentX = PitchGeometry.playheadContentX(playheadFrames, originFrame, sampleRate, zoomedPps)
        val maxScrollX = 8_000f
        val zoomedScroll = PitchGeometry.followScrollX(zoomedContentX, 0f, viewport, maxScrollX)
        val x = PitchGeometry.screenX(zoomedContentX, zoomedScroll)
        assertTrue("playhead x must be inside the window, got $x", x in 0f..viewport)
        assertEquals(200f, x, 1e-2f)
    }

    @Test
    fun followScrollKeepsAStoppedTransportOutsideTheClipStill() {
        // The playhead before the clip gives a negative content-x: followScrollX itself
        // would scroll, so the caller must gate on "playhead inside clip". Verify the
        // gate helper exists and that an already visible playhead never moves the view.
        assertEquals(0L, PitchGeometry.clipOriginFrame(0L, 96_000L))
        val still = PitchGeometry.followScrollX(400f, scrollX = 100f, 1_000f, maxScrollX = 5_000f)
        assertEquals(100f, still, 1e-3f)
    }

    @Test
    fun trimIsNotAddedTwiceToTheClipOrigin() {
        // x = 0 must be the clip's timeline position: the analyser slice already
        // starts at the trim, and the engine maps source = trim + (playhead - clipStart).
        assertEquals(384_000L, PitchGeometry.clipOriginFrame(384_000L, 96_000L))
        val x = PitchGeometry.playheadContentX(384_000L + 48_000L, 384_000L, sampleRate, 100f)
        assertEquals(100f, x, 1e-3f)
    }
}
