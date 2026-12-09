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
        val signatures = actual.map {
            eqDetectorBand(floatArrayOf(-18f, it), 0, 1000f, -20f, stereo = false)
                .left.label("", null)
        }
        val curveAtCenter = actual.map {
            appliedStyleBandAtFrequency(centerHz, centerHz, it)
        }
        assertEquals(listOf("Gain -4.00 dB", "Gain 0.00 dB", "Gain -4.00 dB"), signatures)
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
        assertEquals(-1f to -3f, displayGains(first, 0))
        assertEquals(-5f to -7f, displayGains(second, 0))
        assertEquals(-2f to -4f, displayGains(first, 1))

        // A recycled DSP slot cannot leak its previous owner's frame.
        assertNull(stableTrackReductionFrame(41L, slots.getValue(1).second, 42L))
        // Keys uses the shared bus payload, not a selected track's dynamic frame.
        val keys = eqDetectorBand(floatArrayOf(-18f, -0.5f, -16f, -1f), 0, 1000f, -20f, stereo = false)
        assertEquals(-0.5f, keys.left.appliedGainDb)
        assertNull(keys.right)
    }

    @Test
    fun EqDisplayClearsStaleTelemetry() {
        // StaticCarve displays the applied, smoothed bus gain; it is not preset metadata.
        val smoothedStaticGain = floatArrayOf(Float.NaN, -0.35f, Float.NaN, -0.8f)
        val static = eqDetectorBand(smoothedStaticGain, 0, 1000f, -20f, stereo = false, staticCarve = true)
        assertEquals(-0.35f, static.left.appliedGainDb)
        // During A/B the actual publication is retained; settled bypass publishes 0 dB.
        assertEquals(0f to 0f, displayGains(List(4) { 0f }, 0))
        // Stop/owner changes invalidate a frame instead of preserving its last styling.
        assertNull(stableTrackReductionFrame(0L, smoothedStaticGain, 0L))
        assertNull(stableTrackReductionFrame(8L, smoothedStaticGain, 9L))
        assertTrue(shouldAcceptSpectrumFrame(10_000L, 0L, 10_000L, 48_000))
        assertFalse(0L > 0L && shouldAcceptSpectrumFrame(0L, 0L, 10_000L, 48_000))
        assertFalse(shouldAcceptSpectrumFrame(1L, 0L, 10_000L, 48_000))
    }

    @Test
    fun EqDetectorDisplayUsesActualTelemetry() {
        // Two native slots per channel, even though the UI shows only the first band.
        fun frame(left: Float, leftGain: Float, right: Float, rightGain: Float) =
            floatArrayOf(left, leftGain, Float.NaN, 0f, right, rightGain, Float.NaN, 0f)
        fun display(values: FloatArray, bypass: Boolean = false) =
            eqDetectorBand(values, 0, 1000f, -20f, stereo = true, bypass = bypass)

        val below = display(frame(-25f, 0f, -25f, 0f))
        assertEquals("1000 Гц · Порог -20.00 dBFS", below.title)
        assertEquals("Детектор -25.00 dBFS · Gain 0.00 dB", below.left.label("", "Детектор"))
        assertEquals(1, below.channels.size)

        val stereo = display(frame(-18.69f, -1.05f, -25f, 0f))
        assertEquals(
            listOf("L Детектор -18.69 dBFS · Gain -1.05 dB", "R Детектор -25.00 dBFS · Gain 0.00 dB"),
            stereo.channels.map { (channel, reading) -> reading.label(channel, "Детектор") },
        )
        // Native intensity=0 frame: comparator intact, applied gain zero above threshold.
        val zeroIntensity = display(frame(-18.69f, 0f, -18.69f, 0f))
        assertEquals("Детектор -18.69 dBFS · Gain 0.00 dB", zeroIntensity.left.label("", "Детектор"))
        assertNull(display(frame(-18.69f, -1.05f, -25f, 0f), bypass = true).left.appliedGainDb)
    }

    @Test
    fun EqDetectorDisplayHandlesMissingAndStaticData() {
        fun keys(frame: FloatArray?, staticCarve: Boolean = false) =
            eqDetectorBand(frame, 0, 1250f, -20f, stereo = false, staticCarve = staticCarve)

        val static = keys(floatArrayOf(-18f, -0.35f), staticCarve = true)
        assertEquals("1250 Гц", static.title)
        assertNull(static.left.detectorDbfs)
        assertEquals("Gain -0.35 dB", static.left.label("", null))

        val nan = keys(floatArrayOf(Float.NaN, Float.NaN))
        assertEquals("Vocal key — · Gain —", nan.left.label("", "Vocal key"))
        assertNull(eqDetectorMeterFraction(Float.NaN))

        val silentFrame = floatArrayOf(-120f, 0f)
        val sample = EqTelemetrySample("Keys A", silentFrame)
        val absent = listOf(
            currentEqTelemetry(null, "Keys A", transportActive = true, stale = false), // JNI null
            currentEqTelemetry(sample, "Keys A", transportActive = false, stale = false), // Stop
            currentEqTelemetry(sample, "Keys A", transportActive = true, stale = true),
            currentEqTelemetry(sample, "Keys B", transportActive = true, stale = false),
            stableTrackReductionFrame(41L, silentFrame, 42L), // stale owner
        )
        absent.forEach { frame ->
            val band = keys(frame)
            assertEquals("Vocal key — · Gain —", band.left.label("", "Vocal key"))
            assertNull(eqDetectorMeterFraction(band.left.detectorDbfs))
        }
        val silence = keys(currentEqTelemetry(sample, "Keys A", transportActive = true, stale = false))
        assertEquals("Vocal key -120.00 dBFS · Gain 0.00 dB", silence.left.label("", "Vocal key"))
        assertEquals(1, silence.channels.size)
        assertEquals(0f, eqDetectorMeterFraction(silence.left.detectorDbfs))
    }

    private fun displayGains(values: List<Float>, index: Int): Pair<Float?, Float?> {
        val frame = values.flatMap { listOf(-18f, it) }.toFloatArray()
        val band = eqDetectorBand(frame, index, 1000f, -20f, stereo = true)
        return band.left.appliedGainDb to band.right?.appliedGainDb
    }
}
