package com.daw.ui.studio

import com.daw.ui.restoreHistory
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StudioHistoryRestoreTest {
    private val original = ProjectSnapshot(
        tracks = listOf(TrackUi(id = 1, name = "Vocal", role = TrackRole.VOCAL)),
        clips = listOf(ClipUi(id = 1, trackId = 1, name = "clip", startFrame = 10, lengthFrames = 4)),
        bpm = 120.0,
        timeSignature = TimeSignatureUi(4, 4),
        masterGainDb = 0f,
    )

    private class Editor(before: ProjectSnapshot, after: ProjectSnapshot) {
        val history = UndoRedoManager<ProjectSnapshot>().apply { push(before) }
        var current = after
        val commands = mutableListOf<String>()
        var updating = false
        var rejectRole: TrackRole? = null
        var rejectParameters = false
        var nativeRole = after.tracks.single().role

        suspend fun restore(undo: Boolean) {
            restoreHistory(
                undo = undo,
                history = history,
                snapshot = { current },
                applySnapshot = {
                    assertTrue(updating)
                    assertEquals(nativeRole, it.tracks.single().role)
                    if (!rejectParameters) current = it
                    !rejectParameters
                },
                withResourceUpdate = { update ->
                    commands += "begin"
                    updating = true
                    try {
                        assertTrue(update())
                    } finally {
                        updating = false
                        commands += "finish"
                    }
                },
                syncTracks = { tracks, clips ->
                    assertTrue(updating)
                    assertEquals(current.tracks, tracks)
                    commands += "geometry:${clips.single().startFrame}"
                    true
                },
                updateTrackMix = {
                    assertTrue(updating)
                    commands += "mix:${it.gainDb}"
                    if (it.role == rejectRole) false else {
                        nativeRole = it.role
                        true
                    }
                },
                onRestored = { commands += "published" },
            )
        }
    }

    @Test
    fun undoAndRedoRestoreGeometryWithGatedLaneReloads() = runBlocking {
        val edited = original.copy(clips = original.clips.map { it.copy(startFrame = 11) })
        val editor = Editor(original, edited)
        editor.restore(undo = true)
        assertEquals(original, editor.current)
        editor.restore(undo = false)
        assertEquals(edited, editor.current)
        assertEquals(
            listOf("begin", "geometry:10", "published", "finish",
                "begin", "geometry:11", "published", "finish"),
            editor.commands,
        )
    }

    @Test
    fun undoAndRedoRestoreMixWithoutReloadingUnchangedPcm() = runBlocking {
        val edited = original.copy(tracks = original.tracks.map { it.copy(gainDb = -6f) })
        val editor = Editor(original, edited)
        editor.restore(undo = true)
        assertEquals(original, editor.current)
        editor.restore(undo = false)
        assertEquals(edited, editor.current)
        assertEquals(
            listOf("begin", "mix:0.0", "published", "finish",
                "begin", "mix:-6.0", "published", "finish"),
            editor.commands,
        )
    }

    @Test
    fun m5UndoRestoresOldGeometryOnRejectionWithoutConsumingHistory() = runBlocking {
        val preset = authoredM5Preset()
        val edited = original.copy(
            clips = original.clips.map { it.copy(startFrame = 11) },
            m5 = preset.m5, presetId = "preset-1", stylePreset = preset,
        )
        val editor = Editor(original, edited)
        editor.rejectParameters = true
        editor.restore(undo = true)
        assertEquals(edited, editor.current)
        assertTrue(editor.history.canUndo)
        assertFalse(editor.history.canRedo)
        assertEquals(listOf("begin", "geometry:10", "geometry:11", "finish"), editor.commands)

        editor.rejectParameters = false
        editor.restore(undo = true)
        assertEquals(original, editor.current)
        editor.restore(undo = false)
        assertEquals(edited, editor.current)
    }

    @Test
    fun roleOnlyUndoRedoKeepsHistoryOnNativeRejectionAndRecovers() = runBlocking {
        val other = original.copy(tracks = original.tracks.map { it.copy(role = TrackRole.OTHER) })
        val bass = original.copy(tracks = original.tracks.map { it.copy(role = TrackRole.BASS) })
        val editor = Editor(bass, original)
        editor.rejectRole = TrackRole.BASS
        editor.restore(undo = true)
        assertEquals(original, editor.current)
        assertEquals(TrackRole.VOCAL, editor.nativeRole)
        assertTrue(editor.history.canUndo)
        assertEquals(listOf("begin", "mix:0.0", "mix:0.0", "finish"), editor.commands)

        editor.rejectRole = null
        editor.restore(undo = true)
        assertEquals(bass, editor.current)
        editor.restore(undo = false)
        assertEquals(original, editor.current)
        val replacement = Editor(other, bass)
        replacement.restore(undo = true)
        assertEquals(other, replacement.current)
        replacement.restore(undo = false)
        assertEquals(bass, replacement.current)
    }
}
