package com.daw.ui.studio

import java.io.File
import java.util.concurrent.atomic.AtomicLong

/** Stop withdraws Play requests that have not reached the native start boundary. */
internal class TimelinePlaybackRequests {
    private val stopRevision = AtomicLong()

    fun capture(): Long = stopRevision.get()
    fun invalidate() { stopRevision.incrementAndGet() }
    fun isCurrent(revision: Long): Boolean = stopRevision.get() == revision
}

/** Updated with the native lanes under the session engine lock. Null paths cannot be retried. */
internal class MissingTimelineAudio {
    private val byTrack = mutableMapOf<Int, List<ClipUi>>()

    fun retainTracks(trackIds: Set<Int>) {
        byTrack.keys.retainAll(trackIds)
    }

    fun loadLane(trackId: Int, clips: List<ClipUi>, load: (ClipUi) -> Boolean, unreadable: (String) -> Unit): Boolean {
        val missing = mutableListOf<ClipUi>()
        var accepted = true
        for (clip in clips) {
            if (load(clip)) continue
            val path = clip.wavPath
            if (path != null && File(path).isFile) {
                unreadable(path)
                accepted = false
            } else {
                missing += clip
            }
        }
        if (missing.isEmpty()) byTrack.remove(trackId) else byTrack[trackId] = missing
        return accepted
    }

    fun contains(trackId: Int, clipId: Int): Boolean = byTrack[trackId].orEmpty().any { it.id == clipId }

    fun paths(): Set<String> = byTrack.values.flatten().mapNotNull { it.wavPath }.toSet()

    fun message(): String? = byTrack.values.sumOf { it.size }.takeIf { it > 0 }?.let {
        "$it WAV file(s) missing; affected clips are silent until the files are restored"
    }
}

internal fun hasRecoveredAudio(paths: Set<String>): Boolean = paths.any { File(it).isFile }

internal suspend fun syncTimelineForPlayback(
    requiresRepair: Boolean,
    restoredAudio: suspend () -> Boolean,
    rebuild: suspend (repair: Boolean) -> Boolean,
): Boolean = if (requiresRepair || restoredAudio()) rebuild(requiresRepair) else true

/** Both Play buttons use the same recovery boundary before starting native transport. */
internal suspend fun playTimeline(
    playing: Boolean,
    selectedClipStart: Long?,
    stop: suspend () -> Unit,
    synchronizeIfNeeded: suspend () -> Boolean,
    isCurrent: () -> Boolean = { true },
    start: suspend (Long?) -> Unit,
) {
    if (!isCurrent()) return
    if (playing) {
        stop()
        if (selectedClipStart != null) return
    }
    if (!synchronizeIfNeeded() || !isCurrent()) return
    start(selectedClipStart)
}
