package com.daw.ui.components

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Spec 013, package M3: the loader's state machine, covered with a fake analyzer
 * on `Dispatchers.Unconfined` (runs synchronously until the first suspension —
 * no coroutines-test dependency needed).
 */
class PitchAnalysisLoaderTest {

    private val request = PitchClipRequest(
        wavPath = "/takes/take1.wav",
        trimStartFrames = 0L,
        lengthFrames = 480_000L,
    )

    /** [sr, hop, count] + 6 floats per frame — the native packed layout. */
    private fun packed(vararg frames: PitchFrame): FloatArray {
        val out = FloatArray(3 + frames.size * 6)
        out[0] = 48000f
        out[1] = 512f
        out[2] = frames.size.toFloat()
        frames.forEachIndexed { i, f ->
            val base = 3 + i * 6
            out[base] = f.frameIndex.toFloat()
            out[base + 1] = if (f.voiced) 1f else 0f
            out[base + 2] = f.freqHz
            out[base + 3] = f.midiNote.toFloat()
            out[base + 4] = f.cents
            out[base + 5] = f.confidence
        }
        return out
    }

    private fun voice(index: Long, midi: Int = 60) = PitchFrame(
        frameIndex = index,
        voiced = true,
        freqHz = 440f,
        midiNote = midi,
        cents = 0f,
        confidence = 0.95f,
    )

    private class FakeAnalyzer(var result: FloatArray) {
        var calls = 0
        var fail: Boolean = false
        var failMessage: String = "analysis failed"

        suspend fun analyze(request: PitchClipRequest, algo: Int): FloatArray {
            calls++
            if (fail) error(failMessage)
            return result
        }
    }

    private fun loader(analyzer: suspend (PitchClipRequest, Int) -> FloatArray) =
        PitchAnalysisLoader(analyzer = analyzer, dispatcher = Dispatchers.Unconfined)

    @Test
    fun firstOpenRunsTheAnalysisAndBecomesReady() {
        val fake = FakeAnalyzer(packed(voice(0), voice(1)))
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(request, 1)

        val ready = loader.state.value as PitchAnalysisState.Ready
        assertEquals(2, ready.frames.size)
        assertEquals(1, fake.calls)
    }

    @Test
    fun repeatedOpenUsesTheCacheWithoutReAnalysis() {
        val fake = FakeAnalyzer(packed(voice(0)))
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(request, 1)
        loader.load(request, 1)
        loader.load(request, 1)

        assertTrue(loader.state.value is PitchAnalysisState.Ready)
        assertEquals(1, fake.calls)
    }

    @Test
    fun algoToggleThereAndBackRunsTwice() {
        val fake = FakeAnalyzer(packed(voice(0)))
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(request, 1) // MPM run
        loader.load(request, 0) // YIN run
        loader.load(request, 1) // back to MPM — cached

        assertEquals(2, fake.calls)
    }

    @Test
    fun cancelOnCloseLeavesStateUnchangedAndCacheEmpty() {
        val fake = FakeAnalyzer(packed(voice(0)))
        var suspended = true
        val loader = loader { req, algo ->
            if (suspended) {
                suspendCancellableCoroutine<FloatArray> { } // never resumes
            } else {
                fake.analyze(req, algo)
            }
        }

        loader.load(request, 1) // suspends in the fake analyzer
        assertTrue(loader.state.value is PitchAnalysisState.Loading)

        loader.cancel()
        assertTrue(loader.state.value is PitchAnalysisState.Loading)

        // The cancelled run never reached the cache, so a fresh open re-analyzes.
        suspended = false
        loader.load(request, 1)
        assertEquals(1, fake.calls)
        assertTrue(loader.state.value is PitchAnalysisState.Ready)
    }

    @Test
    fun emptyResultBecomesEmptyAndIsNeverCached() {
        val fake = FakeAnalyzer(packed(voice(0, midi = 60).copy(voiced = false)))
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(request, 1)

        assertTrue(loader.state.value is PitchAnalysisState.Empty)
        loader.load(request, 1) // not cached — the analysis runs again
        assertEquals(2, fake.calls)
    }

    @Test
    fun invalidRequestBecomesEmptyWithoutCallingTheAnalyzer() {
        val fake = FakeAnalyzer(packed(voice(0)))
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(null, 1)
        loader.load(request.copy(wavPath = "  "), 1)
        loader.load(request.copy(lengthFrames = 0L), 1)

        assertEquals(PitchAnalysisState.Empty, loader.state.value)
        assertEquals(0, fake.calls)
    }

    @Test
    fun errorExposesTheMessageAndRetryRerunsTheAnalysis() {
        val fake = FakeAnalyzer(packed(voice(0)))
        fake.fail = true
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(request, 1)

        val error = loader.state.value as PitchAnalysisState.Error
        assertEquals("analysis failed", error.message)

        fake.fail = false
        loader.retry()

        assertTrue(loader.state.value is PitchAnalysisState.Ready)
        assertEquals(2, fake.calls)
    }

    @Test
    fun retryWithoutAnErrorDoesNothing() {
        val fake = FakeAnalyzer(packed(voice(0)))
        val loader = loader { req, algo -> fake.analyze(req, algo) }

        loader.load(request, 1) // Ready
        loader.retry()

        assertEquals(1, fake.calls)
    }

    @Test
    fun errorIsNeverCached() {
        val fake = FakeAnalyzer(packed(voice(0)))
        val loader = loader { _, _ ->
            fake.calls++
            if (fake.calls == 1) {
                error("analysis failed")
            } else {
                packed(voice(0))
            }
        }

        loader.load(request, 1)
        assertTrue(loader.state.value is PitchAnalysisState.Error)

        loader.load(request, 1) // re-run after the failure, not a cache hit
        assertTrue(loader.state.value is PitchAnalysisState.Ready)
    }

    @Test
    fun cancelDoesNotLetAFinishedRunOverwriteTheState() {
        val fake = FakeAnalyzer(packed(voice(0)))
        val gate = kotlinx.coroutines.CompletableDeferred<FloatArray>()
        val loader = loader { _, _ -> gate.await() }

        loader.load(request, 1)
        assertTrue(loader.state.value is PitchAnalysisState.Loading)
        loader.cancel()

        // The job was cancelled while waiting — the result must be dropped.
        gate.complete(packed(voice(0)))
        assertEquals(0, fake.calls)
        assertTrue(loader.state.value is PitchAnalysisState.Loading)
        assertNull((loader.state.value as? PitchAnalysisState.Error)?.message)
    }

    @Test
    fun nonCooperativeOldAnalysisCannotReplaceNewerResultAcrossProjectGeneration() = runBlocking {
        val oldGate = kotlinx.coroutines.CompletableDeferred<FloatArray>()
        val oldRequest = request.copy(projectId = "same-id", projectGeneration = 1L)
        val newRequest = request.copy(
            projectId = "same-id",
            projectGeneration = 2L,
            wavPath = "/takes/new.wav",
        )
        val loader = PitchAnalysisLoader(
            analyzer = { req, _ ->
                if (req == oldRequest) withContext(NonCancellable) { oldGate.await() }
                else packed(voice(0, midi = 72))
            },
            dispatcher = Dispatchers.Default,
        )

        loader.load(oldRequest, 1)
        loader.load(newRequest, 1)
        withTimeout(5_000) {
            while ((loader.state.value as? PitchAnalysisState.Ready)?.frames?.firstOrNull()?.midiNote != 72) {
                delay(5)
            }
        }
        oldGate.complete(packed(voice(0, midi = 48)))
        delay(50)

        assertEquals(
            72,
            (loader.state.value as PitchAnalysisState.Ready).frames.first().midiNote,
        )
        loader.cancel()
    }
}
