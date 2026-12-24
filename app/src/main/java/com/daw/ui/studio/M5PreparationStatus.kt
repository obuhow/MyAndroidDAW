package com.daw.ui.studio

enum class M5PreparationState {
    Disabled, Pending, Rendering, Ready, Active, Cancelled, Failed, ResourceLimited, Stale, Shutdown, Deferred,
}

enum class M5PathStatus { Disabled, Ready, Missing, Stale, Invalid, Unavailable }
enum class M5VoiceMode { Base, Manual, Auto, Section }
enum class M5VoiceRegister { Unknown, Chest, Falsetto }
enum class M5PreparationFailureReason {
    None, InvalidContext, InvalidStreams, InvalidRange, MissingBassPcm, MissingVocalPcm,
    MissingKeysSendPcm, InvalidPcmSource, InvalidVoicePolicy, ResourceLimited, WorkerFailed,
    ActivationUnavailable,
}

data class M5VoiceObservation(
    val sampleIndex: Long,
    val register: M5VoiceRegister,
    val effectiveProfile: M5VoiceRegister?,
    val balance: Float,
    val pitchConfidence: Float,
    val classifierConfidence: Float,
    val valid: Boolean,
    val usingBaseBands: Boolean,
)

/** Native identity of one committed preparation input, within this engine session. */
data class M5PreparationInput(val generation: Long, val sourceRevision: Long, val settingsRevision: Long)

internal data class M5ConfigurationAck(
    val changed: Boolean,
    val projectKey: Long,
    val committed: M5PreparationInput,
    val expectedSettingsRevision: Long,
    val configurationIdentity: Long,
    val voiceCalibrationMask: Int,
) {
    companion object {
        fun decode(result: Int, values: LongArray, validateOnly: Boolean = false): M5ConfigurationAck? {
            val acceptedResult = if (validateOnly) 6 else 5
            if (values.size != 7 || (result != 4 && result != acceptedResult)) return null
            val (project, generation, source, expected, accepted) = values
            val identity = values[5]
            val changed = result == 5
            // A geometry-only commit is Accepted and can leave the settings revision intact.
            if (project == 0L || generation <= 0 || source <= 0 || expected <= 0 || identity != accepted ||
                values[6] !in 0L..3L ||
                (accepted != expected && (!changed || accepted - 1 != expected))
            ) return null
            return M5ConfigurationAck(
                changed, project, M5PreparationInput(generation, source, accepted), expected, identity,
                values[6].toInt(),
            )
        }
    }
}

data class M5PreparationStatus(
    val state: M5PreparationState,
    val selection: M5PathStatus,
    val blockResult: M5PathStatus?,
    val declaredLatencySamples: Long,
    val effectiveLatencySamples: Long,
    val input: M5PreparationInput?,
    val requestedStreams: Int,
    val effectiveStreams: Int,
    val requestId: Long,
    val preparationGeneration: Long,
    val completedStreams: Int,
    val requiredStreamCount: Int,
    val ready: Boolean,
    val activeRequestId: Long,
    val activeGeneration: Long,
    val effectiveGlueMix: Float? = null,
    val effectiveConfigurationIdentity: Long? = null,
    val effectiveGhostEnabled: Boolean? = null,
    val effectiveVoiceMode: M5VoiceMode = M5VoiceMode.Base,
    val voiceObservation: M5VoiceObservation? = null,
    val failureReason: M5PreparationFailureReason = M5PreparationFailureReason.None,
) {
    val fallbackReason: M5PathStatus?
        get() = if (requestedStreams != 0 && effectiveStreams == 0) {
            (blockResult ?: selection).takeUnless { it == M5PathStatus.Ready || it == M5PathStatus.Disabled }
                ?: M5PathStatus.Unavailable
        } else null

    companion object {
        /** Fixed-width JNI record; enums are zero-based, 0 IDs mean absent. */
        internal fun decode(values: LongArray?): M5PreparationStatus? {
            val width = when (values?.firstOrNull()) {
                1L -> 18
                2L -> 19
                3L -> 20
                4L -> 21
                5L -> 30
                6L -> 31
                else -> return null
            }
            if (values == null || values.size != width) return null
            val state = M5PreparationState.entries.firstOrNull { it.ordinal.toLong() == values[1] } ?: return null
            val selection = M5PathStatus.entries.firstOrNull { it.ordinal.toLong() == values[2] } ?: return null
            val block = M5PathStatus.entries.firstOrNull { it.ordinal.toLong() == values[3] }
            if ((block == null && values[3] != -1L) || values[4] < 0 || values[5] !in 0..values[4]) return null
            if (values[6] < 0 || (values[6] == 0L && (values[7] != 0L || values[8] != 0L))) return null
            if ((values[9] != 0L && values[9] !in 1L..15L step 2) ||
                (values[10] != 0L && values[10] !in 1L..15L step 2)) return null
            if (values[14] !in 0..4 || values[13] !in 0..values[14] || values[15] !in 0..1) return null
            if (values[12] != 0L && values[11] == 0L) return null
            if (values[14] != 0L && values[12] == 0L) return null
            if ((values[16] == 0L) != (values[17] == 0L) ||
                (values[10] != 0L && values[16] == 0L) || (block != null && values[16] == 0L) ||
                (values[5] != 0L && (values[10] == 0L || block != M5PathStatus.Ready)) ||
                (values[15] == 1L &&
                    (values[12] == 0L || values[14] == 0L || values[13] != values[14]))) return null
            val glueBits = values.getOrNull(18)
            val glueMix = glueBits?.takeIf { it != -1L }?.let { Float.fromBits(it.toInt()) }
            if (glueBits != null && glueMix != null && (glueBits !in 0..Int.MAX_VALUE.toLong() ||
                    glueMix !in 0f..1f || block != M5PathStatus.Ready || values[10] == 0L)
            ) return null
            val effectiveConfiguration = values.getOrNull(19)
            if (effectiveConfiguration != null &&
                (effectiveConfiguration < 0 || (effectiveConfiguration == 0L) != (values[10] == 0L))
            ) return null
            val ghost = values.getOrNull(20)
            if (ghost != null && (ghost !in -1L..1L ||
                    (ghost != -1L) != (block == M5PathStatus.Ready && values[10] != 0L))
            ) return null
            val failure = values.getOrNull(30)?.let {
                M5PreparationFailureReason.entries.getOrNull(it.toInt())
            } ?: M5PreparationFailureReason.None
            if (values.getOrNull(30) != null && failure == M5PreparationFailureReason.None &&
                values[30] != 0L) return null
            val voiceMode = if (width >= 30) {
                M5VoiceMode.entries.firstOrNull { it.ordinal.toLong() == values[21] } ?: return null
            } else M5VoiceMode.Base
            val voice = if (width < 30) null else if (values[22] == -1L) {
                if (voiceMode != M5VoiceMode.Base || (23..28).any { values[it] != 0L } || values[29] != -1L)
                    return null
                null
            } else {
                if (block != M5PathStatus.Ready || values[10] == 0L ||
                    values[22] !in 0L..2L || values[23] !in 0L..2L ||
                    values[27] !in 0L..1L || values[28] !in 0L..1L || values[29] < 0L
                ) return null
                fun unitFloat(index: Int): Float? = values[index]
                    .takeIf { it in 0L..Int.MAX_VALUE.toLong() }
                    ?.let { Float.fromBits(it.toInt()) }
                    ?.takeIf { it in 0f..1f }
                M5VoiceObservation(
                    values[29],
                    M5VoiceRegister.entries[values[22].toInt()],
                    values[23].takeIf { it != 0L }?.let { M5VoiceRegister.entries[it.toInt()] },
                    unitFloat(24) ?: return null, unitFloat(25) ?: return null,
                    unitFloat(26) ?: return null, values[27] == 1L, values[28] == 0L,
                )
            }
            return M5PreparationStatus(
                state, selection, block, values[4], values[5],
                values[6].takeIf { it != 0L }?.let { M5PreparationInput(it, values[7], values[8]) },
                values[9].toInt(), values[10].toInt(), values[11], values[12], values[13].toInt(),
                values[14].toInt(), values[15] == 1L, values[16], values[17], glueMix,
                effectiveConfiguration?.takeIf { it != 0L },
                ghost?.takeIf { it != -1L }?.let { it == 1L },
                voiceMode, voice,
                failure,
            )
        }
    }
}

internal enum class M5Submission {
    Accepted, Coalesced, ResourceLimited, Invalid, Stale, Cancelled, Shutdown, Backpressured;

    companion object {
        fun decode(value: Int) = entries.getOrNull(value) ?: Invalid
    }
}

/** Single IO pump. Committed native revisions are the retry key, including for ineligible inputs. */
internal class M5PreparationPump {
    private var attempted: M5PreparationInput? = null
    private var submission: M5Submission? = null

    fun reset() {
        attempted = null
        submission = null
    }

    fun turn(
        advance: () -> M5PreparationStatus?,
        submit: (M5PreparationInput, Int) -> M5Submission,
    ): M5PreparationStatus? {
        val status = advance() ?: return null
        val input = status.input ?: return status
        if (status.requestedStreams == 0 || status.state == M5PreparationState.Shutdown) {
            return status
        }
        // An unchanged resource transaction can revoke a native request without editing
        // either revision. Recover that request even if the open transaction went unobserved.
        val revoked = status.state == M5PreparationState.Stale && status.requestId == 0L &&
            (submission == M5Submission.Accepted || submission == M5Submission.Coalesced ||
                submission == M5Submission.Backpressured)
        if (attempted != input || revoked) {
            attempted = input
            submission = submit(input, status.requestedStreams)
            val refreshed = advance()
            return when (submission) {
                M5Submission.Invalid -> refreshed?.copy(
                    state = M5PreparationState.Failed,
                    selection = M5PathStatus.Invalid,
                ) ?: status.copy(state = M5PreparationState.Failed, selection = M5PathStatus.Invalid)
                M5Submission.ResourceLimited -> refreshed?.copy(
                    state = M5PreparationState.ResourceLimited,
                    selection = M5PathStatus.Unavailable,
                ) ?: status.copy(
                    state = M5PreparationState.ResourceLimited,
                    selection = M5PathStatus.Unavailable,
                )
                else -> refreshed
            }
        }
        return when (submission) {
            // Backpressure is retained natively as one deferred intent and advanced by later turns.
            M5Submission.Invalid -> status.copy(state = M5PreparationState.Failed, selection = M5PathStatus.Invalid)
            M5Submission.ResourceLimited -> status.copy(state = M5PreparationState.ResourceLimited, selection = M5PathStatus.Unavailable)
            else -> status
        }
    }
}
