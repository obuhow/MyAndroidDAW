package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/**
 * Spec 013.1 (D1–D9): the clip track move keeps the clip identity (path, trim,
 * pitch data), refuses a full target lane and the recording lane, and is one
 * undo step.
 */
class ClipTrackMoveTest {

    private fun clip(id: Int, trackId: Int) = ClipUi(
        id = id,
        trackId = trackId,
        name = "Take · Track $trackId",
        startFrame = 48_000L * id,
        lengthFrames = 96_000L,
        wavPath = "/session/track_${trackId}_take.wav",
        trimStartFrames = 1_000L,
        totalFrames = 192_000L,
    )

    @Test
    fun moveChangesOnlyTheTrackId() {
        val original = clip(1, trackId = 1)
        val moved = original.copy(trackId = 2)

        assertEquals(2, moved.trackId)
        // D1: the geometry, the path and the analysis data never change.
        assertEquals(original.startFrame, moved.startFrame)
        assertEquals(original.lengthFrames, moved.lengthFrames)
        assertEquals(original.trimStartFrames, moved.trimStartFrames)
        assertEquals(original.totalFrames, moved.totalFrames)
        assertEquals(original.wavPath, moved.wavPath)
        assertEquals(original.waveformPeaks, moved.waveformPeaks)
        assertEquals(original.id, moved.id)
    }

    @Test
    fun moveOntoAnotherTrackIsAllowed() {
        val clips = listOf(clip(1, 1), clip(2, 2))
        assertEquals(
            ClipTrackMoveStatus.OK,
            evaluateClipTrackMove(clips, clipId = 1, targetTrackId = 2),
        )
    }

    @Test
    fun dropBackOntoTheSourceTrackIsANoOp() {
        val clips = listOf(clip(1, 1))
        assertEquals(
            ClipTrackMoveStatus.SAME_TRACK,
            evaluateClipTrackMove(clips, clipId = 1, targetTrackId = 1),
        )
    }

    @Test
    fun fullTargetLaneRefusesTheMove() {
        val targetLane = (1..MAX_CLIPS_PER_TRACK).map { index -> clip(100 + index, trackId = 2) }
        val clips = listOf(clip(1, 1)) + targetLane
        assertEquals(
            ClipTrackMoveStatus.TARGET_FULL,
            evaluateClipTrackMove(clips, clipId = 1, targetTrackId = 2),
        )
        // One free slot left: the move is accepted.
        val notFull = listOf(clip(1, 1)) + targetLane.dropLast(1)
        assertEquals(
            ClipTrackMoveStatus.OK,
            evaluateClipTrackMove(notFull, clipId = 1, targetTrackId = 2),
        )
    }

    @Test
    fun recordingLaneRefusesTheMove() {
        val clips = listOf(clip(1, 1), clip(2, 2))
        assertEquals(
            ClipTrackMoveStatus.RECORDING_TARGET,
            evaluateClipTrackMove(clips, clipId = 1, targetTrackId = 2, recordingTrackId = 2),
        )
        // Without an active recording the same lane accepts the clip.
        assertEquals(
            ClipTrackMoveStatus.OK,
            evaluateClipTrackMove(clips, clipId = 1, targetTrackId = 2, recordingTrackId = null),
        )
    }

    @Test
    fun unknownClipIsNotFound() {
        assertEquals(
            ClipTrackMoveStatus.NOT_FOUND,
            evaluateClipTrackMove(emptyList(), clipId = 42, targetTrackId = 2),
        )
    }

    @Test
    fun undoRestoresTheSourceTrackAndRedoRestoresTheTarget() {
        val before = ProjectSnapshot(
            tracks = listOf(TrackUi(id = 1, name = "Track 1"), TrackUi(id = 2, name = "Track 2")),
            clips = listOf(clip(1, 1)),
            bpm = 120.0,
            timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
        )
        val manager = UndoRedoManager<ProjectSnapshot>()

        manager.push(before)
        val after = before.copy(
            clips = before.clips.map { if (it.id == 1) it.copy(trackId = 2) else it },
        )

        val undone = manager.undo(after)
        assertEquals(1, undone?.clips?.single()?.trackId)
        val redone = manager.redo(undone!!)
        assertEquals(2, redone?.clips?.single()?.trackId)
        assertNull(manager.redo(redone!!))
    }
}
