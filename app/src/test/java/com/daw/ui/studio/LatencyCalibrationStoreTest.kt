package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class LatencyCalibrationStoreTest {
    private val records = mutableMapOf<String, String>()
    private val store = LatencyCalibrationStore(records::get) { key, value -> records[key] = value }
    private val a = CalibrationKey(11, 31, 0, 48_000)
    private val b = a.copy(inputId = 12)
    private val saved = LatencyCalibration(manualOffsetMs = -12.5f, autoEnabled = false, autoOffsetFrames = 757)

    @Test
    fun roundTripKeepsBothOffsetsAndTheToggle() {
        store.save(a, saved)
        assertEquals(saved, store.load(a))
        assertNull(store.load(b))
    }

    @Test
    fun uncalibratedInputResetsValuesAndReturningRestoresThem() {
        store.save(a, saved)
        val selection = LatencyCalibrationSelection(store)
        selection.open(a)
        assertEquals(saved, selection.value)
        selection.reset()
        selection.open(b)
        assertEquals(LatencyCalibration(), selection.value)
        selection.open(a)
        assertEquals(saved, selection.value)
    }

    @Test
    fun changingOutputProfileOrRateDoesNotInheritCalibration() {
        store.save(a, saved)
        for (other in listOf(
            a.copy(outputId = 32), a.copy(outputRoute = "new output with reused ID"),
            a.copy(captureProfile = 1), a.copy(sampleRate = 44_100),
        )) {
            val selection = LatencyCalibrationSelection(store)
            selection.open(a)
            selection.open(other)
            assertEquals(LatencyCalibration(), selection.value)
        }
    }

    @Test
    fun reopeningUsesStoredValuesAndManualEditsKeepTheStoredAutoOffset() {
        val first = LatencyCalibrationSelection(store)
        first.open(a)
        first.edit(saved)
        val reopened = LatencyCalibrationSelection(store)
        reopened.open(a)
        assertEquals(saved, reopened.value)
        reopened.edit(reopened.value.copy(manualOffsetMs = 10f))
        assertEquals(saved.copy(manualOffsetMs = 10f), store.load(a))
    }

    @Test
    fun missingCorruptOrUnscopedValuesAreNotUsed() {
        records["device_${a.inputId}"] = """{"deviceId":11,"manualOffsetMs":30,"autoEnabled":true,"autoOffsetFrames":400}"""
        assertNull(store.load(a))
        for (bad in listOf("{", "{}", """{"deviceId":11,"manualOffsetMs":"NaN","autoEnabled":true,"autoOffsetFrames":1}""")) {
            records[a.preferenceKey] = bad
            assertNull(store.load(a))
        }
    }
}
