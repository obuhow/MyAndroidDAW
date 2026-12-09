package com.daw.ui.studio

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

/** Allocates identities for the lifetime of the editor, including across project restores. */
internal class ClipOperations {
    class Reservation internal constructor(val id: Int, internal val generation: Long) {
        internal var consumed = false
    }

    private var lastId = 0
    private var generation = 0L

    @Synchronized
    fun observe(clips: List<ClipUi>) {
        lastId = maxOf(lastId, clips.maxOfOrNull { it.id } ?: 0)
    }

    @Synchronized
    fun replaceProject(clips: List<ClipUi>) {
        generation++
        observe(clips)
    }

    @Synchronized
    fun reserve(): Reservation? {
        if (lastId == Int.MAX_VALUE) return null
        return Reservation(++lastId, generation)
    }

    @Synchronized
    fun isCurrent(reservation: Reservation): Boolean =
        reservation.generation == generation && !reservation.consumed

    @Synchronized
    fun canCommit(reservation: Reservation, trackId: Int, clips: List<ClipUi>): Boolean =
        isCurrent(reservation) && clips.none { it.id == reservation.id } &&
            clips.count { it.trackId == trackId } < MAX_CLIPS_PER_TRACK

    /** Preview clips are projections of a reservation and are never in [clips]. */
    @Synchronized
    fun commit(
        reservation: Reservation,
        clip: ClipUi,
        clips: List<ClipUi>,
        beforeCommit: () -> Unit,
    ): List<ClipUi>? {
        if (clip.id != reservation.id || !canCommit(reservation, clip.trackId, clips)) return null
        beforeCommit()
        reservation.consumed = true
        return clips + clip
    }

    /** Claims cleanup once, even when a project switch invalidated the reservation. */
    @Synchronized
    fun discard(reservation: Reservation): Boolean {
        if (reservation.consumed) return false
        reservation.consumed = true
        return true
    }
}

internal data class RecordingTake(
    val identity: ClipOperations.Reservation,
    val trackId: Int,
    val wavPath: String,
    val startFrame: Long = 0L,
    val lengthFrames: Long = 0L,
) {
    fun clip(length: Long, peaks: List<Float>) = ClipUi(
        id = identity.id,
        trackId = trackId,
        name = "Take · Track $trackId",
        startFrame = startFrame,
        lengthFrames = length,
        totalFrames = length,
        waveformPeaks = peaks,
        wavPath = wavPath,
    )
}

internal data class RecordingCompletion(val take: RecordingTake, val error: String)

/** One unacknowledged completion blocks the next start. Polling cannot clear it. */
internal class RecordingCompletionState {
    var value by mutableStateOf<RecordingCompletion?>(null)
    private set

    fun preview(
        pending: RecordingTake?,
        frames: Long,
        peaks: List<Float>,
        operations: ClipOperations,
    ): ClipUi? {
        val result = value
        val take = (if (result == null) pending else result.take.takeIf { result.error.isEmpty() })
            ?: return null
        if (!operations.isCurrent(take.identity)) return null
        return take.clip(take.lengthFrames.takeIf { it > 0 } ?: frames.coerceAtLeast(1L), peaks)
    }

    @Synchronized
    fun publish(result: RecordingCompletion) {
        check(value == null)
        value = result
    }

    @Synchronized
    fun acknowledge(result: RecordingCompletion) {
        if (value === result) value = null
    }
}
