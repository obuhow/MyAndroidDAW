package com.daw.ui.components

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

/** One analysed pitch frame. `frameIndex` is relative to the trimmed clip start. */
data class PitchFrame(
    val frameIndex: Long,
    val voiced: Boolean,
    val freqHz: Float,
    val midiNote: Int,
    val cents: Float,
    val confidence: Float,
)

fun unpackPitch(packed: FloatArray): Triple<Float, Float, List<PitchFrame>> {
    if (packed.size < 3) return Triple(48000f, 512f, emptyList())
    val sr = packed[0]
    val hop = packed[1]
    val count = packed[2].toInt()
    val frames = mutableListOf<PitchFrame>()
    var idx = 3
    for (i in 0 until count) {
        if (idx + 5 >= packed.size) break
        frames += PitchFrame(
            frameIndex = packed[idx].toLong(),
            voiced = packed[idx + 1] > 0.5f,
            freqHz = packed[idx + 2],
            midiNote = packed[idx + 3].toInt(),
            cents = packed[idx + 4],
            confidence = packed[idx + 5],
        )
        idx += 6
    }
    return Triple(sr, hop, frames)
}

/** The clip slice requested from the native analyser. */
data class PitchClipRequest(
    val wavPath: String,
    val trimStartFrames: Long,
    val lengthFrames: Long,
)

/**
 * Result of one pitch-analysis run for the PitchRollSheet (Spec 013, package M).
 *
 * Kept outside any composable so the state machine can be covered by plain JVM
 * unit tests: a cancelled run never overwrites the state and never pollutes the
 * cache, an empty / silent result is reported as [Empty] instead of being cached
 * as if it were a successful analysis.
 */
sealed interface PitchAnalysisState {
    /** An analysis is running for the current open request. */
    data object Loading : PitchAnalysisState

    /** A successful (non-empty) analysis; `frames` is the unpacked frame list. */
    data class Ready(
        val packed: FloatArray,
        val frames: List<PitchFrame>,
    ) : PitchAnalysisState

    /** The clip has no usable pitch (no path, zero length, or no voiced frames). */
    data object Empty : PitchAnalysisState

    /** The analysis failed; `message` is shown together with a retry button. */
    data class Error(val message: String) : PitchAnalysisState
}

/**
 * Runs clip pitch analysis once per sheet open, caches successful results and
 * exposes the current [PitchAnalysisState] as a [StateFlow].
 *
 * The analyser and the dispatcher are injected so unit tests can substitute a
 * fake. All analysis work happens on [dispatcher] — never on the main thread.
 */
class PitchAnalysisLoader(
    private val analyzer: suspend (PitchClipRequest, Int) -> FloatArray,
    private val dispatcher: CoroutineDispatcher = Dispatchers.IO,
) {
    private val scope = CoroutineScope(SupervisorJob() + dispatcher)
    private val cache = mutableMapOf<String, FloatArray>()

    private val _state = MutableStateFlow<PitchAnalysisState>(PitchAnalysisState.Empty)
    val state: StateFlow<PitchAnalysisState> = _state

    private var job: Job? = null
    private var runningKey: String? = null
    private var lastRequest: PitchClipRequest? = null
    private var lastAlgo: Int = 1

    /**
     * Loads the analysis for [request] with the given algorithm (1 = MPM, 0 = YIN).
     *
     * A cache hit resolves synchronously without re-analysis; an in-flight run for
     * the same key is not restarted (one run per open); any other in-flight run is
     * cancelled first. Cancelled, empty and error results are never cached.
     */
    fun load(request: PitchClipRequest?, algo: Int) {
        lastRequest = request
        lastAlgo = algo
        if (request == null || request.wavPath.isBlank() || request.lengthFrames <= 0L) {
            job?.cancel()
            job = null
            runningKey = null
            _state.value = PitchAnalysisState.Empty
            return
        }
        val key = cacheKey(request, algo)
        cache[key]?.let { cached ->
            job?.cancel()
            job = null
            runningKey = null
            _state.value = PitchAnalysisState.Ready(cached, unpackPitch(cached).third)
            return
        }
        if (runningKey == key) return
        job?.cancel()
        _state.value = PitchAnalysisState.Loading
        runningKey = key
        job = scope.launch {
            try {
                val packed = analyzer(request, algo)
                ensureActive()
                val frames = unpackPitch(packed).third
                val playable = frames.filter { it.voiced && it.midiNote in 0..127 }
                if (playable.isEmpty()) {
                    // A silent clip is a real (empty) state, not a cacheable success.
                    _state.value = PitchAnalysisState.Empty
                } else {
                    cache[key] = packed
                    _state.value = PitchAnalysisState.Ready(packed, frames)
                }
            } catch (e: CancellationException) {
                // Closed sheet / clip change: leave the previous state and cache alone.
                throw e
            } catch (e: Exception) {
                _state.value = PitchAnalysisState.Error(
                    e.message ?: "Не удалось проанализировать клип",
                )
            } finally {
                if (runningKey == key) runningKey = null
            }
        }
    }

    /** Cancels an in-flight analysis without touching the current state or cache. */
    fun cancel() {
        job?.cancel()
        job = null
        runningKey = null
    }

    /** Re-runs the last request after an [PitchAnalysisState.Error]. */
    fun retry() {
        val request = lastRequest ?: return
        if (_state.value is PitchAnalysisState.Error) load(request, lastAlgo)
    }

    private fun cacheKey(request: PitchClipRequest, algo: Int): String =
        "${request.wavPath}|${request.trimStartFrames}|${request.lengthFrames}|$algo"
}
