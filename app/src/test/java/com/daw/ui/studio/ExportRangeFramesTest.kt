package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Spec 013.1: the custom export range converts 1-based bars into project frames
 * with the same grid as the timeline (4/4 @ 48 kHz, 120 BPM -> 96000 frames/bar).
 */
class ExportRangeFramesTest {

    private val signature44 = TimeSignatureUi(4, 4)

    @Test
    fun autoRangeYieldsOpenEndedWindow() {
        val (start, end) = exportRangeFrames(ExportRangeUi(auto = true), 120.0, signature44)
        assertEquals(0L, start)
        assertEquals(0L, end)
    }

    @Test
    fun customBarsConvertThroughTheTimelineGrid() {
        // 48_000 * 60 / 120 * 4 = 96_000 frames per bar.
        val (start, end) = exportRangeFrames(
            ExportRangeUi(auto = false, startBar = 2, endBar = 5),
            120.0,
            signature44,
        )
        assertEquals(96_000L, start)
        assertEquals(480_000L, end)
    }

    @Test
    fun firstBarStartsAtZero() {
        val (start, _) = exportRangeFrames(
            ExportRangeUi(auto = false, startBar = 1, endBar = 2),
            120.0,
            signature44,
        )
        assertEquals(0L, start)
    }

    @Test
    fun timeSignatureChangesTheBarLength() {
        // 3/4 @ 120 BPM: 3 beats * 24_000 frames = 72_000 frames per bar, so the
        // window up to the end of bar 2 covers 144_000 frames.
        val (start, end) = exportRangeFrames(
            ExportRangeUi(auto = false, startBar = 1, endBar = 2),
            120.0,
            TimeSignatureUi(3, 4),
        )
        assertEquals(0L, start)
        assertEquals(144_000L, end)
    }

    @Test
    fun validityRequiresEndAfterStartForCustomRanges() {
        assertTrue(ExportRangeUi(auto = true, startBar = 3, endBar = 2).isValid)
        assertFalse(ExportRangeUi(auto = false, startBar = 3, endBar = 2).isValid)
        assertTrue(ExportRangeUi(auto = false, startBar = 2, endBar = 3).isValid)
    }
}
