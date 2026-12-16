package com.daw.ui.studio

import com.daw.ui.restoreHistory
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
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

        suspend fun restore(undo: Boolean) {
            restoreHistory(
                undo = undo,
                history = history,
                snapshot = { current },
                applySnapshot = {
                    assertTrue(updating)
                    current = it
                    true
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
                    true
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
}
