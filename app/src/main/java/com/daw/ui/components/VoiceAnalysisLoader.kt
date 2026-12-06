package com.daw.ui.components

import com.daw.ui.studio.VoiceAnalysisUi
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

/** The clip slice requested from the native voice analyser. */
data class VoiceClipRequest(
    val clipId: String = "",
    val wavPath: String,
    val trimStartFrames: Long,
    val lengthFrames: Long,
)

/**
 * Result of one voice-analysis run (Spec 014).
 *
 * Kept outside any composable so the state machine can be covered by plain JVM unit
 * tests: a cancelled run never overwrites the state and never pollutes the cache, an
 * empty / silent clip is reported as [Empty] instead of being cached as a success.
 */
sealed interface VoiceAnalysisState {
    /** An analysis is running for the current request. */
    data object Loading : VoiceAnalysisState

    /** A successful analysis with measured formants. */
    data class Ready(val analysis: VoiceAnalysisUi) : VoiceAnalysisState

    /** The clip has no usable voice (no path, zero length or no measured formants). */
    data object Empty : VoiceAnalysisState

    /** The analysis failed; `message` is shown together with a retry button. */
    data class Error(val message: String) : VoiceAnalysisState
}

/**
 * Runs the vocal analysis once per request, caches successful results and exposes the
 * current [VoiceAnalysisState] as a [StateFlow].
 *
 * The analyser and the dispatcher are injected so unit tests can substitute a fake.
 * All analysis work happens on [dispatcher] — never on the main thread.
 */
class VoiceAnalysisLoader(
    private val analyzer: suspend (VoiceClipRequest) -> VoiceAnalysisUi?,
    private val dispatcher: CoroutineDispatcher = Dispatchers.IO,
) {
    private val scope = CoroutineScope(SupervisorJob() + dispatcher)
    private val cache = mutableMapOf<String, VoiceAnalysisUi>()

    private val _state = MutableStateFlow<VoiceAnalysisState>(VoiceAnalysisState.Empty)
    val state: StateFlow<VoiceAnalysisState> = _state

    private var job: Job? = null
    private var runningKey: String? = null
    private var lastRequest: VoiceClipRequest? = null

    /**
     * Loads the analysis for [request].
     *
     * A cache hit resolves synchronously without re-analysis; an in-flight run for the
     * same key is not restarted; any other in-flight run is cancelled first. Cancelled,
     * empty and error results are never cached.
     */
    fun load(request: VoiceClipRequest?) {
        lastRequest = request
        if (request == null || request.wavPath.isBlank() || request.lengthFrames <= 0L) {
            job?.cancel()
            job = null
            runningKey = null
            _state.value = VoiceAnalysisState.Empty
            return
        }
        val key = cacheKey(request)
        cache[key]?.let { cached ->
            job?.cancel()
            job = null
            runningKey = null
            _state.value = VoiceAnalysisState.Ready(cached)
            return
        }
        if (runningKey == key) return
        job?.cancel()
        _state.value = VoiceAnalysisState.Loading
        runningKey = key
        job = scope.launch {
            try {
                val analysis = analyzer(request)
                ensureActive()
                if (analysis == null || analysis.formants.isEmpty()) {
                    // A silent clip is a real (empty) state, not a cacheable success.
                    _state.value = VoiceAnalysisState.Empty
                } else {
                    cache[key] = analysis
                    _state.value = VoiceAnalysisState.Ready(analysis)
                }
            } catch (e: CancellationException) {
                // Clip change: leave the previous state and cache alone.
                throw e
            } catch (e: Exception) {
                _state.value = VoiceAnalysisState.Error(
                    e.message ?: "Could not analyze the voice",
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

    /** Re-runs the last request after a [VoiceAnalysisState.Error]. */
    fun retry() {
        val request = lastRequest ?: return
        if (_state.value is VoiceAnalysisState.Error) load(request)
    }

    private fun cacheKey(request: VoiceClipRequest): String =
        "${request.wavPath}|${request.trimStartFrames}|${request.lengthFrames}"
}
