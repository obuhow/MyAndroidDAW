package com.daw.ui.components

import com.daw.ui.studio.StylePreset
import com.daw.ui.studio.VoiceAnalysisParser
import com.daw.ui.studio.VoiceAnalysisUi
import com.daw.ui.studio.matchStylePreset
import com.daw.ui.studio.stylePresetMatchScore
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Spec 014, package M4: the loader's state machine and the style matching, covered
 * with a fake analyser on `Dispatchers.Unconfined` (runs synchronously until the
 * first suspension — no coroutines-test dependency needed).
 */
class VoiceAnalysisLoaderTest {

    private val request = VoiceClipRequest(
        clipId = "7",
        wavPath = "/takes/vocal.wav",
        trimStartFrames = 0L,
        lengthFrames = 480_000L,
    )

    private fun analysis(formants: List<Float> = listOf(720f, 1240f, 2650f)) = VoiceAnalysisUi(
        clipId = "7",
        sampleRate = 48000,
        formants = formants,
        boom = true,
        resonance = false,
        sibilance = true,
    )

    private fun loader(analyzer: suspend (VoiceClipRequest) -> VoiceAnalysisUi?) =
        VoiceAnalysisLoader(analyzer = analyzer, dispatcher = Dispatchers.Unconfined)

    @Test
    fun firstOpenRunsTheAnalysisAndBecomesReady() {
        var calls = 0
        val loader = loader {
            calls++
            analysis()
        }

        loader.load(request)

        val ready = loader.state.value as VoiceAnalysisState.Ready
        assertEquals(3, ready.analysis.formants.size)
        assertEquals(1, calls)
    }

    @Test
    fun repeatedOpenUsesTheCacheWithoutReanalysis() {
        var calls = 0
        val loader = loader {
            calls++
            analysis()
        }

        loader.load(request)
        loader.load(request)
        loader.load(request)

        assertTrue(loader.state.value is VoiceAnalysisState.Ready)
        assertEquals(1, calls)
    }

    @Test
    fun invalidRequestBecomesEmptyWithoutCallingTheAnalyzer() {
        var calls = 0
        val loader = loader {
            calls++
            analysis()
        }

        loader.load(null)
        loader.load(request.copy(wavPath = "  "))
        loader.load(request.copy(lengthFrames = 0L))

        assertEquals(VoiceAnalysisState.Empty, loader.state.value)
        assertEquals(0, calls)
    }

    @Test
    fun oldVoiceAnalysisCannotPublishIntoNewProjectGeneration() = runBlocking {
        val oldGate = kotlinx.coroutines.CompletableDeferred<VoiceAnalysisUi?>()
        val old = request.copy(projectId = "project", projectGeneration = 4L)
        val current = request.copy(projectId = "project", projectGeneration = 5L)
        val loader = VoiceAnalysisLoader(
            analyzer = { req ->
                if (req == old) withContext(NonCancellable) { oldGate.await() }
                else analysis(formants = listOf(900f))
            },
            dispatcher = Dispatchers.Default,
        )

        loader.load(old)
        loader.load(current)
        withTimeout(5_000) {
            while ((loader.state.value as? VoiceAnalysisState.Ready)?.analysis?.formants != listOf(900f)) {
                delay(5)
            }
        }
        oldGate.complete(analysis(formants = listOf(300f)))
        delay(50)

        assertEquals(listOf(900f), (loader.state.value as VoiceAnalysisState.Ready).analysis.formants)
        loader.cancel()
    }

    @Test
    fun emptyResultBecomesEmptyAndIsNeverCached() {
        var calls = 0
        val loader = loader {
            calls++
            analysis(formants = emptyList())
        }

        loader.load(request)

        assertEquals(VoiceAnalysisState.Empty, loader.state.value)
        loader.load(request) // not cached — the analysis runs again
        assertEquals(2, calls)
    }

    @Test
    fun errorExposesTheMessageAndRetryRerunsTheAnalysis() {
        var fail = true
        val loader = loader {
            if (fail) error("analysis failed") else analysis()
        }

        loader.load(request)
        val error = loader.state.value as VoiceAnalysisState.Error
        assertEquals("analysis failed", error.message)

        fail = false
        loader.retry()
        assertTrue(loader.state.value is VoiceAnalysisState.Ready)
    }

    @Test
    fun cancelDoesNotLetAFinishedRunOverwriteTheState() {
        val gate = kotlinx.coroutines.CompletableDeferred<VoiceAnalysisUi?>()
        val loader = loader { gate.await() }

        loader.load(request)
        assertTrue(loader.state.value is VoiceAnalysisState.Loading)
        loader.cancel()
        gate.complete(analysis())
        assertTrue(loader.state.value is VoiceAnalysisState.Loading)
        assertNull((loader.state.value as? VoiceAnalysisState.Error)?.message)
    }

    @Test
    fun cancelOnCloseLeavesStateUnchangedAndCacheEmpty() {
        var suspended = true
        val loader = loader {
            if (suspended) {
                suspendCancellableCoroutine<VoiceAnalysisUi?> { } // never resumes
            } else {
                analysis()
            }
        }

        loader.load(request)
        assertTrue(loader.state.value is VoiceAnalysisState.Loading)
        loader.cancel()
        assertTrue(loader.state.value is VoiceAnalysisState.Loading)

        suspended = false
        loader.load(request)
        assertTrue(loader.state.value is VoiceAnalysisState.Ready)
    }

    @Test
    fun nativeJsonIsParsedIntoFormantsAndZones() {
        val json = """
            {
              "sampleRate": 44100,
              "formants": [{"hz": 812.5, "db": -18.2}, {"hz": 1600.0, "db": -22.0}],
              "zones": {"boom": true, "resonance": false, "sibilance": true},
              "dynamicBands": [{"frequencyHz": 200, "q": 1.5, "thresholdDb": -20, "ratio": 3,
                                 "attackMs": 5, "releaseMs": 80, "depthDb": -6}],
              "staticCarveBands": [{"frequencyHz": 812.5, "gainDb": -3, "q": 3}],
              "sidechainBands": [{"frequencyHz": 812.5, "q": 2, "thresholdDb": -18, "ratio": 3,
                                  "attackMs": 5, "releaseMs": 50, "maxReductionDb": -5}]
            }
        """.trimIndent()

        val parsed = VoiceAnalysisParser.parse(json)

        assertNotNull(parsed)
        assertEquals(44100, parsed!!.sampleRate)
        assertEquals(listOf(812.5f, 1600.0f), parsed.formants)
        assertTrue(parsed.boom)
        assertTrue(parsed.sibilance)
        assertTrue(!parsed.resonance)
    }

    @Test
    fun malformedJsonIsRejected() {
        assertNull(VoiceAnalysisParser.parse("not json"))
        assertNull(VoiceAnalysisParser.parse(null))
    }

    @Test
    fun projectJsonRoundTripKeepsTheAnalysis() {
        val original = analysis()
        val json = VoiceAnalysisParser.toJson(original)
        json.put("clipId", original.clipId)

        val restored = VoiceAnalysisParser.fromJson(json)

        assertNotNull(restored)
        assertEquals(original.formants, restored!!.formants)
        assertEquals(original.boom, restored.boom)
        assertEquals(original.sibilance, restored.sibilance)
        assertEquals("7", restored.clipId)
    }

    @Test
    fun presetMatchingPicksTheClosestFormants() {
        val measured = analysis(formants = listOf(720f, 1240f, 2650f))
        val intimate = StylePreset(presetName = "Intimate Vocal", vocalFormants = listOf(720, 1240, 2650))
        val warm = StylePreset(presetName = "Vintage Warmth", vocalFormants = listOf(720, 1800))

        val best = matchStylePreset(measured, listOf(warm, intimate))

        assertNotNull(best)
        assertEquals("Intimate Vocal", best!!.presetName)
        assertTrue(stylePresetMatchScore(measured, intimate) > stylePresetMatchScore(measured, warm))
    }

    @Test
    fun matchingWithoutAnalysisOrFormantsReturnsNull() {
        val intimate = StylePreset(presetName = "Intimate Vocal", vocalFormants = listOf(720))
        assertNull(matchStylePreset(null, listOf(intimate)))
        assertNull(matchStylePreset(analysis(formants = emptyList()), listOf(intimate)))
    }
}
