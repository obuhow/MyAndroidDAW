package com.daw.ui.studio

import android.content.ContentValues
import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.net.Uri
import android.os.Environment
import android.os.Looper
import android.os.SystemClock
import android.provider.MediaStore
import android.provider.OpenableColumns
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.daw.BuildConfig
import com.daw.audio.AudioEngineBridge
import com.daw.audio.CaptureProfile
import com.daw.audio.InputSource
import java.io.File
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

/** Maps the persisted strip owner into the exact native commands used by restore paths. */
internal fun applyTrackNativeState(
    track: TrackUi,
    engineIndex: Int,
    setMix: (Int, Float, Float, Boolean, Boolean) -> Unit,
    setEq: (Int, ChannelEqUi) -> Unit,
    setReverbSend: (Int, Float) -> Unit,
    setRole: (Int, Int) -> Boolean,
    setM5KeysRole: (Int, Int) -> Boolean,
): Boolean {
    if (!setRole(engineIndex, track.role.nativeValue)) return false
    if (!setM5KeysRole(engineIndex, track.m5KeysRole.nativeValue)) return false
    setMix(engineIndex, dbToLinearGain(track.gainDb), track.pan, track.muted, track.solo)
    setEq(engineIndex, track.eq)
    setReverbSend(engineIndex, track.reverbSend.coerceIn(0f, 1f))
    return true
}

/** Production M5 data is reproducible and stays under the application's private cache root. */
internal fun m5DerivedCacheRoot(cacheDir: File): String = File(cacheDir, "m5-derived").absolutePath

/**
 * Live peak envelope of the take that is being recorded.
 *
 * The routed peak is polled at 30-60 Hz outside the audio callback. Every sample is bound
 * to the frame it was captured at, so the envelope can be binned over the recorded range.
 */
private class LivePeakAccumulator(private val maxSamples: Int = 4096) {
    private val frames = mutableListOf<Long>()
    private val peaks = mutableListOf<Float>()

    fun reset() {
        frames.clear()
        peaks.clear()
    }

    fun add(frame: Long, peak: Float) {
        frames += frame
        peaks += peak.coerceIn(0f, 1f)
        if (frames.size > maxSamples) {
            compress()
        }
    }

    /** Bins the collected peaks over [totalFrames] frames. */
    fun envelope(totalFrames: Long, bins: Int): List<Float> {
        val result = FloatArray(bins)
        if (totalFrames <= 0L || bins <= 0) return result.toList()
        for (index in frames.indices) {
            val bin = ((frames[index] * bins) / totalFrames).toInt().coerceIn(0, bins - 1)
            if (peaks[index] > result[bin]) {
                result[bin] = peaks[index]
            }
        }
        return result.toList()
    }

    /** Halves the sample count by keeping the louder sample of every pair. */
    private fun compress() {
        var write = 0
        var read = 0
        while (read + 1 < frames.size) {
            val louder = if (peaks[read] >= peaks[read + 1]) read else read + 1
            frames[write] = frames[louder]
            peaks[write] = peaks[louder]
            write++
            read += 2
        }
        while (frames.size > write) {
            frames.removeAt(frames.size - 1)
            peaks.removeAt(peaks.size - 1)
        }
    }
}

/**
 * Owns the native audio engine and the studio session state.
 *
 * AudioEngine control calls are serialised through [engineLock]; calls that open or close
 * Oboe streams and prepare WAV clips run on [Dispatchers.IO] so the UI thread never blocks
 * on the audio backend. The realtime audio callback itself never calls into this layer.
 */
class StudioSession(context: Context) {
    private val appContext = context.applicationContext
    private val engineLock = Any()

    /**
     * Serialises the engine commands.
     *
     * The mutex is fair (FIFO), so a structural clip change (split, delete) is applied
     * before the geometry update that follows it - the clip indices of the UI and of the
     * engine stay in sync.
     */
    private val commandMutex = Mutex()
    // Serializes transport/take bookkeeping, independently of send and M5 preparation.
    private val transportMutex = Mutex()
    private var syncedTrackIds: Set<Int> = emptySet()
    private val m5CacheRoot = m5DerivedCacheRoot(appContext.cacheDir)
    // Native control owns all committed M5 inputs; Kotlin holds only an IO pump's
    // attempted revision and immutable observations. Resource transactions span
    // suspensions via the native gate, never via the Java monitor.
    private val m5PumpMutex = Mutex()
    private val m5Pump = M5PreparationPump()
    private var m5ObservationEpoch = 0L // guarded by engineLock
    private var m5ActivationRequest: M5PreparationInput? = null
    private val mutableM5Status = MutableStateFlow<M5PreparationStatus?>(null)
    val m5Status = mutableM5Status.asStateFlow()

    private val lifecycle = EngineLifecycle(
        create = { AudioEngineBridge.nativeCreate() },
        destroy = { handle ->
            // Drain session commands on the worker as well, so dropping the
            // registry owner cannot move native teardown onto a UI command.
            synchronized(engineLock) {
                AudioEngineBridge.nativeCancelM5Preparation(handle)
                AudioEngineBridge.nativeDestroy(handle)
            }
        },
    )
    val engineState = lifecycle.state
    val isReady: Boolean get() = engineState.value == EngineState.Ready

    suspend fun initialize() = lifecycle.initialize()

    private fun <T> engineCommand(operation: (Long) -> T): T? {
        if (!isReady) return null
        return synchronized(engineLock) { lifecycle.runReady(operation) }
    }

    internal fun beginM5ResourceUpdate(preserveBackings: Boolean = false): Boolean = engineCommand {
        AudioEngineBridge.nativeBeginM5ResourceUpdate(it, preserveBackings).also { began ->
            if (began) invalidateM5ObservationLocked()
        }
    } == true

    internal fun finishM5ResourceUpdate(coherent: Boolean, replacedProject: Boolean = false) {
        engineCommand {
            AudioEngineBridge.nativeFinishM5ResourceUpdate(it, coherent, replacedProject)
            invalidateM5ObservationLocked()
        }
    }

    private fun invalidateM5ObservationLocked() {
        m5ObservationEpoch++
        m5ActivationRequest = null
        lifecycle.publish { mutableM5Status.value = null }
    }

    private var configurationProject: Pair<String, Long>? = null

    internal fun publishM5ProjectContext(projectId: String, generation: Long): Boolean =
        engineCommand {
            AudioEngineBridge.nativePublishM5ProjectContext(it, projectId, generation).also { published ->
                if (published) configurationProject = projectId to generation
            }
        } == true

    /** The single publication path for the accepted native M5 request. */
    suspend fun updateM5Configuration(configuration: M5SessionConfiguration): Boolean =
        updateM5Configuration(configuration, style = null, applyM4 = false)

    internal var acceptedM5Configuration by mutableStateOf(M5SessionConfiguration())
        private set

    internal data class ConfigurationVersion(val projectId: String, val generation: Long, val revisions: List<Long>)

    private data class TimelineUpdate(
        val tracks: Int,
        val preparedLanes: LongArray?,
        val nextProject: Pair<String, Long>?,
        val trackMix: FloatArray,
        val masterMix: DoubleArray,
    )

    internal fun configurationVersion(): ConfigurationVersion? = engineCommand { handle ->
        val (projectId, generation) = configurationProject ?: return@engineCommand null
        val revisions = AudioEngineBridge.nativeM5ConfigurationRevisions(handle) ?: return@engineCommand null
        ConfigurationVersion(projectId, generation, revisions.toList())
    }

    internal suspend fun updateM5Configuration(
        configuration: M5SessionConfiguration,
        style: StylePreset?,
        applyM4: Boolean,
        intensity: Float? = null,
        bypass: Boolean? = null,
        expected: ConfigurationVersion? = null,
        validateOnly: Boolean = false,
    ): Boolean =
        readyOnIo(false) {
            commandMutex.withLock {
                engineCommand { handle ->
                    if (applyM4 && style != null && !StylePresetParser.validate(style, stored = true)) {
                        return@engineCommand false
                    }
                    val accepted = updateM5Configuration(
                        handle, configuration, if (applyM4) stylePresetPayload(style) else null,
                        intensity ?: styleIntensity, bypass, expected, validateOnly,
                    ) != null
                    if (accepted && !validateOnly && bypass != null) styleBypassControl.observeBypass(bypass)
                    accepted
                } ?: false
            }
        }

    // Called only inside engineCommand; preference changes and preset application share this path.
    private fun updateM5Configuration(
        handle: Long,
        configuration: M5SessionConfiguration = acceptedM5Configuration,
        payload: StylePresetNativePayload? = null,
        intensity: Float = styleIntensity,
        bypass: Boolean? = null,
        expected: ConfigurationVersion? = null,
        validateOnly: Boolean = false,
        timeline: TimelineUpdate? = null,
        voiceCalibration: Map<String, ProjectVoiceCalibration>? = null,
        requiredRegister: String? = null,
        canCommit: () -> Boolean = { true },
    ): M5ConfigurationAck? {
        val (projectId, generation) = configurationProject ?: return null
        val revisions = AudioEngineBridge.nativeM5ConfigurationRevisions(handle) ?: return null
        if (expected != null && (expected.projectId != projectId || expected.generation != generation ||
                expected.revisions != revisions.toList())) return null
        val glue = configuration.glue
        val breath = configuration.breathGroove
        val ghost = configuration.ghost
        val tuner = configuration.tuner
        val tail = configuration.keysTail
        val keysRoles = configuration.keysRoles
        val profiles = runCatching { configuration.voiceProfiles.toNativeBands() }.getOrNull() ?: return null
        val sections = runCatching { configuration.voiceSections.toNativeVoiceSections() }.getOrNull() ?: return null
        val calibration = voiceCalibration?.toNativeVoiceCalibration(requiredRegister)
        val values = LongArray(7)
        if (!canCommit()) return null
        val result = AudioEngineBridge.nativeSetM5Configuration(
            handle, projectId, generation, revisions[0], revisions[1], revisions[2],
            M5_CONFIGURATION_WIRE_VERSION, M5_PREPARATION_ALGORITHM_VERSION,
            M5_CACHE_COMPATIBILITY_VERSION, configuration.enabled, tail.enabled,
            tail.followAmount01, tail.maxShiftCents, tail.holdMs, tail.returnLevelDb,
            glue.enabled, glue.driveDb, glue.bias, glue.mix, glue.oversample2x,
            breath.enabled, breath.maxDuckDb, breath.bellowsPolarity, breath.tremoloDepth,
            breath.tremoloDivision, breath.stereoPhaseDeg, breath.microDetuneMs,
            ghost.enabled, ghost.levelDb, ghost.lpfHz, ghost.minSustainMs,
            ghost.justIntonation, ghost.allowSixths, ghost.intervalMask,
            if (tuner.enabled) tuner.followAmount01 else 0f,
            tuner.fusionFrictionCents, tuner.maxShiftCents, tuner.slewCentsPerSec,
            tuner.justIntonation, tuner.jiScope == "note_event",
            keysRoles.enabled, keysRoles.bassProtect01, keysRoles.riffMaxCutDb, keysRoles.riffDuckDb,
            payload?.dynamicBands, payload?.unmaskBands, payload?.reverb,
            payload?.dynamicEnabled ?: false, payload?.unmaskEnabled ?: false,
            payload?.unmaskMode ?: 0, payload?.reverbEnabled ?: false,
            when (bypass) {
                null -> -1
                false -> 0
                true -> 1
            }, intensity, validateOnly, values,
            timeline?.tracks ?: -1, timeline?.preparedLanes, timeline?.nextProject?.first,
            timeline?.nextProject?.second ?: 0L, timeline?.trackMix, timeline?.masterMix,
            profiles.presentMask, profiles.active, profiles.mode, profiles.chestVocal, profiles.chestKeys,
            profiles.falsettoVocal, profiles.falsettoKeys,
            sections, calibration,
        )
        val ack = M5ConfigurationAck.decode(result, values, validateOnly) ?: return null
        val outputGeneration = if (validateOnly) generation else timeline?.nextProject?.second ?: generation
        check(ack.committed.generation == outputGeneration && ack.expectedSettingsRevision == revisions[2])
        check(if (timeline == null || validateOnly) ack.committed.sourceRevision == revisions[1]
            else ack.changed && ack.committed.sourceRevision >= revisions[1])
        if (validateOnly) return ack
        if (ack.changed) invalidateM5ObservationLocked()
        lifecycle.publish {
            acceptedM5Configuration = configuration
            styleIntensity = intensity
        }
        return ack
    }

    internal suspend fun commitVoiceCalibration(
        measurements: Map<String, ProjectVoiceCalibration>,
        requiredRegister: String? = null,
        expected: ConfigurationVersion? = null,
        canCommit: () -> Boolean = { true },
    ): Map<String, ProjectVoiceCalibration>? = withContext(Dispatchers.IO) {
        commandMutex.withLock {
            engineCommand { handle ->
                val ack = updateM5Configuration(
                    handle, expected = expected, voiceCalibration = measurements, requiredRegister = requiredRegister,
                    canCommit = canCommit,
                ) ?: return@engineCommand null
                measurements.withNativeVoiceAdmission(ack.voiceCalibrationMask)
            }
        }
    }

    internal inline fun withM5ResourceUpdate(update: () -> Boolean): Boolean {
        if (!beginM5ResourceUpdate()) return false
        var coherent = false
        try {
            coherent = update()
            return coherent
        } finally {
            finishM5ResourceUpdate(coherent)
        }
    }

    private suspend fun <T> readyOnIo(unavailable: T, operation: suspend () -> T): T {
        if (!isReady) return unavailable
        val result = withContext(Dispatchers.IO) {
            if (isReady) operation() else unavailable
        }
        return if (isReady) result else unavailable
    }

    var snapshot by mutableStateOf(EngineSnapshot())
        private set

    var status by mutableStateOf("Ready")
        private set

    var bpm by mutableStateOf(120.0)
        private set

    var metronomeEnabled by mutableStateOf(false)
        private set

    var timeSignature by mutableStateOf(TimeSignatureUi(4, 4))
        private set

    var masterGainDb by mutableFloatStateOf(0f)
        private set

    /** Spec 008: master limiter state, pushed to the engine immediately on change. */
    var masterLimiter by mutableStateOf(MasterLimiterUi())
        private set

    /** Spec 009: master reverb state, pushed to the engine immediately on change. */
    var masterReverb by mutableStateOf(MasterReverbUi())
        private set

    var manualOffsetMs by mutableFloatStateOf(0f)
        private set

    var autoLatencyEnabled by mutableStateOf(true)
        private set
    var autoLatencyAvailable by mutableStateOf(false)
        private set
    var autoLatencyOffsetFrames by mutableStateOf(0L)
        private set
    var totalLatencyOffsetFrames by mutableStateOf(0L)
        private set

    private val calibration = LatencyCalibrationSelection(LatencyCalibrationStore(appContext))
    private var openCalibrationRoute: CalibrationKey? = null
    private var inputRoutes = emptyMap<Int, String>()
    private var outputRoutes = emptyMap<Int, String>()

    var selectedProfile by mutableStateOf(CaptureProfile.default)
        private set
    var selectedSource by mutableStateOf(InputSource.MONO_IN_1)
    var selectedDeviceId by mutableIntStateOf(0)
    var autoSelectUsbInput by mutableStateOf(true)
    var allowDuplicatedCapture by mutableStateOf(false)
    var availableInputs by mutableStateOf(emptyList<AudioDeviceInfo>())
    var availableOutputs by mutableStateOf(emptyList<AudioDeviceInfo>())
    var selectedOutputDeviceId by mutableIntStateOf(0)

    /** Take currently being written by the native capture worker. */
    internal var pendingTake by mutableStateOf<RecordingTake?>(null)
        private set

    internal val recordingCompletion = RecordingCompletionState()

    /**
     * Live peak envelope of the take being recorded.
     *
     * The values are polled outside the audio callback and bound to the captured frames.
     */
    var liveRecordingPeaks by mutableStateOf(emptyList<Float>())
        private set
    var liveRecordingFrames by mutableStateOf(0L)
        private set

    private val livePeaks = LivePeakAccumulator()
    private val sessionDir = File(
        appContext.getExternalFilesDir(null) ?: appContext.filesDir,
        "session",
    ).apply { mkdirs() }

    fun updateStatus(message: String) {
        lifecycle.publish { status = message }
    }

    /** Re-reads the connected input devices and keeps the USB auto-selection in sync. */
    fun refreshDevices(audioManager: AudioManager) {
        if (!isReady) return
        val devices = audioManager.getDevices(AudioManager.GET_DEVICES_INPUTS).toList()
        fun AudioDeviceInfo.routeIdentity(): String = "$type:${address.length}:$address:$productName"
        val inputs = devices.associate { it.id to it.routeIdentity() }
        val outputs = audioManager.getDevices(AudioManager.GET_DEVICES_OUTPUTS).toList()
        val outputRoutes = outputs.associate { it.id to it.routeIdentity() }
        engineCommand { engineHandle ->
            val previousInput = selectedDeviceId
            val previousOutput = selectedOutputDeviceId
            val previousOutputRoutes = this@StudioSession.outputRoutes
            val selectedOutput = outputs.firstOrNull {
                it.type == AudioDeviceInfo.TYPE_USB_DEVICE ||
                    it.type == AudioDeviceInfo.TYPE_USB_HEADSET
            }?.id ?: 0
            val nextOutput = if (previousOutput != 0 && outputs.any { it.id == previousOutput }) {
                previousOutput
            } else {
                selectedOutput
            }
            lifecycle.publish {
                availableInputs = devices
                availableOutputs = outputs
                if (selectedDeviceId != 0 && devices.none { it.id == selectedDeviceId }) {
                    selectedDeviceId = 0
                    autoSelectUsbInput = true
                }
                if (selectedDeviceId == 0 && autoSelectUsbInput) {
                    selectedDeviceId = devices.firstOrNull {
                        it.type == AudioDeviceInfo.TYPE_USB_DEVICE ||
                            it.type == AudioDeviceInfo.TYPE_USB_HEADSET
                    }?.id ?: 0
                }
                selectedOutputDeviceId = nextOutput
            }
            val routeChanged = selectedDeviceId != previousInput || inputRoutes != inputs ||
                previousOutputRoutes != outputRoutes || nextOutput != previousOutput
            inputRoutes = inputs
            this@StudioSession.outputRoutes = outputRoutes
            if (routeChanged) {
                resetCalibrationLocked(engineHandle)
            }
            if (nextOutput != previousOutput || previousOutputRoutes != outputRoutes) {
                AudioEngineBridge.nativeSetOutputDeviceId(engineHandle, nextOutput)
            }
        }
    }

    private suspend fun advanceM5PreparationLocked(restartLive: Boolean = true): M5PreparationStatus? {
        val epoch = synchronized(engineLock) { m5ObservationEpoch }
        // The JNI registry owns in-flight calls even if release() retires
        // the handle. Do not hold engineLock across native reclamation.
        val status = lifecycle.runReady { handle ->
            m5Pump.turn(
                advance = { M5PreparationStatus.decode(AudioEngineBridge.nativeAdvanceM5Preparation(handle)) },
                submit = { input, streams ->
                    M5Submission.decode(AudioEngineBridge.nativeSubmitM5Preparation(
                        handle, input.generation, input.sourceRevision, input.settingsRevision, streams, m5CacheRoot,
                    ))
                },
            )
        } ?: return null
        val input = status.input
        if (restartLive && status.state == M5PreparationState.Ready && status.ready &&
            input != null &&
            engineCommand { handle ->
                if (!AudioEngineBridge.nativeIsTransportActive(handle) ||
                    AudioEngineBridge.nativeIsRecordingActive(handle)) {
                    false
                } else {
                    m5ActivationRequest != input
                }
            } == true
        ) {
            transportMutex.withLock {
                lifecycle.runReady { handle ->
                    val active = AudioEngineBridge.nativeIsTransportActive(handle) &&
                        !AudioEngineBridge.nativeIsRecordingActive(handle)
                    if (active) {
                        val position = AudioEngineBridge.nativeGetPlayheadFrames(handle)
                        AudioEngineBridge.nativeStopTransport(handle)
                        AudioEngineBridge.nativeSetPlayheadFrames(handle, position)
                        if (AudioEngineBridge.nativeStartTransport(handle)) {
                            synchronized(engineLock) {
                                if (m5ObservationEpoch == epoch) m5ActivationRequest = input
                            }
                        }
                    }
                }
            }
        }
        return status.also { status ->
            synchronized(engineLock) {
                if (m5ObservationEpoch == epoch) lifecycle.publish { mutableM5Status.value = status }
            }
        }
    }

    private suspend fun advanceM5Preparation(restartLive: Boolean = true): M5PreparationStatus? =
        m5PumpMutex.withLock {
        advanceM5PreparationLocked(restartLive)
    }

    internal suspend fun retryM5Preparation(): Boolean = m5PumpMutex.withLock {
        val result = lifecycle.runReady { handle ->
            M5Submission.decode(AudioEngineBridge.nativeRetryM5Preparation(handle))
        } ?: return@withLock false
        if (result != M5Submission.Accepted && result != M5Submission.Coalesced &&
            result != M5Submission.Backpressured) return@withLock false
        m5Pump.reset()
        advanceM5PreparationLocked() != null
    }

    /** Polls the engine snapshot (30-60 Hz, outside the audio callback). */
    suspend fun poll() = readyOnIo(Unit) {
        advanceM5Preparation()
        if (engineCommand { handle -> pendingTake != null && !AudioEngineBridge.nativeIsRecordingActive(handle) } == true) {
            transportMutex.withLock {
                lifecycle.runReady { handle ->
                    if (pendingTake != null && !AudioEngineBridge.nativeIsRecordingActive(handle)) {
                        finishRecording(handle, AudioEngineBridge::nativeStopRecording)
                    }
                }
            }
        }
        val latency = engineCommand(::syncCalibrationRouteLocked)?.let {
            lifecycle.runReady(AudioEngineBridge::nativeGetEstimatedLatencyMs)
        } ?: return@readyOnIo
        engineCommand { engineHandle ->
            val position = AudioEngineBridge.nativeGetBarBeatTick(engineHandle)
            val peaks = AudioEngineBridge.nativeGetMasterPeaks(engineHandle)
            val trackPeaks = AudioEngineBridge.nativeGetTrackPeaks(
                engineHandle,
                MAX_TRACKS,
            )
            val analysis = AudioEngineBridge.nativeGetAnalysisCounters(engineHandle)
            val available = AudioEngineBridge.nativeIsAutoLatencyAvailable(engineHandle)
            val measured = AudioEngineBridge.nativeGetAutoLatencyOffsetFrames(engineHandle)
            if (available && openCalibrationRoute != null) {
                calibration.edit(calibration.value.copy(autoOffsetFrames = measured))
            }
            if (pendingTake != null && AudioEngineBridge.nativeGetRecordedFrames(engineHandle) > 0) {
                lifecycle.publish {
                    pendingTake = pendingTake?.copy(
                        startFrame = AudioEngineBridge.nativeGetRecordingClipStartFrame(engineHandle),
                    )
                }
            }
            val next = EngineSnapshot(
                rawPeakLeft = AudioEngineBridge.nativeGetRawInputPeakLeft(engineHandle),
                rawPeakRight = AudioEngineBridge.nativeGetRawInputPeakRight(engineHandle),
                routedPeak = AudioEngineBridge.nativeGetRoutedPeak(engineHandle),
                channelDifference = AudioEngineBridge.nativeGetChannelDifference(engineHandle),
                channelDuplicationDetected =
                    AudioEngineBridge.nativeIsChannelDuplicationDetected(engineHandle),
                streamDiagnostics =
                    AudioEngineBridge.nativeGetInputStreamDiagnostics(engineHandle),
                outputStreamDiagnostics =
                    AudioEngineBridge.nativeGetOutputStreamDiagnostics(engineHandle),
                recordingError = AudioEngineBridge.nativeGetRecordingError(engineHandle),
                latencyMs = latency,
                autoLatencyEnabled = AudioEngineBridge.nativeIsAutoLatencyEnabled(engineHandle),
                autoLatencyAvailable = available,
                autoLatencyOffsetFrames = if (available) measured else calibration.value.autoOffsetFrames,
                totalLatencyOffsetFrames = AudioEngineBridge.nativeGetTotalLatencyOffsetFrames(engineHandle),
                captureOverruns = AudioEngineBridge.nativeGetCaptureOverrunCount(engineHandle),
                outputXRuns = AudioEngineBridge.nativeGetOutputXRunCount(engineHandle),
                recordingActive = AudioEngineBridge.nativeIsRecordingActive(engineHandle),
                playbackActive = AudioEngineBridge.nativeIsPlaybackActive(engineHandle),
                transportActive = AudioEngineBridge.nativeIsTransportActive(engineHandle),
                outputLive = AudioEngineBridge.nativeHasLiveOutput(engineHandle),
                outputStreamError = AudioEngineBridge.nativeHasOutputStreamError(engineHandle),
                playheadFrames = AudioEngineBridge.nativeGetPlayheadFrames(engineHandle),
                recordedFrames = AudioEngineBridge.nativeGetRecordedFrames(engineHandle),
                barBeatTick = BarBeatTickUi(
                    bar = position.getOrElse(0) { 1 },
                    beat = position.getOrElse(1) { 1 },
                    tick = position.getOrElse(2) { 0 },
                ),
                masterPeakLeft = peaks.getOrElse(0) { 0f },
                masterPeakRight = peaks.getOrElse(1) { 0f },
                trackPeaks = trackPeaks?.toList().orEmpty(),
                bpm = AudioEngineBridge.nativeGetBpm(engineHandle),
                metronomeEnabled = AudioEngineBridge.nativeIsMetronomeEnabled(engineHandle),
                masterGainReductionDb =
                    AudioEngineBridge.nativeGetMasterGainReductionDb(engineHandle),
                spectrumPublishedBlocks = analysis?.getOrElse(0) { 0L } ?: 0L,
                spectrumComputedBlocks = analysis?.getOrElse(1) { 0L } ?: 0L,
                reductionUpdateBlocks = analysis?.getOrElse(2) { 0L } ?: 0L,
                spectrumDroppedBlocks = AudioEngineBridge.nativeGetSpectrumDropCount(engineHandle),
            )
            lifecycle.publish {
                snapshot = next
                bpm = next.bpm
                metronomeEnabled = next.metronomeEnabled
                autoLatencyEnabled = next.autoLatencyEnabled
                autoLatencyAvailable = next.autoLatencyAvailable
                autoLatencyOffsetFrames = next.autoLatencyOffsetFrames
                totalLatencyOffsetFrames = next.totalLatencyOffsetFrames
                if (next.recordingActive) {
                    liveRecordingFrames = next.recordedFrames
                    // The routed peak is bound to the frame it was captured at.
                    livePeaks.add(next.recordedFrames, next.routedPeak)
                    liveRecordingPeaks = livePeaks.envelope(
                        next.recordedFrames,
                        WaveformPeaks.DefaultBinCount,
                    )
                }
            }
        }
        Unit
    }

    private var missingTimelineAudio = MissingTimelineAudio()

    internal fun missingAudioMessage(): String? = engineCommand { missingTimelineAudio.message() }

    /** Decode before admission. Native rechecks the version and validates the whole lane batch
     * before stopping transport or taking ownership of any prepared clip.
     */
    internal suspend fun commitTimeline(
        state: ProjectSnapshot,
        changedTracks: List<TrackUi>,
        reload: Boolean,
        nextProject: Pair<String, Long>?,
        configuration: M5SessionConfiguration,
        applyM4: Boolean,
        bypass: Boolean?,
        expected: ConfigurationVersion,
        canCommit: () -> Boolean,
    ): ProjectSnapshot? {
        val trackIds = state.tracks.mapTo(mutableSetOf()) { it.id }
        if (trackIds.size != state.tracks.size || trackIds.any { it !in 1..MAX_TRACKS } ||
            state.clips.any { it.trackId !in trackIds } ||
            (applyM4 && state.stylePreset?.let { !StylePresetParser.validate(it, stored = true) } == true)
        ) return null
        val payload = if (applyM4) stylePresetPayload(state.stylePreset) else null
        val trackMask = trackIds.fold(0) { mask, id -> mask or (1 shl (id - 1)) }
        val rebuildMix = reload || changedTracks.isNotEmpty() || bpm != state.bpm ||
            timeSignature != state.timeSignature || masterGainDb != state.masterGainDb ||
            masterLimiter != state.masterLimiter || masterReverb != state.masterReverb
        fun Boolean.wire() = if (this) 1f else 0f
        val trackMix = changedTracks.flatMap { track ->
            val eq = track.eq
            listOf(
                (track.id - 1).toFloat(), dbToLinearGain(track.gainDb), track.pan,
                track.muted.wire(), track.solo.wire(), track.role.nativeValue.toFloat(),
                track.m5KeysRole.nativeValue.toFloat(), track.reverbSend, eq.enabled.wire(),
                eq.hpfEnabled.wire(), eq.hpfFreqHz,
                eq.lowGainDb, eq.midGainDb, eq.midFreqHz, eq.highGainDb,
            )
        }.toFloatArray()
        val limiter = state.masterLimiter
        val reverb = state.masterReverb
        val masterMix = doubleArrayOf(
            state.bpm, state.timeSignature.numerator.toDouble(), state.timeSignature.denominator.toDouble(),
            dbToLinearGain(state.masterGainDb).toDouble(),
            limiter.enabled.wire().toDouble(), limiter.ceilingDb.toDouble(), limiter.releaseMs.toDouble(),
            reverb.enabled.wire().toDouble(), reverb.roomSize.toDouble(), reverb.damping.toDouble(),
            reverb.width.toDouble(), reverb.returnGain.toDouble(),
        )
        val tokens = mutableMapOf<String, Long>()
        val stagedMissing = MissingTimelineAudio()
        try {
            val (lanes, voiceCalibration) = if (reload) withContext(Dispatchers.IO) {
                if (!checkTimelineRates(state.clips)) return@withContext null
                val prepared = mutableListOf<Long>()
                for ((trackId, clips) in state.clips.groupBy { it.trackId }) {
                    if (!stagedMissing.loadLane(trackId, clips, load = { clip ->
                            val token = clip.wavPath?.let { path ->
                                tokens.getOrPut(path) { AudioEngineBridge.nativePrepareClip(path) }
                            } ?: 0L
                            if (token == 0L) false else {
                                prepared.addAll(listOf(token, (trackId - 1).toLong(), clip.id.toLong(),
                                    clip.startFrame, clip.trimStartFrames, clip.lengthFrames))
                                true
                            }
                        }, unreadable = { updateStatus("Could not load ${File(it).name}") })
                    ) return@withContext null
                }
                val verified = state.voiceCalibration.forVocalClips(state.tracks, state.clips).filterValues { record ->
                    // New records are admitted by native against the exact batch below.
                    if (record.hasAdmissionEvidence) return@filterValues true
                    val fingerprint = record.pcmFingerprint ?: return@filterValues true
                    val token = tokens[record.wavPath]?.takeIf { it != 0L } ?: return@filterValues false
                    AudioEngineBridge.nativePreparedClipMatchesVoicePcm(
                        token, record.trimStartFrames, record.lengthFrames, fingerprint,
                    )
                }
                prepared.toLongArray() to verified
            } ?: return null else null to state.voiceCalibration.forVocalClips(state.tracks, state.clips)
            return withContext(Dispatchers.IO) {
                commandMutex.withLock { synchronized(engineLock) {
                    val handle = lifecycle.readyToken()
                    val timeline = if (rebuildMix) TimelineUpdate(trackMask, lanes, nextProject, trackMix, masterMix)
                        else null
                    if (handle == 0L || (timeline != null && (recordingStarting || pendingTake != null))) {
                        return@synchronized null
                    }
                    // Retirement cannot destroy this native owner while engineLock is held.
                    // Once JNI acknowledges, the caller must publish even if it was cancelled.
                    val ack = updateM5Configuration(handle, configuration, payload, state.styleIntensity,
                        bypass, expected, timeline = timeline, voiceCalibration = voiceCalibration,
                        canCommit = canCommit) ?: return@synchronized null
                    if (nextProject != null) configurationProject = nextProject
                    if (bypass != null) styleBypassControl.observeBypass(bypass)
                    if (reload) {
                        missingTimelineAudio = stagedMissing
                        syncedTrackIds = trackIds
                        openCalibrationRoute = null
                    }
                    if (timeline != null) lifecycle.publish {
                        bpm = state.bpm
                        timeSignature = state.timeSignature
                        masterGainDb = state.masterGainDb
                        masterLimiter = state.masterLimiter
                        masterReverb = state.masterReverb
                        if (reload) autoLatencyAvailable = false
                    }
                    state.copy(voiceCalibration = voiceCalibration.withNativeVoiceAdmission(ack.voiceCalibrationMask))
                } }
            }
        } finally {
            tokens.values.filter { it != 0L }.forEach(AudioEngineBridge::nativeReleasePreparedClip)
        }
    }

    internal suspend fun hasRestoredTimelineAudio(): Boolean {
        val paths = engineCommand { missingTimelineAudio.paths() }.orEmpty()
        return paths.isNotEmpty() && withContext(Dispatchers.IO) { hasRecoveredAudio(paths) }
    }

    /** Rebuilds native lanes for project replacement, history or explicit recovery. */
    suspend fun syncTracks(
        tracks: List<TrackUi>,
        clips: List<ClipUi>,
        replaceProject: Boolean = false,
        resourceUpdateOwned: Boolean = replaceProject,
    ): Boolean =
        readyOnIo(false) {
            commandMutex.withLock {
                if (!checkTimelineRates(clips)) return@withLock false
                engineCommand { engineHandle ->
                    val sync = {
                        val incomingIds = tracks.mapTo(mutableSetOf()) { it.id }
                        missingTimelineAudio.retainTracks(incomingIds)
                        for (id in 1..MAX_TRACKS) {
                            if (replaceProject || (id in syncedTrackIds && id !in incomingIds)) {
                                AudioEngineBridge.nativeRetireTrack(engineHandle, id - 1)
                            } else if (id !in incomingIds) {
                                AudioEngineBridge.nativeClearTrackClips(engineHandle, id - 1)
                            }
                        }
                        syncedTrackIds = incomingIds
                        var allClipsAccepted = true
                        tracks.forEach { track ->
                            val engineIndex = track.id - 1
                            if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
                                allClipsAccepted = false
                                return@forEach
                            }
                            val clipsAccepted = syncTrackClipsLocked(
                                engineHandle, engineIndex, clips.filter { it.trackId == track.id },
                            )
                            allClipsAccepted = allClipsAccepted && clipsAccepted
                            allClipsAccepted = applyTrackNativeStateLocked(engineHandle, track) && allClipsAccepted
                        }
                        allClipsAccepted
                    }
                    // The coordinator already owns the gate and may restore the old project.
                    if (resourceUpdateOwned) sync() else if (!beginM5ResourceUpdate()) false else {
                        var coherent = false
                        try {
                            coherent = sync()
                            coherent
                        } finally {
                            finishM5ResourceUpdate(coherent, replacedProject = replaceProject && coherent)
                        }
                    }
                } ?: false
            }
        }

    suspend fun validateTimelineRates(clips: List<ClipUi>): Boolean =
        readyOnIo(false) { checkTimelineRates(clips) }

    private fun checkTimelineRates(clips: List<ClipUi>): Boolean {
        val incompatible = clips.asSequence().mapNotNull { it.wavPath }.distinct().firstOrNull { path ->
            val rate = AudioEngineBridge.nativeReadWavSampleRate(path)
            rate != 0 && rate != PROJECT_SAMPLE_RATE
        } ?: return true
        updateStatus("${File(incompatible).name} must be imported at $PROJECT_SAMPLE_RATE Hz")
        return false
    }

    /**
     * Replaces the clip list of one track (split, delete, a new take).
     *
     * The WAV files are decoded by the engine on the control thread; a missing file only
     * leaves the clip silent, it never crashes the app.
     */
    suspend fun syncTrackClips(trackId: Int, clips: List<ClipUi>, resourceUpdateOwned: Boolean = false): Boolean =
        readyOnIo(false) {
            val engineIndex = trackId - 1
            if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
                return@readyOnIo false
            }
            commandMutex.withLock {
                if (!checkTimelineRates(clips)) return@withLock false
                val sync = {
                    engineCommand { engineHandle ->
                        syncTrackClipsLocked(engineHandle, engineIndex, clips.filter { it.trackId == trackId })
                    } ?: false
                }
                if (resourceUpdateOwned) sync() else withM5ResourceUpdate(sync)
            }
        }

    /** Adds one accepted source without clearing or reloading the existing lane. */
    internal suspend fun appendClip(
        clip: ClipUi, preparedToken: Long = 0L, isCurrent: () -> Boolean,
    ): Boolean =
        readyOnIo(false) {
            commandMutex.withLock {
                engineCommand { handle ->
                    if (!isCurrent()) return@engineCommand false
                    if (preparedToken != 0L) {
                        return@engineCommand AudioEngineBridge.nativeAddPreparedClip(
                            handle, preparedToken, clip.trackId - 1, clip.id.toLong(),
                            clip.startFrame, clip.lengthFrames,
                        )
                    }
                    AudioEngineBridge.nativeAddTrackClip(
                        handle, clip.trackId - 1, clip.id.toLong(), clip.wavPath.orEmpty(),
                        clip.startFrame, clip.trimStartFrames, clip.lengthFrames,
                    )
                } ?: false
            }
        }

    internal suspend fun removeUncommittedClip(clip: ClipUi, isCurrent: () -> Boolean): Boolean =
        readyOnIo(false) {
            commandMutex.withLock {
                engineCommand { handle ->
                    isCurrent() &&
                        AudioEngineBridge.nativeRemoveTrackClip(handle, clip.trackId - 1, clip.id.toLong())
                } ?: false
            }
        }

    /**
     * Publishes the new geometry of one clip (Move / Trim).
     *
     * The native side updates the position atomically, so the change is audible while
     * the transport is running and no WAV file is read again. The clip is addressed by
     * its id, so a reordering of the timeline cannot move the audio to another clip.
     */
    suspend fun updateTrackClipGeometry(trackId: Int, clip: ClipUi): Boolean =
        readyOnIo(false) {
            val engineIndex = trackId - 1
            if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
                return@readyOnIo false
            }
            commandMutex.withLock {
                engineCommand { engineHandle ->
                    if (missingTimelineAudio.contains(trackId, clip.id)) return@engineCommand true
                    AudioEngineBridge.nativeUpdateTrackClip(
                        engineHandle,
                        engineIndex,
                        clip.id.toLong(),
                        clip.startFrame,
                        clip.trimStartFrames,
                        clip.lengthFrames,
                    )
                } ?: false
            }
        }

    /** Recomputes the peak envelope of a clip source file (background dispatcher). */
    suspend fun loadClipPeaks(clip: ClipUi): List<Float> = readyOnIo(emptyList<Float>()) {
        assertNotOnMainThread()
        val path = clip.wavPath ?: return@readyOnIo emptyList()
        WaveformPeaks.compute(File(path))
    }

    /**
     * Spec 013.1: imports a WAV file picked through SAF onto [trackId] at [startFrame].
     *
     * The SAF document is copied into a real cache file first (the native importer
     * needs a path), then `dsp::importAndNormalize` resamples it to
     * [PROJECT_SAMPLE_RATE], writes Pcm24 and renames the `.tmp` atomically. The
     * peak envelope of the normalized file is computed on the IO dispatcher, so the
     * returned clip can be drawn immediately. The status line carries the result.
     *
     * Owns the normalized WAV and decoded PCM until [commit] accepts the clip.
     */
    internal suspend fun importWav(
        sourceUri: Uri,
        trackId: Int,
        isCurrent: () -> Boolean,
        commit: suspend (WavImportSuccess, Long, accept: () -> Unit) -> Unit,
    ) {
        if (!isReady || !isCurrent() || trackId !in 1..MAX_TRACKS) return
        var destination: File? = null
        var preparedToken = 0L
        var displayName = ""
        try {
            val accepted = commitPreparedWavImport(
                isCurrent = { isReady && isCurrent() },
                prepare = {
                    val temp = File.createTempFile("import_", ".src", appContext.cacheDir)
                    try {
                        appContext.contentResolver.openInputStream(sourceUri)?.use { input ->
                            temp.outputStream().use { output -> input.copyTo(output) }
                        } ?: throw IOException(WavImportError.FILE_NOT_FOUND.message)
                        displayName = queryDisplayName(sourceUri) ?: temp.name
                        val dstPath = uniqueImportPath(trackId, displayName)
                        val file = File(dstPath)
                        destination = file
                        val response = AudioEngineBridge.nativeImportWav(
                            temp.absolutePath, dstPath, PROJECT_SAMPLE_RATE,
                        ) ?: throw IOException("WAV import failed")
                        val code = WavImportError.fromCode(response[0])
                        if (code != WavImportError.OK) throw IOException(code.message)
                        val frames = (response[4].toLong() shl 32) or
                            (response[3].toLong() and 0xFFFFFFFFL)
                        check(frames > 0)
                        currentCoroutineContext().ensureActive()
                        preparedToken = AudioEngineBridge.nativePrepareClip(dstPath)
                        if (preparedToken == 0L) throw IOException(WavImportError.BAD_HEADER.message)
                        WavImportSuccess(
                            dstPath, response[1], response[2], frames, WaveformPeaks.compute(file),
                        )
                    } finally {
                        temp.delete()
                    }
                },
                commit = { imported, accept ->
                    commit(imported, preparedToken) {
                        accept()
                        updateStatus("Импортировано: $displayName")
                    }
                },
                finish = { committed ->
                    if (preparedToken != 0L) AudioEngineBridge.nativeReleasePreparedClip(preparedToken)
                    destination?.let {
                        File("${it.path}.tmp").delete()
                        if (!committed) it.delete()
                    }
                },
            )
            if (!accepted && isCurrent()) updateStatus("Import could not be added to the current track")
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            if (isCurrent()) updateStatus(error.message ?: "WAV import failed")
        }
    }

    private fun syncTrackClipsLocked(engineHandle: Long, engineIndex: Int, clipList: List<ClipUi>): Boolean {
        AudioEngineBridge.nativeClearTrackClips(engineHandle, engineIndex)
        val accepted = missingTimelineAudio.loadLane(
            engineIndex + 1, clipList,
            load = { clip ->
                AudioEngineBridge.nativeAddTrackClip(
                    engineHandle, engineIndex, clip.id.toLong(), clip.wavPath.orEmpty(),
                    clip.startFrame, clip.trimStartFrames, clip.lengthFrames,
                )
            },
            unreadable = { updateStatus("Could not load ${File(it).name}") },
        )
        if (accepted) missingTimelineAudio.message()?.let(::updateStatus)
        return accepted
    }

    internal val timelinePlaybackRequests = TimelinePlaybackRequests()

    /** Play: seeks if requested and starts the prepared timeline under one engine command. */
    internal suspend fun startTransport(playbackRevision: Long, selectedClipStart: Long?) = transportMutex.withLock {
        readyOnIo(false) { startTransportSerialized(playbackRevision, selectedClipStart) }
    }

    private fun startTransportSerialized(playbackRevision: Long, selectedClipStart: Long?) =
        lifecycle.runReady { engineHandle ->
            if (!timelinePlaybackRequests.isCurrent(playbackRevision)) return@runReady false
            if (selectedClipStart != null) {
                AudioEngineBridge.nativeSetPlayheadFrames(engineHandle, selectedClipStart.coerceAtLeast(0L))
            }
            val hasTakeResult = pendingTake != null || recordingCompletion.value != null
            if (pendingTake != null && !AudioEngineBridge.nativeIsTransportActive(engineHandle)) {
                finishRecording(engineHandle, AudioEngineBridge::nativeStopRecording)
            }
            if (!timelinePlaybackRequests.isCurrent(playbackRevision)) return@runReady false
            val opened = AudioEngineBridge.nativeStartTransport(engineHandle)
            if (!hasTakeResult) {
                updateStatus(if (opened) {
                    synchronized(engineLock) { missingTimelineAudio.message() } ?: "Transport running: tracks + metronome"
                } else {
                    AudioEngineBridge.nativeGetRecordingError(engineHandle)
                        .ifBlank { "Could not open the output stream for playback" }
                })
            }
            opened
        } ?: false

    suspend fun stopTransport() = transportMutex.withLock {
        readyOnIo(Unit) {
            lifecycle.runReady { handle ->
                val hasTakeResult = pendingTake != null || recordingCompletion.value != null
                // Native Stop publishes its intent before waiting for the stream.
                finishRecording(handle, AudioEngineBridge::nativeStopTransport)
                if (!hasTakeResult) updateStatus("Transport stopped")
            }
            Unit
        }
    }

    suspend fun rewindTransport() = transportMutex.withLock {
        readyOnIo(Unit) {
            if (lifecycle.runReady(AudioEngineBridge::nativeRewindTransport) != null) {
                updateStatus("Rewound to the start")
            }
        }
    }

    /**
     * Spec 006: transport seek used by the ruler scrubbing and by the manual
     * `Bar.Beat.Tick` input.
     *
     * The native side clamps the position to `>= 0`. Running playback consumes the
     * atomic seek command at the next audio block boundary.
     */
    suspend fun seekToFrame(frame: Long) = transportMutex.withLock {
        readyOnIo(Unit) {
            lifecycle.runReady { engineHandle ->
                AudioEngineBridge.nativeSetPlayheadFrames(engineHandle, frame.coerceAtLeast(0L))
            }
            Unit
        }
    }

    /**
     * Converts a 1-based `Bar.Beat.Tick` position into transport frames with the
     * engine's own tempo grid, so the manual jump lands exactly on the grid position
     * the timeline displays (same rounding as `core-dsp`).
     */
    fun barBeatTickToFrame(bar: Int, beat: Int, tick: Int): Long = engineCommand { engineHandle ->
        AudioEngineBridge.nativeBarBeatTickToFrame(engineHandle, bar, beat, tick)
    } ?: 0L

    /**
     * Record: captures [source] into a unique WAV for [trackId] at the native transport position.
     *
     * The native output stream keeps mixing every other loaded clip and the metronome,
     * so this is an overdub rather than a replacement take.
     */
    internal suspend fun startRecording(
        trackId: Int,
        source: InputSource,
        identity: ClipOperations.Reservation,
    ): Boolean = transportMutex.withLock {
        readyOnIo(false) { startRecordingSerialized(trackId, source, identity) }
    }

    private data class RecordingInput(val deviceId: Int, val profile: CaptureProfile, val allowDuplicate: Boolean)
    private var recordingStarting = false // guarded by engineLock

    private fun startRecordingSerialized(
        trackId: Int,
        source: InputSource,
        identity: ClipOperations.Reservation,
    ): Boolean {
        val takePath = uniqueTakePath(trackId)
        val take = RecordingTake(identity, trackId, takePath)
        val input = synchronized(engineLock) {
            if (pendingTake != null || recordingCompletion.value != null) return false
            recordingStarting = true
            RecordingInput(selectedDeviceId, selectedProfile, allowDuplicatedCapture)
        }
        try {
            return lifecycle.runReady { engineHandle ->
                val opened = AudioEngineBridge.nativeStartRecording(
                    engineHandle, takePath, source.nativeValue, input.deviceId, input.profile.nativeValue,
                    input.allowDuplicate, trackId - 1, AudioEngineBridge.nativeGetPlayheadFrames(engineHandle),
                )
                val error = if (opened) "" else AudioEngineBridge.nativeGetRecordingError(engineHandle)
                val start = if (opened) AudioEngineBridge.nativeGetRecordingClipStartFrame(engineHandle) else 0L
                synchronized(engineLock) {
                    lifecycle.publish {
                        if (opened) {
                            livePeaks.reset()
                            liveRecordingPeaks = emptyList()
                            liveRecordingFrames = 0L
                            selectedSource = source
                            pendingTake = take.copy(startFrame = start)
                            status = "Recording to Track $trackId: ${File(takePath).name}" +
                                if (input.allowDuplicate) " (diagnostic duplicate override)" else ""
                        } else {
                            recordingCompletion.publish(RecordingCompletion(
                                take, error.ifBlank { "Could not open the selected input; reconnect and retry" },
                            ))
                        }
                    }
                    if (opened) syncCalibrationRouteLocked(engineHandle)
                }
                opened
            } ?: false
        } finally {
            synchronized(engineLock) { recordingStarting = false }
        }
    }

    internal suspend fun stopRecording(identity: ClipOperations.Reservation) = transportMutex.withLock {
        readyOnIo(Unit) {
            if (pendingTake?.identity === identity) {
                lifecycle.runReady { finishRecording(it, AudioEngineBridge::nativeStopRecording) }
            }
            Unit
        }
    }

    /** The caller owns transportMutex; native stop/drain runs outside engineLock. */
    private fun finishRecording(engineHandle: Long, stop: (Long) -> Unit) {
        val take = pendingTake
        if (take != null) {
            val route = synchronized(engineLock) {
                syncCalibrationRouteLocked(engineHandle)
                openCalibrationRoute
            }
            AudioEngineBridge.nativeGetEstimatedLatencyMs(engineHandle)
            synchronized(engineLock) {
                if (route != null && route == openCalibrationRoute && AudioEngineBridge.nativeIsAutoLatencyAvailable(engineHandle)) {
                    calibration.edit(calibration.value.copy(
                        autoOffsetFrames = AudioEngineBridge.nativeGetAutoLatencyOffsetFrames(engineHandle),
                    ))
                }
            }
        }
        stop(engineHandle)
        val completion = take?.let {
            val frames = AudioEngineBridge.nativeGetRecordedFrames(engineHandle)
            val error = AudioEngineBridge.nativeGetRecordingError(engineHandle)
                .ifBlank { if (frames > 0L) "" else "Recording failed: no audio was captured" }
            RecordingCompletion(
                it.copy(startFrame = AudioEngineBridge.nativeGetRecordingClipStartFrame(engineHandle), lengthFrames = frames),
                error,
            )
        }
        synchronized(engineLock) {
            openCalibrationRoute = null
            lifecycle.publish {
                autoLatencyAvailable = false
                if (completion != null) {
                    recordingCompletion.publish(completion)
                    pendingTake = null
                }
            }
        }
    }

    fun updateBpm(value: Double) {
        val clamped = value.coerceIn(20.0, 300.0)
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetBpm(engineHandle, clamped)
            lifecycle.publish { bpm = clamped }
        }
    }

    fun updateMetronomeEnabled(enabled: Boolean) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetMetronomeEnabled(engineHandle, enabled)
            lifecycle.publish { metronomeEnabled = enabled }
        }
    }

    fun setMetronomeGain(gain: Float) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetMetronomeGain(engineHandle, gain.coerceIn(0f, 1f))
        }
    }

    fun updateTimeSignature(numerator: Int, denominator: Int) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetTimeSignature(engineHandle, numerator, denominator)
            lifecycle.publish { timeSignature = TimeSignatureUi(numerator, denominator) }
        }
    }

    /** Pushes every fader / pan / mute / solo change to the realtime mixer immediately. */
    fun updateTrackMix(track: TrackUi, resourceUpdateOwned: Boolean = false): Boolean =
        engineCommand { engineHandle ->
            if (track.id !in 1..MAX_TRACKS) return@engineCommand false
            fun apply(): Boolean = applyTrackNativeStateLocked(engineHandle, track).also { accepted ->
                if (accepted) syncedTrackIds = syncedTrackIds + track.id
            }
            if (resourceUpdateOwned) return@engineCommand apply()
            if (!beginM5ResourceUpdate(preserveBackings = true)) return@engineCommand false
            var coherent = false
            try {
                // Role is validated first. Rejection leaves the whole strip unchanged.
                apply().also { coherent = true }
            } finally {
                finishM5ResourceUpdate(coherent)
            }
        } == true

    private fun applyTrackNativeStateLocked(engineHandle: Long, track: TrackUi): Boolean {
        return applyTrackNativeState(
            track,
            track.id - 1,
            setMix = { index, gain, pan, muted, solo ->
                AudioEngineBridge.nativeSetTrackMixParams(engineHandle, index, gain, pan, muted, solo)
            },
            setEq = { index, eq -> updateTrackEqLocked(engineHandle, index, eq) },
            setReverbSend = { index, send ->
                AudioEngineBridge.nativeSetTrackReverbSend(engineHandle, index, send)
            },
            setRole = { index, role -> AudioEngineBridge.nativeSetTrackRole(engineHandle, index, role) },
            setM5KeysRole = { index, role ->
                AudioEngineBridge.nativeSetTrackM5KeysRole(engineHandle, index, role)
            },
        )
    }

    /** A send is a single native edit; the engine invalidates only dependent preparation. */
    suspend fun updateTrackReverbSend(trackId: Int, send: Float): Boolean = readyOnIo(false) {
        if (trackId !in 1..MAX_TRACKS || send !in 0f..1f) return@readyOnIo false
        m5PumpMutex.withLock {
            synchronized(engineLock) { invalidateM5ObservationLocked() }
            // The pump cannot publish while native control commits the edit. A stream
            // restart must not hold the monitor shared by synchronous UI commands.
            lifecycle.runReady { engineHandle ->
                AudioEngineBridge.nativeSetTrackReverbSend(engineHandle, trackId - 1, send)
                true
            } == true
        }
    }

    /** Pushes the channel EQ of one track to the realtime engine (control thread only). */
    fun updateTrackEq(trackId: Int, eq: ChannelEqUi) {
        engineCommand { engineHandle ->
            updateTrackEqLocked(engineHandle, trackId - 1, eq)
        }
    }

    private fun updateTrackEqLocked(engineHandle: Long, engineIndex: Int, eq: ChannelEqUi) {
        if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
            return
        }
        AudioEngineBridge.nativeSetTrackEqParams(
            engineHandle,
            engineIndex,
            eq.enabled,
            eq.hpfEnabled,
            eq.hpfFreqHz,
            eq.lowGainDb,
            eq.midGainDb,
            eq.midFreqHz,
            eq.highGainDb,
        )
    }

    /** Pushes the master limiter parameters to the realtime engine. */
    fun updateMasterLimiter(limiter: MasterLimiterUi) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetMasterLimiterParams(
                engineHandle,
                limiter.enabled,
                limiter.ceilingDb,
                limiter.releaseMs,
            )
            lifecycle.publish { masterLimiter = limiter }
        }
    }

    /**
     * Spec 014: style intensity 0..2 (1 = preset as authored, 0 = bypass). It scales the
     * Dynamic EQ / unmasking depths without touching the preset itself.
     */
    var styleIntensity by mutableStateOf(1.0f)
        private set

    /** Scales the applied style preset in the realtime engine (Spec 014). */
    fun updateStyleIntensity(intensity: Float): Boolean {
        val clamped = if (intensity.isFinite()) intensity.coerceIn(0f, 2f) else 1f
        return engineCommand { updateM5Configuration(it, intensity = clamped) } != null
    }

    /**
     * Spec 014: A/B bypass of the whole style chain. It is a listening aid only: the
     * state is not stored in the project, no undo step is created and the saved
     * intensity stays untouched.
     */
    private val styleBypassControl = StyleBypassControl(publish = { lifecycle.publish(it) }) { bypass ->
        engineCommand { updateM5Configuration(it, bypass = bypass) } != null
    }
    val styleBypass: Boolean get() = styleBypassControl.bypassed

    fun toggleStyleBypass(): Boolean = engineCommand { styleBypassControl.toggle() } == true

    fun readSpectrumSamples(buffer: FloatArray): Int = engineCommand { engineHandle ->
        AudioEngineBridge.nativeReadSpectrumSamples(engineHandle, buffer)
    } ?: 0

    fun setSpectrumTrackIndex(trackIndex: Int) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetSpectrumTrackIndex(engineHandle, trackIndex)
        }
    }

    fun setAnalysisTrackIndex(trackIndex: Int) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetAnalysisTrackIndex(engineHandle, trackIndex)
        }
    }

    fun spectrumFrameStamp(): Long = engineCommand { AudioEngineBridge.nativeGetSpectrumFrameStamp(it) } ?: 0L

    fun spectrumFrameNumber(): Long = engineCommand { AudioEngineBridge.nativeGetSpectrumFrameNumber(it) } ?: 0L

    fun spectrumDropCount(): Long = engineCommand { AudioEngineBridge.nativeGetSpectrumDropCount(it) } ?: 0L

    fun resetSpectrumBuffer() {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeResetSpectrumBuffer(engineHandle)
        }
    }

    fun computeSpectrum(samples: FloatArray, sampleRate: Int): FloatArray? = engineCommand { engineHandle ->
        AudioEngineBridge.nativeComputeSpectrum(engineHandle, samples, sampleRate)
    }

    /** Spec 014 diagnostics: [published blocks, computed spectra, reduction updates]. */
    fun analysisCounters(): List<Long> = engineCommand { engineHandle ->
        AudioEngineBridge.nativeGetAnalysisCounters(engineHandle)?.toList()
    }.orEmpty()

    fun styleDynamicReductions(): List<Float> = engineCommand { engineHandle ->
        AudioEngineBridge.nativeGetStyleDynamicReductions(engineHandle)?.toList()
    }.orEmpty()

    fun styleUnmaskReductions(): List<Float> = engineCommand { engineHandle ->
        AudioEngineBridge.nativeGetStyleUnmaskReductions(engineHandle)?.toList()
    }.orEmpty()

    /** Reads one owner's dynamic-EQ frame; a slot replacement during the read invalidates it. */
    fun trackStyleDynamicTelemetry(trackIndex: Int): FloatArray? =
        engineCommand { engineHandle ->
            val generation = AudioEngineBridge.nativeGetTrackTelemetryGeneration(
                engineHandle, trackIndex,
            )
            val values = AudioEngineBridge.nativeGetTrackStyleDynamicTelemetry(
                engineHandle, trackIndex, generation,
            ) ?: return@engineCommand null
            stableTrackReductionFrame(
                generation,
                values,
                AudioEngineBridge.nativeGetTrackTelemetryGeneration(engineHandle, trackIndex),
            )
        }

    /** The Keys display is sourced from the shared bus, not an individual Keys track. */
    fun keysBusUnmaskTelemetry(): FloatArray? = engineCommand { engineHandle ->
        AudioEngineBridge.nativeGetKeysStyleUnmaskTelemetry(engineHandle)
    }

    /** Pushes the master reverb parameters to the realtime engine (Spec 009). */
    fun updateMasterReverb(reverb: MasterReverbUi) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetMasterReverbParams(
                engineHandle,
                reverb.enabled,
                reverb.roomSize,
                reverb.damping,
                reverb.width,
                reverb.returnGain,
            )
            lifecycle.publish { masterReverb = reverb }
        }
    }

    /** Exact EQ magnitude curve in dB via `dsp::ChannelEq::magnitudeDbAt` (JNI). */
    fun sampleEqCurve(
        eq: ChannelEqUi,
        freqsHz: DoubleArray,
        sampleRateHz: Double = 48000.0,
    ): FloatArray = engineCommand {
        AudioEngineBridge.nativeSampleChannelEqCurve(
            sampleRateHz,
            eq.enabled,
            eq.hpfEnabled,
            eq.hpfFreqHz,
            eq.lowGainDb,
            eq.midGainDb,
            eq.midFreqHz,
            eq.highGainDb,
            freqsHz,
        )
    } ?: FloatArray(0)

    fun updateMasterGainDb(db: Float) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativeSetMasterGain(engineHandle, dbToLinearGain(db))
            lifecycle.publish { masterGainDb = db }
        }
    }

    fun updateManualLatencyOffsetMs(offsetMs: Float) {
        if (!offsetMs.isFinite()) return
        engineCommand { engineHandle ->
            syncCalibrationRouteLocked(engineHandle)
            calibration.edit(calibration.value.copy(manualOffsetMs = offsetMs.coerceIn(-50f, 100f)))
            applyCalibrationLocked(engineHandle)
        }
    }

    fun updateAutoLatencyEnabled(enabled: Boolean) {
        engineCommand { engineHandle ->
            syncCalibrationRouteLocked(engineHandle)
            calibration.edit(calibration.value.copy(autoEnabled = enabled))
            applyCalibrationLocked(engineHandle)
        }
    }

    fun selectInputDevice(id: Int) {
        engineCommand { engineHandle ->
            if (recordingStarting || pendingTake != null) return@engineCommand
            val changed = selectedDeviceId != id
            lifecycle.publish {
                selectedDeviceId = id
                autoSelectUsbInput = false
            }
            if (changed) resetCalibrationLocked(engineHandle)
        }
    }

    fun selectCaptureProfile(profile: CaptureProfile) {
        engineCommand { engineHandle ->
            if (recordingStarting || pendingTake != null || profile == selectedProfile) return@engineCommand
            lifecycle.publish { selectedProfile = profile }
            resetCalibrationLocked(engineHandle)
        }
    }

    private fun resetCalibrationLocked(engineHandle: Long) {
        calibration.reset()
        openCalibrationRoute = null
        AudioEngineBridge.nativeInvalidateAlignment(engineHandle)
        applyCalibrationLocked(engineHandle)
    }

    private fun syncCalibrationRouteLocked(engineHandle: Long) {
        if (pendingTake == null) return
        val route = AudioEngineBridge.nativeGetCalibrationRoute(engineHandle) ?: return
        if (route.size != 3) return
        val input = inputRoutes[route[0]]
        val output = outputRoutes[route[1]]
        if (input == null || output == null || route[2] <= 0) {
            if (openCalibrationRoute != null || (route[2] > 0 && calibration.hasRoute)) {
                resetCalibrationLocked(engineHandle)
            }
            return
        }
        val key = CalibrationKey(route[0], route[1], selectedProfile.nativeValue, route[2], input, output)
        if (key == openCalibrationRoute) return
        if (openCalibrationRoute != null) AudioEngineBridge.nativeInvalidateAlignment(engineHandle)
        openCalibrationRoute = key
        calibration.open(key)
        applyCalibrationLocked(engineHandle)
    }

    private fun applyCalibrationLocked(engineHandle: Long) {
        val value = calibration.value
        AudioEngineBridge.nativeSetManualLatencyOffsetMs(engineHandle, value.manualOffsetMs)
        AudioEngineBridge.nativeSetAutoLatencyEnabled(engineHandle, value.autoEnabled)
        val available = AudioEngineBridge.nativeIsAutoLatencyAvailable(engineHandle)
        val total = AudioEngineBridge.nativeGetTotalLatencyOffsetFrames(engineHandle)
        lifecycle.publish {
            manualOffsetMs = value.manualOffsetMs
            autoLatencyEnabled = value.autoEnabled
            autoLatencyAvailable = available
            autoLatencyOffsetFrames = value.autoOffsetFrames
            totalLatencyOffsetFrames = total
        }
    }

    /** Plays a reference sine tone (lock-free). */
    fun playReferenceTone(freqHz: Float, durationMs: Int = 450) {
        engineCommand { engineHandle ->
            AudioEngineBridge.nativePlayReferenceTone(engineHandle, freqHz, durationMs)
        }
    }

    /** Analyzes a clip's pitch on Dispatchers.IO. Returns packed result. */
    suspend fun analyzeClipPitch(
        wavPath: String,
        trimStartFrames: Long,
        lengthFrames: Long,
        algo: Int,
    ): FloatArray = readyOnIo(FloatArray(0)) {
        assertNotOnMainThread()
        // The native analyzer only opens/reads the WAV; it never touches the engine.
        // Keep it outside `engineLock` so a long analysis cannot block UI calls such as
        // playReferenceTone() that do need the lock.
        AudioEngineBridge.nativeAnalyzeClipPitch(wavPath, trimStartFrames, lengthFrames, algo)
    }

    /**
     * Spec 014: analyses the vocal clip on Dispatchers.IO and returns the measured
     * formants and problem zones. Returns null when the clip cannot be analysed.
     */
    suspend fun analyzeVoice(
        wavPath: String,
        trimStartFrames: Long,
        lengthFrames: Long,
    ): VoiceAnalysisUi? = readyOnIo<VoiceAnalysisUi?>(null) {
        assertNotOnMainThread()
        val json = AudioEngineBridge.nativeAnalyzeVoice(wavPath, trimStartFrames, lengthFrames)
        VoiceAnalysisParser.parse(json)
    }

    /**
     * Measures the committed Vocal clip for the caller's selection version.
     * Any later publication must use that same version as its transaction precondition.
     */
    internal suspend fun measureM5VoiceRegister(
        clip: ClipUi,
        profile: String,
        expected: ConfigurationVersion,
    ): M5VoiceRegisterMeasurement? = readyOnIo<M5VoiceRegisterMeasurement?>(null) {
        assertNotOnMainThread()
        val trackIndex = clip.trackId - 1
        if (trackIndex !in 0 until MAX_TRACKS) return@readyOnIo null
        val register = when (profile) {
            "chest" -> 1
            "falsetto" -> 2
            else -> return@readyOnIo null
        }
        val (epoch, sourceRevision, settingsRevision) = expected.revisions
        // The JNI registry pins the engine during analysis. Keeping engineLock free
        // lets clip edits and project replacement proceed and invalidate the measurement.
        val values = lifecycle.runReady { handle ->
            AudioEngineBridge.nativeMeasureM5VoiceRegister(
                handle, expected.projectId, expected.generation, epoch, sourceRevision,
                settingsRevision, trackIndex, clip.id.toLong(), register,
            )
        } ?: return@readyOnIo null
        if (configurationVersion() != expected) return@readyOnIo null
        M5VoiceRegisterMeasurement.decode(values)
    }

    /**
     * Renders the full mix to a temporary WAV on the IO dispatcher, then publishes it into
     * `Downloads/MyAndroidDAW/` through MediaStore (no storage permission on Android 10+).
     *
     * Every clip of the timeline is exported with its own trim (`trimStartFrames` and
     * `lengthFrames`), so the export matches exactly what the timeline plays.
     */
    internal suspend fun exportMix(
        snapshot: () -> ProjectSnapshot,
        formatId: Int,
        exportRange: ExportRangeUi,
        publication: ExportPublication,
        m4FallbackReason: M5PathStatus? = null,
    ): WavExportResult = withContext(Dispatchers.IO) {
        var styleToken = 0L
        var m5SnapshotToken = 0L
        var captureFailure: M5PathStatus? = null
        try {
            suspend fun capture() = publication.capture {
                lifecycle.runReady { handle ->
                    val token = if (m4FallbackReason == null) {
                        AudioEngineBridge.nativeCaptureM5ExportSnapshot(handle)
                    } else {
                        0L
                    }
                    captureFailure = when (token) {
                        -1L -> M5PathStatus.Missing
                        -2L -> M5PathStatus.Unavailable
                        else -> null
                    }
                    if (captureFailure != null) return@runReady null
                    m5SnapshotToken = token
                    styleToken = AudioEngineBridge.nativeCaptureExportStyle(handle)
                    if (styleToken == 0L) return@runReady null
                    val project = snapshot()
                    val gain = dbToLinearGain(project.masterGainDb)
                    val range = exportRangeFrames(exportRange, project.bpm, project.timeSignature)
                    project to ExportSettings(
                        gain, project.masterLimiter, range, styleToken, m5SnapshotToken, m4FallbackReason,
                    )
                }
            }

            var captured = capture()
            // Preparation runs outside project/engine locks. Stop, retirement and
            // project replacement can proceed while the worker produces a pin.
            val deadline = SystemClock.elapsedRealtime() + 5_000
            while (captureFailure == M5PathStatus.Missing && publication.isCurrent() &&
                SystemClock.elapsedRealtime() < deadline
            ) {
                when (advanceM5Preparation(restartLive = false)?.state) {
                    M5PreparationState.Ready, M5PreparationState.Active -> {
                        // An editor commit may supersede Ready before capture obtains the pin.
                        captureFailure = null
                        captured = capture()
                        if (captureFailure != M5PathStatus.Missing) break
                    }
                    M5PreparationState.Pending, M5PreparationState.Rendering, M5PreparationState.Deferred -> Unit
                    else -> break
                }
                delay(50)
            }
            val failure = captureFailure
            if (failure != null && publication.isCurrent()) {
                return@withContext WavExportResult(
                    ok = false,
                    error = if (failure == M5PathStatus.Missing) "M5 preparation is not ready for export"
                        else "Could not retain the M5 export snapshot",
                    processing = ExportProcessingStatus(
                        ExportProcessing.M5, ExportProcessing.None, failure, 0u, 0u,
                        canSelectM4 = failure == M5PathStatus.Missing,
                    ),
                )
            }
            val (project, settings) = captured ?: return@withContext unavailableExport
            renderExport(
                project.tracks, project.clips, formatId, exportRange.auto,
                settings, publication,
            )
        } finally {
            if (styleToken != 0L) AudioEngineBridge.nativeReleaseExportStyle(styleToken)
            if (m5SnapshotToken != 0L) {
                AudioEngineBridge.nativeReleaseM5ExportSnapshot(m5SnapshotToken)
            }
        }
    }

    internal fun exportPublication(owner: Job, projectMutex: Mutex, isCurrentProject: () -> Boolean) =
        ExportPublication(lifecycle, projectMutex, isCurrentProject, owner)

    private data class ExportSettings(
        val masterGain: Float,
        val limiter: MasterLimiterUi,
        val frames: Pair<Long, Long>,
        val styleToken: Long,
        val m5SnapshotToken: Long,
        val m4FallbackReason: M5PathStatus?,
    )

    private suspend fun renderExport(
        tracks: List<TrackUi>,
        clips: List<ClipUi>,
        formatId: Int,
        autoRange: Boolean,
        settings: ExportSettings,
        publication: ExportPublication,
    ): WavExportResult {
        val trackById = tracks.associateBy { it.id }
        val exportClips = clips
        if (exportClips.isEmpty()) {
            return WavExportResult(
                ok = false,
                error = "Record at least one clip before exporting",
            )
        }

        val wavPaths = Array(exportClips.size) { exportClips[it].wavPath.orEmpty() }
        val startFrames = LongArray(exportClips.size) { exportClips[it].startFrame }
        val trimStartFrames = LongArray(exportClips.size) { exportClips[it].trimStartFrames }
        val lengthFrames = LongArray(exportClips.size) { exportClips[it].lengthFrames }
        val gains = FloatArray(exportClips.size) {
            dbToLinearGain(trackById[exportClips[it].trackId]?.gainDb ?: 0f)
        }
        val pans = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.pan ?: 0f
        }
        val muted = BooleanArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.muted ?: false
        }
        val solo = BooleanArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.solo ?: false
        }
        // Spec 008: the export must sound identical to the live playback, so every clip
        // carries the EQ of its track and the master limiter is applied as well.
        val eqEnabled = BooleanArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.enabled ?: false
        }
        val eqHpfEnabled = BooleanArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.hpfEnabled ?: false
        }
        val eqHpfFreqHz = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.hpfFreqHz ?: 80f
        }
        val eqLowGainDb = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.lowGainDb ?: 0f
        }
        val eqMidGainDb = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.midGainDb ?: 0f
        }
        val eqMidFreqHz = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.midFreqHz ?: 1000f
        }
        val eqHighGainDb = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.eq?.highGainDb ?: 0f
        }
        // Spec 009: the export carries the same per-track reverb sends and the same
        // master reverb as the live engine, so the rendered WAV matches playback.
        val reverbSends = FloatArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.reverbSend ?: 0f
        }
        // Spec 014: each clip carries the role of its track so the native export can
        // select the same Vocal Dynamic EQ and Keys unmasking as Live playback.
        val trackRoles = IntArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.role?.nativeValue ?: TrackRole.OTHER.nativeValue
        }
        val trackM5KeysRoles = IntArray(exportClips.size) {
            trackById[exportClips[it].trackId]?.m5KeysRole?.nativeValue ?: M5KeysRole.RIFF.nativeValue
        }
        val trackIndices = IntArray(exportClips.size) { index ->
            exportClips[index].trackId - 1
        }

        val fileName = "MyAndroidDAW_mix_${timestamp()}.wav"
        val temp = File(appContext.cacheDir, "export_${java.util.UUID.randomUUID()}.wav")
        // Spec 013.1: the custom bar range is converted with the timeline grid, so the
        // exported window matches exactly what the ruler shows. Auto passes 0/0 and
        // lets the native side derive the length from the audible clips.
        val (rangeStartFrame, rangeEndFrame) = settings.frames
        return try {
            runProjectExport(
                unavailable = unavailableExport,
                isCurrent = publication::isCurrent,
                render = render@ {
                    val started = AudioEngineBridge.nativeStartExportMixToWav(
                        settings.styleToken,
                        settings.m5SnapshotToken,
                        (settings.m4FallbackReason ?: M5PathStatus.Disabled).ordinal,
                        wavPaths,
                        startFrames,
                        trimStartFrames,
                        lengthFrames,
                        gains,
                        pans,
                        muted,
                        solo,
                        settings.masterGain,
                        temp.absolutePath,
                        formatId,
                        eqEnabled,
                        eqHpfEnabled,
                        eqHpfFreqHz,
                        eqLowGainDb,
                        eqMidGainDb,
                        eqMidFreqHz,
                        eqHighGainDb,
                        settings.limiter.enabled,
                        settings.limiter.ceilingDb,
                        settings.limiter.releaseMs,
                        reverbSends,
                        trackRoles,
                        trackM5KeysRoles,
                        trackIndices,
                        rangeStartFrame,
                        rangeEndFrame,
                        autoRange,
                    )
                    val token = started?.takeIf { it.startsWith("STARTED|") }
                        ?.substringAfter('|')?.toLongOrNull() ?: return@render started
                    try {
                        var response = AudioEngineBridge.nativePollExport(token)
                        while (response == null && publication.isCurrent()) {
                            delay(25)
                            if (!publication.isCurrent()) break
                            response = AudioEngineBridge.nativePollExport(token)
                        }
                        response
                    } finally {
                        AudioEngineBridge.nativeReleaseExport(token)
                    }
                },
                publish = publish@ { response ->
                    val parts = response.orEmpty().split("|")
                    val processing = ExportProcessingStatus.decode(parts.takeLast(ExportProcessingStatus.WIRE_FIELDS))
                    if (parts.firstOrNull() != "OK") {
                        return@publish WavExportResult(
                            ok = false,
                            error = parts.drop(1).dropLast(
                                if (processing == null) 0 else ExportProcessingStatus.WIRE_FIELDS,
                            )
                                .joinToString("|").ifBlank { "Offline mixdown failed" },
                            processing = processing,
                        )
                    }
                    val framesWritten = parts.getOrNull(1)?.toLongOrNull() ?: 0L
                    val peakLinear = parts.getOrNull(2)?.toFloatOrNull() ?: 0.0f
                    val sampleRate = parts.getOrNull(3)?.toIntOrNull()?.takeIf { it > 0 } ?: PROJECT_SAMPLE_RATE
                    val location = publishToDownloads(temp, fileName, publication)
                    WavExportResult(
                        ok = true,
                        fileName = fileName,
                        location = location,
                        durationSeconds = framesWritten.toDouble() / sampleRate,
                        peakLinear = peakLinear,
                        processing = processing,
                    )
                },
                cleanup = { temp.delete() },
            )
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            WavExportResult(
                ok = false,
                error = error.message ?: "Export failed",
            )
        }
    }

    private val unavailableExport = WavExportResult(ok = false, error = "Audio engine is unavailable")

    /** Invalidates commands immediately; the registry drains in-flight owners off the UI thread. */
    fun release() {
        lifecycle.release()
        mutableM5Status.value = null
    }

    private fun uniqueTakePath(trackId: Int): String {
        sessionDir.mkdirs()
        return File(sessionDir, "track_${trackId}_take_${java.util.UUID.randomUUID()}.wav").absolutePath
    }

    /**
     * Collision-free path for an imported take: the sanitized display name of the
     * source file, the target track and a timestamp (same scheme as [uniqueTakePath]).
     */
    private fun uniqueImportPath(trackId: Int, displayName: String): String {
        sessionDir.mkdirs()
        val base = displayName.substringBeforeLast('.')
            .map { char -> if (char.isLetterOrDigit() || char == '-' || char == '_') char else '_' }
            .joinToString("")
            .take(40)
            .ifBlank { "import" }
        return File(sessionDir, "${base}_track${trackId}_import_${java.util.UUID.randomUUID()}.wav").absolutePath
    }

    /** DISPLAY_NAME of a SAF document, or null when the provider does not report it. */
    private fun queryDisplayName(uri: Uri): String? =
        appContext.contentResolver.query(uri, null, null, null, null)?.use { cursor ->
            val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            if (index >= 0 && cursor.moveToFirst()) cursor.getString(index) else null
        }

    private fun timestamp(): String =
        SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())

    private suspend fun publishToDownloads(
        source: File, fileName: String, publication: ExportPublication,
    ): String {
        val resolver = appContext.contentResolver
        val values = ContentValues().apply {
            put(MediaStore.MediaColumns.DISPLAY_NAME, fileName)
            put(MediaStore.MediaColumns.MIME_TYPE, "audio/wav")
            put(
                MediaStore.MediaColumns.RELATIVE_PATH,
                Environment.DIRECTORY_DOWNLOADS + "/MyAndroidDAW",
            )
            put(MediaStore.MediaColumns.IS_PENDING, 1)
        }
        publication.publishPending(
            create = {
                resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
                    ?: throw IOException("MediaStore rejected the export destination")
            },
            copy = { uri ->
                resolver.openOutputStream(uri)?.use { output ->
                    source.inputStream().use { input -> input.copyTo(output) }
                } ?: throw IOException("Could not open the MediaStore output stream")
            },
            publish = { uri ->
                val published = ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }
                if (resolver.update(uri, published, null, null) != 1) {
                    throw IOException("MediaStore did not publish the export")
                }
            },
            discard = { uri -> resolver.delete(uri, null, null) },
        )
        return "Downloads/MyAndroidDAW/$fileName"
    }
}

/** Debug-only guard: pitch analysis and file reading must never run on the main thread. */
internal fun assertNotOnMainThread() {
    if (BuildConfig.DEBUG) {
        check(Looper.getMainLooper().thread !== Thread.currentThread()) {
            "Blocking analysis/file reading must not run on the main thread"
        }
    }
}
