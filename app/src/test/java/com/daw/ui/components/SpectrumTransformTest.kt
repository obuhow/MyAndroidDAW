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

    @Test
    fun spectrumYFractionMapsLoudestBinToTop() {
        assertEquals(0f, spectrumYFraction(db = -40f, maxDb = -40f), 1e-4f)
    }

    @Test
    fun spectrumYFractionMapsRangeBottom() {
        // The default axis spans 80 dB; a caller may narrow it.
        assertEquals(1f, spectrumYFraction(db = -85f, maxDb = -40f, rangeDb = 45f), 1e-4f)
        assertEquals(1f, spectrumYFraction(db = -120f, maxDb = -40f), 1e-4f)
    }

    @Test
    fun spectrumYFractionClampsOutOfRangeBins() {
        assertEquals(0f, spectrumYFraction(db = -10f, maxDb = -40f), 1e-4f)
        assertEquals(1f, spectrumYFraction(db = -120f, maxDb = -40f), 1e-4f)
    }

    @Test
    fun spectrumYFractionStaysVisibleForRealisticLtas() {
        // Real LTAS values are far below the ±15 dB EQ axis (e.g. -20…-90 dBFS).
        // The normalized mapping must keep them inside the canvas, not on the bottom edge.
        val ltas = floatArrayOf(-20f, -35f, -50f, -65f, -80f, -90f)
        val maxDb = ltas.max()
        val fractions = ltas.map { spectrumYFraction(it, maxDb) }
        assertEquals(0f, fractions.first(), 1e-4f)
        assertTrue(fractions.all { it in 0f..1f })
        assertTrue(fractions.last() > fractions[fractions.size / 2])
        assertTrue(fractions.last() < 1f)
    }
}
