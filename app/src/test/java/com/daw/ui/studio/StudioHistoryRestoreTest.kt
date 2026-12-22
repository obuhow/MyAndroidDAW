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
        var rejectRole: TrackRole? = null
        var rejectParameters = false
        var nativeRole = after.tracks.single().role

        suspend fun restore(undo: Boolean) {
            restoreHistory(
                undo = undo,
                history = history,
                snapshot = { current },
                commit = { target, reload, changedTracks, canCommit ->
                    if (reload) commands += "geometry:${target.clips.single().startFrame}"
                    else changedTracks.forEach { commands += "mix:${it.gainDb}" }
                    val accepted = canCommit() && !rejectParameters && changedTracks.none { it.role == rejectRole }
                    if (accepted) {
                        nativeRole = target.tracks.single().role
                        current = target
                    }
                    accepted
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
            listOf("geometry:10", "published", "geometry:11", "published"),
            editor.commands,
        )
    }

    @Test
    fun undoAndRedoArmAndInputWithoutTouchingPlaybackStrips() = runBlocking {
        val edited = original.copy(tracks = original.tracks.map { it.copy(armed = true, input = TrackInput.IN_2) })
        val editor = Editor(original, edited)
        editor.restore(undo = true)
        assertEquals(original, editor.current)
        editor.restore(undo = false)
        assertEquals(edited, editor.current)
        assertEquals(listOf("published", "published"), editor.commands)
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
            listOf("mix:0.0", "published", "mix:-6.0", "published"),
            editor.commands,
        )
    }

    @Test
    fun m5UndoLeavesGeometryUntouchedOnRejectionWithoutConsumingHistory() = runBlocking {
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
        assertEquals(listOf("geometry:10"), editor.commands)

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
        assertEquals(listOf("mix:0.0"), editor.commands)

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

    @Test
    fun voiceSectionOnlyUndoRedoPreservesHistoryOnRejectionWithoutReloadingPcm() = runBlocking {
        val edited = original.copy(voiceSections = listOf(ProjectVoiceSection(10, 20, "falsetto")))
        val editor = Editor(original, edited)
        editor.rejectParameters = true
        editor.restore(undo = true)
        assertEquals(edited, editor.current)
        assertTrue(editor.history.canUndo)
        assertFalse(editor.history.canRedo)
        assertEquals(emptyList<String>(), editor.commands)
        editor.rejectParameters = false
        editor.restore(undo = true)
        assertEquals(original, editor.current)
        editor.restore(undo = false)
        assertEquals(edited, editor.current)
        assertEquals(listOf("published", "published"), editor.commands)
    }

    @Test
    fun keysRoleOnlyUndoRedoCommitsNativeStripWithoutReloadingPcm() = runBlocking {
        val riff = original.copy(
            tracks = original.tracks.map {
                it.copy(role = TrackRole.KEYS, m5KeysRole = M5KeysRole.RIFF)
            },
        )
        val bass = riff.copy(
            tracks = riff.tracks.map { it.copy(m5KeysRole = M5KeysRole.BASS) },
        )
        val editor = Editor(riff, bass)

        editor.restore(undo = true)
        assertEquals(riff, editor.current)
        editor.restore(undo = false)
        assertEquals(bass, editor.current)
        assertEquals(listOf("mix:0.0", "published", "mix:0.0", "published"), editor.commands)
    }
}
