package com.daw.ui.studio

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

class ClipOperationsTest {
    private val operations = ClipOperations()
    private val completions = RecordingCompletionState()
    private val history = UndoRedoManager<List<ClipUi>>()
    private var clips = listOf(ClipUi(40, 1, "Existing", 0, 64, wavPath = "existing.wav"))

    init {
        operations.observe(clips)
    }

    private fun take() = RecordingTake(
        checkNotNull(operations.reserve()), 1, "take.wav", startFrame = 2048L,
    )

    private fun commit(take: RecordingTake): Boolean {
        val clip = take.clip(take.lengthFrames, listOf(0.25f))
        clips = operations.commit(take.identity, clip, clips) { history.push(clips) } ?: return false
        return true
    }

    @Test
    fun previewBecomesOneFinishedClipWithSameIdAndExactPlacement() {
        val pending = take()
        val preview = checkNotNull(completions.preview(pending, 32, listOf(0.1f), operations))
        assertEquals(listOf(40), clips.map { it.id })
        val finished = pending.copy(startFrame = 2056L, lengthFrames = 64)
        val result = RecordingCompletion(finished, "")
        completions.publish(result)
        assertTrue(commit(finished))
        assertNull(completions.preview(null, 32, listOf(0.1f), operations))
        completions.acknowledge(result)
        assertEquals(listOf(40, preview.id), clips.map { it.id })
        assertEquals(2056L, clips.last().startFrame)
        assertEquals(64L, clips.last().lengthFrames)
        assertEquals(listOf(0.25f), clips.last().waveformPeaks)
    }

    @Test
    fun stopWithoutPreviewCommitsOnceAndUndoRedoIsOneStep() {
        val original = clips
        val finished = take().copy(lengthFrames = 64)
        assertTrue(commit(finished))
        assertFalse(commit(finished))
        assertFalse(operations.discard(finished.identity))
        assertEquals(1, history.undoSteps)
        val saved = clips
        clips = checkNotNull(history.undo(clips))
        assertEquals(original, clips)
        assertFalse(commit(finished)) // A late delivery cannot undo the user's Undo.
        clips = checkNotNull(history.redo(clips))
        operations.observe(clips)
        assertEquals(saved, clips)
        assertEquals(1, history.undoSteps)
    }

    @Test
    fun delayedObserverReceivesFailureWithoutSavingPreview() = runBlocking {
        val observe = CompletableDeferred<Unit>()
        val pending = take()
        assertEquals(pending.identity.id, completions.preview(pending, 32, emptyList(), operations)?.id)
        val observer = async {
            observe.await()
            val failure = checkNotNull(completions.value)
            assertTrue(operations.discard(failure.take.identity))
            completions.acknowledge(failure)
            failure.error
        }
        completions.publish(RecordingCompletion(pending, "Input disconnected"))
        assertNull(completions.preview(null, 32, emptyList(), operations))
        assertFalse(observer.isCompleted)
        observe.complete(Unit)
        assertEquals("Input disconnected", observer.await())
        assertEquals(listOf(40), clips.map { it.id })
        assertEquals(0, history.undoSteps)
        assertNull(completions.value)
        assertFalse(operations.discard(pending.identity))
    }

    @Test
    fun oldAcknowledgementCannotClearNextTake() {
        val failed = RecordingCompletion(take(), "WAV write failed")
        completions.publish(failed)
        assertTrue(operations.discard(failed.take.identity))
        completions.acknowledge(failed)

        val next = RecordingCompletion(take().copy(lengthFrames = 64), "")
        completions.publish(next)
        completions.acknowledge(failed)
        assertSame(next, completions.value)
        assertNotEquals(failed.take.identity.id, next.take.identity.id)
        assertTrue(commit(next.take))
        assertEquals(1, history.undoSteps)
    }

    @Test
    fun concurrentImportsReserveDistinctIdsBeforeEitherCommits() = runBlocking {
        val start = CompletableDeferred<Unit>()
        val first = async(Dispatchers.Default) { start.await(); take() }
        val second = async(Dispatchers.Default) { start.await(); take() }
        start.complete(Unit)
        val (a, b) = first.await() to second.await()
        assertEquals(setOf(41, 42), setOf(a.identity.id, b.identity.id))
        assertTrue(commit(b.copy(lengthFrames = 128)))
        assertTrue(commit(a.copy(lengthFrames = 256)))
        assertEquals(3, clips.map { it.id }.distinct().size)
    }

    @Test
    fun importAndRecordingFinalizeInEitherOrderWithDistinctIds() = runBlocking {
        for (recordingFirst in listOf(false, true)) {
            val pending = take()
            val releaseImport = CompletableDeferred<Unit>()
            val importReserved = CompletableDeferred<RecordingTake>()
            val importing = launch {
                val imported = take().copy(wavPath = "import.wav", lengthFrames = 128)
                importReserved.complete(imported)
                releaseImport.await()
                assertTrue(commit(imported))
            }
            val imported = importReserved.await()
            assertNotEquals(pending.identity.id, imported.identity.id)
            if (!recordingFirst) {
                releaseImport.complete(Unit)
                importing.join()
            }
            assertTrue(commit(pending.copy(lengthFrames = 64)))
            releaseImport.complete(Unit)
            importing.join()
        }
        assertEquals(5, clips.map { it.id }.distinct().size)
        assertEquals(4, history.undoSteps)
    }

    @Test
    fun delayedPreviousProjectResultCannotReplaceRestoredClip() = runBlocking {
        val late = take().copy(lengthFrames = 64)
        val deliver = CompletableDeferred<Unit>()
        val worker = async { deliver.await(); commit(late) }
        clips = listOf(ClipUi(400, 1, "Restored", 128, 128, wavPath = late.wavPath))
        operations.replaceProject(clips)
        deliver.complete(Unit)
        assertFalse(worker.await())
        assertEquals(listOf(400), clips.map { it.id })
        assertEquals(0, history.undoSteps)
        assertEquals(401, take().identity.id)
    }

    @Test
    fun fullTrackRejectsReservedTakeWithoutChangingExistingClips() {
        val pending = take()
        clips = List(MAX_CLIPS_PER_TRACK) { ClipUi(100 + it, 1, "Existing", 0, 64) }
        operations.observe(clips)
        val existing = clips
        assertFalse(commit(pending.copy(lengthFrames = 64)))
        assertSame(existing, clips)
        assertEquals(0, history.undoSteps)
        assertTrue(operations.discard(pending.identity))
        assertTrue(take().identity.id > existing.last().id)
    }
}
