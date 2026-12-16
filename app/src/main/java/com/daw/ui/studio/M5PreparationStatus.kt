package com.daw.ui.studio

enum class M5PreparationState {
    Disabled, Pending, Rendering, Ready, Active, Cancelled, Failed, ResourceLimited, Stale, Shutdown, Deferred,
}

enum class M5PathStatus { Disabled, Ready, Missing, Stale, Invalid, Unavailable }

/** Native identity of one committed preparation input, within this engine session. */
data class M5PreparationInput(val generation: Long, val sourceRevision: Long, val settingsRevision: Long)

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
) {
    val fallbackReason: M5PathStatus?
        get() = if (requestedStreams != 0 && effectiveStreams == 0) {
            (blockResult ?: selection).takeUnless { it == M5PathStatus.Ready || it == M5PathStatus.Disabled }
                ?: M5PathStatus.Unavailable
        } else null

    companion object {
        /** V1 fixed-width JNI record; enums are zero-based, 0 IDs mean absent, -1 means no block yet. */
        internal fun decode(values: LongArray?): M5PreparationStatus? {
            if (values == null || values.size != 18 || values[0] != 1L) return null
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
            return M5PreparationStatus(
                state, selection, block, values[4], values[5],
                values[6].takeIf { it != 0L }?.let { M5PreparationInput(it, values[7], values[8]) },
                values[9].toInt(), values[10].toInt(), values[11], values[12], values[13].toInt(),
                values[14].toInt(), values[15] == 1L, values[16], values[17],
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
            when (submission) {
                M5Submission.Invalid, M5Submission.ResourceLimited -> Unit
                else -> return advance()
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
