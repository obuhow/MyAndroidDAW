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
        val values = (medians + scales).toDoubleArray()
        val measured = M5RegisterStatistics.decode(values)
        assertNotNull(measured)
        values.fill(0.0)
        assertEquals(medians, measured?.medians)
        assertEquals(scales, measured?.scales)
    }

    @Test
    fun rejectsMalformedNativePayload() {
        assertNull(M5RegisterStatistics.decode(DoubleArray(7) { 1.0 }))
        assertNull(M5RegisterStatistics.decode(DoubleArray(9) { 1.0 }))
        val values = DoubleArray(8) { 1.0 }
        values[1] = Double.NaN
        assertNull(M5RegisterStatistics.decode(values))
        values[1] = 1.0
        values[7] = Double.POSITIVE_INFINITY
        assertNull(M5RegisterStatistics.decode(values))
        values[7] = 0.0
        assertNull(M5RegisterStatistics.decode(values))
    }
}
