package com.daw.ui.components

import com.daw.ui.studio.ChannelEqUi
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class EqGraphLayoutTest {
    @Test
    fun frequencyMappingRoundTripsInsideLogAxis() {
        val width = 1000f
        val left = 40f
        val right = 10f
        for (freq in listOf(20.0, 50.0, 1000.0, 10000.0, 20000.0)) {
            val x = eqGraphXForFreq(freq, width, left, right)
            assertEquals(freq, eqGraphFreqAtX(x, width, left, right), freq * 1e-4)
        }
        assertEquals(left, eqGraphXForFreq(20.0, width, left, right), 1e-3f)
        assertEquals(width - right, eqGraphXForFreq(20000.0, width, left, right), 1e-3f)
    }

    @Test
    fun levelMappingUsesMinusSixtyToPlusTwelve() {
        val height = 600f
        val top = 8f
        val bottom = 24f
        assertEquals(top, eqGraphYForDb(12f, height, top, bottom), 1e-3f)
        assertEquals(height - bottom, eqGraphYForDb(-60f, height, top, bottom), 1e-3f)
        assertEquals(12f, eqGraphDbAtY(top, height, top, bottom), 1e-3f)
        assertEquals(-60f, eqGraphDbAtY(height - bottom, height, top, bottom), 1e-3f)
        // Values outside the axis are clamped, not drawn off-canvas.
        assertEquals(top, eqGraphYForDb(40f, height, top, bottom), 1e-3f)
        assertEquals(height - bottom, eqGraphYForDb(-120f, height, top, bottom), 1e-3f)
    }

    @Test
    fun axisLabelsUseTheRequestedUnits() {
        assertEquals(listOf("50", "100", "200", "500", "1k", "2k", "5k", "10k"),
            EqFrequencyGridHz.map(::formatEqFrequency))
        assertEquals("+12", formatEqLevel(12f))
        assertEquals("0", formatEqLevel(0f))
        assertEquals("-60", formatEqLevel(-60f))
        assertEquals("+12.0 дБ", formatEqGainDb(12f))
        assertEquals("-4.5 дБ", formatEqGainDb(-4.5f))
    }

    @Test
    fun labelPlacementDropsCollisionsAndOutOfBounds() {
        val first = EqGraphLabel("a", "1k", 10f, 10f, 30f, 12f)
        val colliding = EqGraphLabel("b", "2k", 20f, 12f, 30f, 12f)
        val free = EqGraphLabel("c", "5k", 60f, 10f, 30f, 12f)
        val outside = EqGraphLabel("d", "10k", 95f, 10f, 30f, 12f)
        val placed = placeEqGraphLabels(listOf(first, colliding, free, outside),
            left = 0f, top = 0f, right = 100f, bottom = 100f)
        assertEquals(listOf("a", "c"), placed.map { it.id })
    }

    @Test
    fun boostWarningsOnlyWhenTheBandPushesTheTrackOverTheSafePeak() {
        val eq = ChannelEqUi(lowGainDb = 6f, midGainDb = 12f, midFreqHz = 1000f, highGainDb = -3f)
        assertEquals(12f, maxEqBoostDb(eq), 1e-4f)
        val warnings = unsafeEqBands(eq, trackPeakDb = -5f)
        assertEquals(listOf("Low", "Mid"), warnings.map { it.label })
        assertTrue(unsafeEqBands(eq, trackPeakDb = -20f).isEmpty())
        assertTrue(unsafeEqBands(eq, trackPeakDb = null).isEmpty())
        assertEquals(0f, maxEqBoostDb(ChannelEqUi(midGainDb = -6f)), 1e-4f)
    }

    @Test
    fun silenceUsesMinusFiftyDbfs() {
        assertTrue(isSilentTrack(-60f))
        assertTrue(isSilentTrack(-50.1f))
        assertFalse(isSilentTrack(-50f))
        assertFalse(isSilentTrack(-20f))
        assertFalse(isSilentTrack(null))
        assertEquals(-50f, EqSilenceThresholdDb, 1e-4f)
    }

    @Test
    fun linearPeakConvertsToDbfs() {
        assertEquals(-6.0206f, linearPeakToDb(0.5f)!!, 1e-3f)
        assertEquals(0f, linearPeakToDb(1f)!!, 1e-4f)
        assertNull(linearPeakToDb(0f))
        assertNull(linearPeakToDb(Float.NaN))
    }
}
