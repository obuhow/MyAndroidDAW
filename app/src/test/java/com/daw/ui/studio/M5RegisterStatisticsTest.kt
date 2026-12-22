package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class M5RegisterStatisticsTest {
    @Test
    fun measurementKeepsSpecFeatureOrderAndDoublePrecision() {
        val medians = listOf(0.12500000000000003, -1.5, -4.5, 2.5)
        val scales = listOf(0.25, 0.5, 0.75, 1.0)
        val fingerprint = 0xfedcba9876543210UL.toLong()
        val values = longArrayOf(fingerprint) + (medians + scales).map(Double::toRawBits).toLongArray()
        val measured = M5VoiceRegisterMeasurement.decode(values)
        assertNotNull(measured)
        values.fill(0)
        assertEquals(fingerprint, measured?.pcmFingerprint)
        assertEquals(medians, measured?.statistics?.medians)
        assertEquals(scales, measured?.statistics?.scales)
    }

    @Test
    fun rejectsMalformedNativePayload() {
        assertNull(M5VoiceRegisterMeasurement.decode(LongArray(8) { 1.0.toRawBits() }))
        assertNull(M5VoiceRegisterMeasurement.decode(LongArray(10) { 1.0.toRawBits() }))
        val values = LongArray(9) { 1.0.toRawBits() }
        values[1] = Double.NaN.toRawBits()
        assertNull(M5VoiceRegisterMeasurement.decode(values))
        values[1] = 1.0.toRawBits()
        values[8] = Double.POSITIVE_INFINITY.toRawBits()
        assertNull(M5VoiceRegisterMeasurement.decode(values))
        values[8] = 0L
        assertNull(M5VoiceRegisterMeasurement.decode(values))
    }
}
