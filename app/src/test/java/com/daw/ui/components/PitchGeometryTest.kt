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
}
