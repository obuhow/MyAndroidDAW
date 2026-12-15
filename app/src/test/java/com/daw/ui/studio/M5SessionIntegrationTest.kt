package com.daw.ui.studio

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class M5SessionIntegrationTest {
    @Test
    fun derivedCacheRootStaysInsideApplicationCache() {
        val cacheDir = File("build/test-app-cache").absoluteFile

        assertEquals(File(cacheDir, "m5-derived").absolutePath, m5DerivedCacheRoot(cacheDir))
    }

    @Test
    fun configurationPublishesOneCompleteRequiredStreamMask() {
        assertEquals(M5_PCM_STREAM, M5SessionConfiguration(
            enabled = true,
            requireModulation = false,
            requireHarmonic = false,
        ).requiredStreams)
        assertEquals(
            M5_PCM_STREAM or M5_MODULATION_STREAM or M5_HARMONIC_STREAM or M5_KEYS_WET_STREAM,
            M5SessionConfiguration(enabled = true, keysTailEnabled = true).requiredStreams,
        )
        assertEquals(1, M5_CONFIGURATION_VERSION)
    }

    @Test
    fun preparationPumpSubmitsBeforeAdvancing() {
        val calls = mutableListOf<String>()

        val pending = pumpM5Preparation(
            resubmitPending = true,
            enabled = true,
            submit = { calls += "submit" },
            advance = {
                calls += "advance"
                longArrayOf(3L)
            },
        )

        assertEquals(listOf("submit", "advance"), calls)
        assertFalse(pending)
    }

    @Test
    fun staleStatusSchedulesOneResubmissionOnTheNextTurn() {
        var submissions = 0
        val stale = pumpM5Preparation(
            resubmitPending = false,
            enabled = true,
            submit = { submissions++ },
            advance = { longArrayOf(M5_STATE_STALE) },
        )
        assertTrue(stale)
        assertEquals(0, submissions)

        val ready = pumpM5Preparation(
            resubmitPending = stale,
            enabled = true,
            submit = { submissions++ },
            advance = { longArrayOf(3L) },
        )
        assertFalse(ready)
        assertEquals(1, submissions)
    }

    @Test
    fun disabledConfigurationNeverResubmitsStaleStatus() {
        var advances = 0
        val pending = pumpM5Preparation(
            resubmitPending = false,
            enabled = false,
            submit = { error("disabled pump submitted") },
            advance = {
                advances++
                longArrayOf(M5_STATE_STALE)
            },
        )

        assertFalse(pending)
        assertEquals(1, advances)
    }
}
