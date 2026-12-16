package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ProjectEditControllerTest {
    private fun state(gain: Float) = ProjectSnapshot(
        tracks = listOf(TrackUi(id = 1, name = "Track", gainDb = gain)),
        clips = emptyList(),
        bpm = 120.0,
        timeSignature = TimeSignatureUi(4, 4),
        masterGainDb = 0f,
    )

    @Test
    fun dragThenResetCreatesOneUndoAndRedoRestoresReset() {
        val edits = ProjectEditController<ProjectSnapshot>()
        val history = UndoRedoManager<ProjectSnapshot>()
        val original = state(-8f)
        var current = original

        edits.begin(current)
        current = state(-3f) // drag updates are live
        current = state(0f) // double-tap reset within the same edit transaction
        history.push(requireNotNull(edits.finish(current)))

        assertEquals(1, history.undoSteps)
        assertEquals(original, history.undo(current).also { current = it!! })
        assertEquals(state(0f), history.redo(original).also { current = it!! })
        assertEquals(1, history.undoSteps)
        assertTrue(history.canUndo)
    }

    @Test
    fun unchangedResetAndCancelledBeforeChangeCreateNoHistory() {
        val edits = ProjectEditController<ProjectSnapshot>()
        val current = state(0f)

        edits.begin(current)
        assertNull(edits.finish(current))
        edits.begin(current)
        edits.cancel()
        assertNull(edits.finish(state(1f)))
    }

    @Test
    fun deletedStyleDoesNotReturnInHistoryWhenAnEarlierGestureFinishes() {
        val edits = ProjectEditController<ProjectSnapshot>()
        val before = state(0f)
        edits.begin(before.copy(presetId = "deleted"))
        edits.rewrite { if (it.presetId == "deleted") it.withoutStylePreset() else it }
        assertEquals(before, edits.finish(state(1f)))
    }
}
