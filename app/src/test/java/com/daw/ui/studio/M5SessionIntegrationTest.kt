package com.daw.ui.studio

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class M5SessionIntegrationTest {
    @Test
    fun liveAndExportWireRecordsCarryEffectiveConfigurationIdentity() {
        val active = longArrayOf(
            3, 4, 1, 1, 47, 47, 1, 2, 8, 7, 7, 12, 4, 3, 3, 1, 12, 4, -1, 7,
        )
        assertEquals(7L, M5PreparationStatus.decode(active)?.effectiveConfigurationIdentity)
        assertNull(M5PreparationStatus.decode(active.copyOf().also { it[19] = 0 }))
        val export = ExportProcessingStatus.decode(listOf("2", "2", "0", "12", "4", "7", "0"))
        assertEquals(7uL, export?.effectiveConfigurationIdentity)
        val fallback = ExportProcessingStatus.decode(listOf("2", "1", "4", "0", "0", "8", "0"))
        assertEquals(ExportProcessing.M5, fallback?.requested)
        assertEquals(ExportProcessing.M4, fallback?.effective)
        assertEquals(M5PathStatus.Invalid, fallback?.fallbackReason)
        assertEquals(8uL, fallback?.effectiveConfigurationIdentity)
        assertEquals(0uL, fallback?.requestId)
        assertNull(ExportProcessingStatus.decode(listOf("2", "1", "0", "0", "0", "8", "0")))
    }

    @Test
    fun exportOffersM4OnlyWhenTheFailureCanBeBypassed() {
        val missingBacking = ExportProcessingStatus.decode(listOf("2", "0", "4", "0", "0", "0", "1"))
        val invalidSource = ExportProcessingStatus.decode(listOf("2", "0", "4", "0", "0", "0", "0"))
        val busyWorker = ExportProcessingStatus.decode(listOf("2", "0", "5", "0", "0", "0", "0"))
        assertEquals(true, missingBacking?.canSelectM4)
        assertEquals(false, invalidSource?.canSelectM4)
        assertEquals(false, busyWorker?.canSelectM4)
        assertNull(ExportProcessingStatus.decode(listOf("2", "2", "0", "12", "4", "7", "1")))
    }

    @Test
    fun derivedCacheRootStaysInsideApplicationCache() {
        val cacheDir = File("build/test-app-cache").absoluteFile

        assertEquals(File(cacheDir, "m5-derived").absolutePath, m5DerivedCacheRoot(cacheDir))
    }

    @Test
    fun configurationPublishesOneCompleteRequiredStreamMask() {
        assertEquals(0, M5SessionConfiguration().requiredStreams)
        assertEquals(M5_PCM_STREAM or M5_MODULATION_STREAM or M5_HARMONIC_STREAM,
            M5SessionConfiguration(enabled = true).requiredStreams)
        assertEquals(
            M5_PCM_STREAM or M5_MODULATION_STREAM or M5_HARMONIC_STREAM or M5_KEYS_WET_STREAM,
            M5SessionConfiguration(enabled = true, keysTail = PresetKeysTailReturn(enabled = true)).requiredStreams,
        )
        assertEquals(11, M5_CONFIGURATION_WIRE_VERSION)
        assertEquals(1, M5_PREPARATION_ALGORITHM_VERSION)
        assertEquals(1, M5_CACHE_COMPATIBILITY_VERSION)
    }

    @Test
    fun authoredMicroTunerProjectsOnlyEffectiveSettings() {
        val tuner = PresetMicroTuner(followAmount01 = .5f, fusionFrictionCents = 6f,
            maxShiftCents = 30f, slewCentsPerSec = 65f, justIntonation = true)
        val settings = M5StyleSettings(adaptiveAcoustics = AdaptiveAcoustics(enabled = true, microTuner = tuner))
        assertEquals(tuner, settings.sessionConfiguration().tuner)
        for (unsupported in listOf(tuner.copy(jiScope = "note_event"), tuner.copy(slewCentsPerSec = 0f))) {
            val changed = settings.copy(adaptiveAcoustics = settings.adaptiveAcoustics.copy(microTuner = unsupported))
            assertEquals(false, changed.supportsTunerActivation(changed.sessionConfiguration()))
            val bypass = changed.copy(adaptiveAcoustics = changed.adaptiveAcoustics.copy(
                microTuner = unsupported.copy(followAmount01 = 0f),
            ))
            assertEquals(false, bypass.sessionConfiguration().tuner.enabled)
            assertEquals(true, bypass.supportsTunerActivation(bypass.sessionConfiguration()))
        }
    }

    @Test
    fun configurationAckDistinguishesNoOpFromCommit() {
        val values = longArrayOf(9, 1, 2, 3, 3, 3, 2)
        assertEquals(false, M5ConfigurationAck.decode(4, values)?.changed)
        assertEquals(M5PreparationInput(1, 2, 3), M5ConfigurationAck.decode(5, values)?.committed)
        values[4] = 4
        values[5] = 4
        assertEquals(M5PreparationInput(1, 2, 4), M5ConfigurationAck.decode(5, values)?.committed)
        assertEquals(2, M5ConfigurationAck.decode(5, values)?.voiceCalibrationMask)
        assertNull(M5ConfigurationAck.decode(3, values))
        values[6] = 4
        assertNull(M5ConfigurationAck.decode(5, values))
    }

    @Test
    fun preparationPumpReadsCommittedInputBeforeSubmittingAndAdvancing() {
        val calls = mutableListOf<String>()
        val status = M5PreparationPump().turn(
            submit = { input, streams ->
                assertEquals(M5PreparationInput(1, 2, 3), input)
                assertEquals(1, streams)
                calls += "submit"
                M5Submission.Accepted
            },
            advance = {
                calls += "advance"
                status(M5PreparationState.Ready)
            },
        )

        assertEquals(listOf("advance", "submit", "advance"), calls)
        assertEquals(M5PreparationState.Ready, status?.state)
    }

    @Test
    fun changedRevisionSchedulesExactlyOneNewSubmission() {
        val pump = M5PreparationPump()
        var submissions = 0
        for (revision in listOf(2L, 2L, 3L, 3L)) {
            pump.turn(
                advance = { status().copy(input = M5PreparationInput(1, revision, 3)) },
                submit = { _, _ -> submissions++; M5Submission.Stale },
            )
        }
        assertEquals(2, submissions)
    }

    @Test
    fun disabledConfigurationNeverResubmitsStaleStatus() {
        var advances = 0
        M5PreparationPump().turn(
            submit = { _, _ -> error("disabled pump submitted") },
            advance = {
                advances++
                status().copy(requestedStreams = 0)
            },
        )

        assertEquals(1, advances)
    }

    @Test
    fun unchangedStaleRequestCannotKeepSubmitting() {
        var submissions = 0
        val pump = M5PreparationPump()
        repeat(4) {
            pump.turn(
                submit = { _, _ -> submissions++; M5Submission.Stale },
                advance = { status() },
            )
        }
        assertEquals(1, submissions)
    }

    @Test
    fun unchangedCommittedInputCanReplaceARevokedNativeRequest() {
        val pump = M5PreparationPump()
        var submissions = 0
        var observed = status()
        val submit: (M5PreparationInput, Int) -> M5Submission = { _, _ ->
            submissions++
            observed = status(M5PreparationState.Pending).copy(requestId = submissions.toLong())
            M5Submission.Accepted
        }
        pump.turn({ observed }, submit)
        pump.turn({ observed }, submit)
        observed = status()
        pump.turn({ observed }, submit)
        pump.turn({ observed }, submit)
        assertEquals(2, submissions)
    }

    @Test
    fun terminalRejectionRemainsVisibleUntilNextCommittedInput() {
        val pump = M5PreparationPump()
        repeat(3) { turn ->
            val status = pump.turn(
                advance = { status() },
                submit = { _, _ ->
                    assertEquals(0, turn)
                    M5Submission.ResourceLimited
                },
            )
            assertEquals(M5PreparationState.ResourceLimited, status?.state)
        }
    }

    @Test
    fun openResourceTransactionDoesNotSubmit() {
        val pump = M5PreparationPump()
        val status = status().copy(input = null)
        assertEquals(status, pump.turn({ status }) { _, _ -> error("uncommitted input") })
    }

    @Test
    fun statusDecodesReadyIdentityAndRejectsMalformedVersionOrState() {
        val payload = longArrayOf(1, 3, 2, -1, 2048, 0, 1, 2, 3, 7, 0, 16, 17, 3, 3, 1, 0, 0)
        val status = checkNotNull(M5PreparationStatus.decode(payload))
        assertEquals(M5PreparationInput(1, 2, 3), status.input)
        assertEquals(16L, status.requestId)
        assertEquals(17L, status.preparationGeneration)
        assertEquals(M5PathStatus.Missing, status.fallbackReason)
        assertNull(M5PreparationStatus.decode(payload.copyOf(17)))
        assertNull(M5PreparationStatus.decode(payload.copyOf().also { it[0] = 2 }))
        assertNull(M5PreparationStatus.decode(payload.copyOf().also { it[1] = Long.MAX_VALUE }))
        for ((index, invalid) in listOf(
            2 to 6L, 3 to -2L, 4 to -1L, 5 to 2049L, 5 to 1L, 6 to 0L,
            9 to 2L, 10 to 1L, 11 to 0L, 12 to 0L, 13 to 2L, 14 to 5L,
            15 to 2L, 16 to 1L, 17 to 1L,
        )) {
            assertNull("field $index = $invalid", M5PreparationStatus.decode(payload.copyOf().also {
                it[index] = invalid
            }))
        }
        val active = payload.copyOf().also {
            it[3] = M5PathStatus.Ready.ordinal.toLong()
            it[5] = it[4]
            it[10] = it[9]
            it[16] = it[11]
            it[17] = it[12]
        }
        assertEquals(2048L, M5PreparationStatus.decode(active)?.effectiveLatencySamples)
        val withGlue = active.copyOf(19).also {
            it[0] = 2
            it[18] = 0.625f.toBits().toLong()
        }
        assertEquals(0.625f, M5PreparationStatus.decode(withGlue)?.effectiveGlueMix)
        assertNull(M5PreparationStatus.decode(withGlue.copyOf().also {
            it[3] = M5PathStatus.Invalid.ordinal.toLong()
            it[5] = 0
        }))
        assertNull(M5PreparationStatus.decode(withGlue.copyOf().also { it[18] = Float.NaN.toBits().toLong() }))
        val withGhost = withGlue.copyOf(21).also {
            it[0] = 4
            it[19] = 7
            it[20] = 1
        }
        assertEquals(true, M5PreparationStatus.decode(withGhost)?.effectiveGhostEnabled)
        assertEquals(false, M5PreparationStatus.decode(withGhost.copyOf().also { it[20] = 0 })?.effectiveGhostEnabled)
        assertNull(M5PreparationStatus.decode(withGhost.copyOf().also { it[20] = -1 }))
        val withAuto = withGhost.copyOf(30).also {
            it[0] = 5
            it[21] = 2
            it[22] = 2
            it[23] = 2
            it[24] = 0.92f.toBits().toLong()
            it[25] = 0.97f.toBits().toLong()
            it[26] = 0.83f.toBits().toLong()
            it[27] = 1
            it[28] = 1
            it[29] = 19_200
        }
        val decoded = checkNotNull(M5PreparationStatus.decode(withAuto))
        assertEquals(M5VoiceMode.Auto, decoded.effectiveVoiceMode)
        assertEquals(
            M5VoiceObservation(19_200, M5VoiceRegister.Falsetto, M5VoiceRegister.Falsetto,
                0.92f, 0.97f, 0.83f, valid = true, usingBaseBands = false),
            decoded.voiceObservation,
        )
        assertNull(M5PreparationStatus.decode(withAuto.copyOf().also { it[26] = Float.NaN.toBits().toLong() }))
        assertNull(M5PreparationStatus.decode(withAuto.copyOf().also { it[29] = -1 }))

        val failedV6 = payload.copyOf(31).also {
            it[0] = 6
            it[1] = M5PreparationState.Failed.ordinal.toLong()
            it[2] = M5PathStatus.Invalid.ordinal.toLong()
            it[13] = 0
            it[14] = 0
            it[15] = 0
            it[18] = -1
            it[20] = -1
            it[22] = -1
            it[29] = -1
            it[30] = M5PreparationFailureReason.WorkerFailed.ordinal.toLong()
        }
        assertEquals(M5PreparationFailureReason.WorkerFailed,
            M5PreparationStatus.decode(failedV6)?.failureReason)
        assertEquals(M5PreparationFailureReason.None, M5PreparationStatus.decode(withAuto)?.failureReason)
        assertNull(M5PreparationStatus.decode(failedV6.copyOf().also { it[30] = 99 }))
    }

    private fun status(state: M5PreparationState = M5PreparationState.Stale) =
        checkNotNull(M5PreparationStatus.decode(longArrayOf(
            1, state.ordinal.toLong(), 2, -1, 2048, 0, 1, 2, 3, 1, 0, 0, 0, 0, 0, 0, 0, 0,
        )))
}
