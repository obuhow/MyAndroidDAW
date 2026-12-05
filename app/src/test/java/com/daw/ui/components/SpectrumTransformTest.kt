package com.daw.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class SpectrumTransformTest {
    @Test
    fun mapsSpectrumBinsToSixtyFourPoints() {
        val spectrum = FloatArray(2049) { idx -> idx.toFloat() }
        val points = spectrumBinsToCurvePoints(spectrum, 48000, 4096)
        assertEquals(64, points.size)
        // first point near DC bin
        assertTrue(points.first() >= 0f)
    }

    @Test
    fun emptySpectrumYieldsZeros() {
        val points = spectrumBinsToCurvePoints(FloatArray(0), 48000, 4096)
        assertEquals(64, points.size)
        points.forEach { assertEquals(0f, it, 0.001f) }
    }
}
