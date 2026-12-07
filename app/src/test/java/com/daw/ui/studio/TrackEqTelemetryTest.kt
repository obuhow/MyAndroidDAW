package com.daw.ui.studio

import com.daw.ui.components.shouldAcceptSpectrumFrame
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TrackEqTelemetryTest {
    @Test
    fun EqCurveUsesActualReductionDuringBypass() {
        val centerHz = 1000.0
        val actual = listOf(-4f, 0f, -4f)
        val signatures = actual.map { formatAppliedReduction(listOf(it), 1, 0) }
        val curveAtCenter = actual.map {
            appliedStyleBandAtFrequency(centerHz, centerHz, it)
        }
        assertEquals(listOf("-4.0 dB", "0.0 dB", "-4.0 dB"), signatures)
        assertEquals(actual, curveAtCenter)
    }

    @Test
    fun EqDisplayUsesSelectedTrackReduction() {
        val slots = mapOf(
            1 to (41L to listOf(-1f, -2f, -3f, -4f)),
            3 to (57L to listOf(-5f, -6f, -7f, -8f)),
        )
        fun displayed(slot: Int): List<Float>? {
            val (generation, values) = slots.getValue(slot)
            return stableTrackReductionFrame(generation, values, generation)
        }

        val first = displayed(1)!!
        val second = displayed(3)!!
        assertEquals(-1f to -3f, reductionChannels(first, 2, 0))
        assertEquals(-5f to -7f, reductionChannels(second, 2, 0))
        assertEquals(-2f to -4f, reductionChannels(first, 2, 1))

        // A recycled DSP slot cannot leak its previous owner's frame.
        assertNull(stableTrackReductionFrame(41L, slots.getValue(1).second, 42L))
        // Keys uses the shared bus payload, not a selected track's dynamic frame.
        val sharedKeysBus = listOf(-0.5f, -1f, -0.5f, -1f)
        assertEquals(-0.5f to -0.5f, reductionChannels(sharedKeysBus, 2, 0))
    }

    @Test
    fun EqDisplayClearsStaleTelemetry() {
        // StaticCarve displays the applied, smoothed bus gain; it is not preset metadata.
        val smoothedStaticGain = listOf(-0.35f, -0.8f, -0.35f, -0.8f)
        assertEquals(-0.35f to -0.35f, reductionChannels(smoothedStaticGain, 2, 0))
        // During A/B the actual publication is retained; settled bypass publishes 0 dB.
        assertEquals(0f to 0f, reductionChannels(List(4) { 0f }, 2, 0))
        // Stop/owner changes invalidate a frame instead of preserving its last styling.
        assertNull(stableTrackReductionFrame(0L, smoothedStaticGain, 0L))
        assertNull(stableTrackReductionFrame(8L, smoothedStaticGain, 9L))
        assertTrue(shouldAcceptSpectrumFrame(10_000L, 0L, 10_000L, 48_000))
        assertFalse(0L > 0L && shouldAcceptSpectrumFrame(0L, 0L, 10_000L, 48_000))
        assertFalse(shouldAcceptSpectrumFrame(1L, 0L, 10_000L, 48_000))
    }
}

private fun formatAppliedReduction(values: List<Float>, count: Int, index: Int): String =
    String.format(java.util.Locale.ROOT, "%.1f dB", reductionChannels(values, count, index).first)
