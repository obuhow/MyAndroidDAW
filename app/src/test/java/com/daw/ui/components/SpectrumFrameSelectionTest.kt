package com.daw.ui.components

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SpectrumFrameSelectionTest {
    @Test
    fun olderThan200msIsRejected() {
        val current = 100_000L
        val sampleRate = 48_000
        val candidate = current - 201L * sampleRate / 1000L
        assertFalse(shouldAcceptSpectrumFrame(candidate, 0L, current, sampleRate))
    }

    @Test
    fun fresherThan200msIsAccepted() {
        val current = 100_000L
        val sampleRate = 48_000
        val candidate = current - 100L * sampleRate / 1000L
        assertTrue(shouldAcceptSpectrumFrame(candidate, 0L, current, sampleRate))
    }

    @Test
    fun smallerFrameThanShownIsRejected() {
        val current = 100_000L
        val sampleRate = 48_000
        val shown = 90_000L
        val candidate = 80_000L
        assertFalse(shouldAcceptSpectrumFrame(candidate, shown, current, sampleRate))
    }
}
