package com.daw.ui.studio

import android.content.ContentValues
import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.net.Uri
import android.os.Environment
import android.os.Looper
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
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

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
 * Every JNI call is serialised through [engineLock]; the control calls that open or close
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
    private var syncedTrackIds: Set<Int> = emptySet()

    val engineHandle: Long = AudioEngineBridge.nativeCreate()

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

    private val latencyCalibrationStore = LatencyCalibrationStore(appContext)

    var selectedProfile by mutableStateOf(CaptureProfile.default)
    var selectedSource by mutableStateOf(InputSource.MONO_IN_1)
    var selectedDeviceId by mutableIntStateOf(0)
    var autoSelectUsbInput by mutableStateOf(true)
    var allowDuplicatedCapture by mutableStateOf(false)
    var availableInputs by mutableStateOf(emptyList<AudioDeviceInfo>())

    /** Take currently being written by the native capture worker. */
    var pendingTake by mutableStateOf<RecordingTake?>(null)
        private set

    /** Last successfully finished take. */
    var activeTake by mutableStateOf<RecordingTake?>(null)
        private set

    /** Take whose capture failed or was abandoned; its live clip must be dropped. */
    var failedTake by mutableStateOf<RecordingTake?>(null)
        private set

    /**
     * Live peak envelope of the take being recorded.
     *
     * The values are polled outside the audio callback and bound to the captured frames.
     */
    var liveRecordingPeaks by mutableStateOf(emptyList<Float>())
        private set

    /**
     * Exact peak envelope of the finished take.
     *
     * Calculated from the recorded WAV file on a background dispatcher once the capture
     * has stopped.
     */
    var takeWaveformPeaks by mutableStateOf(emptyList<Float>())
        private set

    private val livePeaks = LivePeakAccumulator()
    private val sessionDir = File(
        appContext.getExternalFilesDir(null) ?: appContext.filesDir,
        "session",
    ).apply { mkdirs() }

    fun updateStatus(message: String) {
        status = message
    }

    /** Re-reads the connected input devices and keeps the USB auto-selection in sync. */
    fun refreshDevices(audioManager: AudioManager) {
        val devices = audioManager.getDevices(AudioManager.GET_DEVICES_INPUTS).toList()
        availableInputs = devices
        if (selectedDeviceId != 0 && devices.none { it.id == selectedDeviceId }) {
            selectedDeviceId = 0
            autoSelectUsbInput = true
        }
        if (selectedDeviceId == 0 && autoSelectUsbInput) {
            selectedDeviceId = devices.firstOrNull {
                it.type == AudioDeviceInfo.TYPE_USB_DEVICE ||
                    it.type == AudioDeviceInfo.TYPE_USB_HEADSET
            }?.id ?: 0
            if (selectedDeviceId != 0) {
                loadLatencyCalibrationForDevice(selectedDeviceId)
            }
        }
    }

    /** Polls the engine snapshot (30-60 Hz, outside the audio callback). */
    suspend fun poll() = withContext(Dispatchers.IO) {
        val next = synchronized(engineLock) {
            val position = AudioEngineBridge.nativeGetBarBeatTick(engineHandle)
            val peaks = AudioEngineBridge.nativeGetMasterPeaks(engineHandle)
            val trackPeaks = AudioEngineBridge.nativeGetTrackPeaks(
                engineHandle,
                MAX_TRACKS,
            )
            val analysis = AudioEngineBridge.nativeGetAnalysisCounters(engineHandle)
            EngineSnapshot(
                rawPeakLeft = AudioEngineBridge.nativeGetRawInputPeakLeft(engineHandle),
                rawPeakRight = AudioEngineBridge.nativeGetRawInputPeakRight(engineHandle),
                routedPeak = AudioEngineBridge.nativeGetRoutedPeak(engineHandle),
                channelDifference = AudioEngineBridge.nativeGetChannelDifference(engineHandle),
                channelDuplicationDetected =
                    AudioEngineBridge.nativeIsChannelDuplicationDetected(engineHandle),
                streamDiagnostics =
                    AudioEngineBridge.nativeGetInputStreamDiagnostics(engineHandle),
                recordingError = AudioEngineBridge.nativeGetRecordingError(engineHandle),
                latencyMs = AudioEngineBridge.nativeGetEstimatedLatencyMs(engineHandle),
                autoLatencyEnabled = AudioEngineBridge.nativeIsAutoLatencyEnabled(engineHandle),
                autoLatencyAvailable = AudioEngineBridge.nativeIsAutoLatencyAvailable(engineHandle),
                autoLatencyOffsetFrames = AudioEngineBridge.nativeGetAutoLatencyOffsetFrames(engineHandle),
                totalLatencyOffsetFrames = AudioEngineBridge.nativeGetTotalLatencyOffsetFrames(engineHandle),
                captureOverruns = AudioEngineBridge.nativeGetCaptureOverrunCount(engineHandle),
                playbackUnderruns = AudioEngineBridge.nativeGetPlaybackUnderrunCount(engineHandle),
                recordingActive = AudioEngineBridge.nativeIsRecordingActive(engineHandle),
                playbackActive = AudioEngineBridge.nativeIsPlaybackActive(engineHandle),
                transportActive = AudioEngineBridge.nativeIsTransportActive(engineHandle),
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
                trackPeaks = trackPeaks.toList(),
                bpm = AudioEngineBridge.nativeGetBpm(engineHandle),
                metronomeEnabled = AudioEngineBridge.nativeIsMetronomeEnabled(engineHandle),
                masterGainReductionDb =
                    AudioEngineBridge.nativeGetMasterGainReductionDb(engineHandle),
                spectrumPublishedBlocks = analysis?.getOrElse(0) { 0L } ?: 0L,
                spectrumComputedBlocks = analysis?.getOrElse(1) { 0L } ?: 0L,
                reductionUpdateBlocks = analysis?.getOrElse(2) { 0L } ?: 0L,
                spectrumDroppedBlocks = spectrumDropCount(),
            )
        }
        snapshot = next
        bpm = next.bpm
        metronomeEnabled = next.metronomeEnabled
        autoLatencyEnabled = next.autoLatencyEnabled
        autoLatencyAvailable = next.autoLatencyAvailable
        autoLatencyOffsetFrames = next.autoLatencyOffsetFrames
        totalLatencyOffsetFrames = next.totalLatencyOffsetFrames
        if (next.recordingActive) {
            // The routed peak of the polled block is bound to the frame it was captured at.
            livePeaks.add(next.recordedFrames, next.routedPeak)
            liveRecordingPeaks = livePeaks.envelope(
                next.recordedFrames,
                WaveformPeaks.DefaultBinCount,
            )
        }
    }

    /** Prepares every UI track clip and mixes into the native engine before transport. */
    suspend fun syncTracks(
        tracks: List<TrackUi>,
        clips: List<ClipUi>,
        replaceProject: Boolean = false,
    ) =
        withContext(Dispatchers.IO) {
            commandMutex.withLock {
                synchronized(engineLock) {
                    val incomingIds = tracks.mapTo(mutableSetOf()) { it.id }
                    for (id in 1..MAX_TRACKS) {
                        if (replaceProject || (id in syncedTrackIds && id !in incomingIds)) {
                            AudioEngineBridge.nativeRetireTrack(engineHandle, id - 1)
                        } else if (id !in incomingIds) {
                            AudioEngineBridge.nativeClearTrackClips(engineHandle, id - 1)
                        }
                    }
                    syncedTrackIds = incomingIds
                    tracks.forEach { track ->
                        val engineIndex = track.id - 1
                        if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
                            return@forEach
                        }
                        syncTrackClipsLocked(engineIndex, clips.filter { it.trackId == track.id })
                        AudioEngineBridge.nativeSetTrackMixParams(
                            engineHandle,
                            engineIndex,
                            dbToLinearGain(track.gainDb),
                            track.pan,
                            track.muted,
                            track.solo,
                        )
                        // Spec 009: the reverb send resyncs with the rest of the strip.
                        AudioEngineBridge.nativeSetTrackReverbSend(
                            engineHandle,
                            engineIndex,
                            track.reverbSend.coerceIn(0f, 1f),
                        )
                    }
                }
            }
        }

    /**
     * Replaces the clip list of one track (split, delete, a new take).
     *
     * The WAV files are decoded by the engine on the control thread; a missing file only
     * leaves the clip silent, it never crashes the app.
     */
    suspend fun syncTrackClips(trackId: Int, clips: List<ClipUi>): Boolean =
        withContext(Dispatchers.IO) {
            val engineIndex = trackId - 1
            if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
                return@withContext false
            }
            commandMutex.withLock {
                synchronized(engineLock) {
                    syncTrackClipsLocked(
                        engineIndex,
                        clips.filter { it.trackId == trackId },
                    )
                }
            }
            true
        }

    /**
     * Publishes the new geometry of one clip (Move / Trim).
     *
     * The native side updates the position atomically, so the change is audible while
     * the transport is running and no WAV file is read again. The clip is addressed by
     * its id, so a reordering of the timeline cannot move the audio to another clip.
     */
    suspend fun updateTrackClipGeometry(trackId: Int, clip: ClipUi): Boolean =
        withContext(Dispatchers.IO) {
            val engineIndex = trackId - 1
            if (engineIndex < 0 || engineIndex >= MAX_TRACKS) {
                return@withContext false
            }
            commandMutex.withLock {
                synchronized(engineLock) {
                    AudioEngineBridge.nativeUpdateTrackClip(
                        engineHandle,
                        engineIndex,
                        clip.id.toLong(),
                        clip.startFrame,
                        clip.trimStartFrames,
                        clip.lengthFrames,
                    )
                }
            }
        }

    /** Recomputes the peak envelope of a clip source file (background dispatcher). */
    suspend fun loadClipPeaks(clip: ClipUi): List<Float> = withContext(Dispatchers.IO) {
        assertNotOnMainThread()
        val path = clip.wavPath ?: return@withContext emptyList()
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
     * @return metadata of the imported clip, or `null` on failure (status set).
     */
    suspend fun importWav(
        sourceUri: Uri,
        trackId: Int,
        startFrame: Long,
    ): WavImportSuccess? = withContext(Dispatchers.IO) {
        assertNotOnMainThread()
        if (trackId < 1 || trackId > MAX_TRACKS) {
            status = "Track $trackId does not exist"
            return@withContext null
        }
        val temp = File(appContext.cacheDir, "import_${System.nanoTime()}.src")
        try {
            appContext.contentResolver.openInputStream(sourceUri)?.use { input ->
                temp.outputStream().use { output -> input.copyTo(output) }
            } ?: run {
                status = WavImportError.FILE_NOT_FOUND.message
                return@withContext null
            }
            if (temp.length() <= 44L) {
                status = WavImportError.BAD_HEADER.message
                return@withContext null
            }
            // Best-effort pre-check on the project directory; the native importer
            // re-checks 1.2× the expected output size before writing.
            if (temp.length() * 2L > sessionDir.usableSpace) {
                status = WavImportError.NOT_ENOUGH_SPACE.message
                return@withContext null
            }
            val displayName = queryDisplayName(sourceUri) ?: temp.name
            val dstPath = uniqueImportPath(trackId, displayName)
            val response = synchronized(engineLock) {
                AudioEngineBridge.nativeImportWav(
                    temp.absolutePath,
                    dstPath,
                    PROJECT_SAMPLE_RATE,
                )
            }
            val code = response.getOrElse(0) { WavImportError.BAD_HEADER.code }
            if (code != WavImportError.OK.code) {
                status = WavImportError.fromCode(code).message
                return@withContext null
            }
            val channels = response.getOrElse(1) { 1 }
            val sampleRate = response.getOrElse(2) { PROJECT_SAMPLE_RATE }
            val framesLow = response.getOrElse(3) { 0 }.toLong() and 0xFFFFFFFFL
            val framesHigh = response.getOrElse(4) { 0 }.toLong()
            val frames = (framesHigh shl 32) or framesLow
            if (frames <= 0L) {
                status = WavImportError.NO_FRAMES.message
                return@withContext null
            }
            val peaks = WaveformPeaks.compute(File(dstPath))
            status = "Импортировано: $displayName"
            WavImportSuccess(
                dstPath = dstPath,
                channels = channels,
                sampleRate = sampleRate,
                frames = frames,
                waveformPeaks = peaks,
            )
        } finally {
            temp.delete()
        }
    }

    private fun syncTrackClipsLocked(engineIndex: Int, clipList: List<ClipUi>) {
        AudioEngineBridge.nativeClearTrackClips(engineHandle, engineIndex)
        var missing = 0
        clipList.forEach { clip ->
            val loaded = AudioEngineBridge.nativeAddTrackClip(
                engineHandle,
                engineIndex,
                clip.id.toLong(),
                clip.wavPath.orEmpty(),
                clip.startFrame,
                clip.trimStartFrames,
                clip.lengthFrames,
            )
            if (!loaded) {
                missing++
            }
        }
        if (missing > 0) {
            // A WAV file that is not on the disk anymore does not crash the app: the clip
            // stays in the project, but it does not produce any sound.
            status = "$missing WAV file(s) are missing: the affected clips stay silent"
        }
    }

    /** Play: starts the transport with all prepared track clips and the metronome. */
    suspend fun startTransport() = withContext(Dispatchers.IO) {
        val started = synchronized(engineLock) {
            AudioEngineBridge.nativeStartTransport(engineHandle)
        }
        status = if (started) {
            "Transport running: tracks + metronome"
        } else {
            "Could not open the output stream for playback"
        }
        started
    }

    suspend fun stopTransport() = withContext(Dispatchers.IO) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeStopTransport(engineHandle)
        }
        status = "Transport stopped"
    }

    suspend fun rewindTransport() = withContext(Dispatchers.IO) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeRewindTransport(engineHandle)
        }
        status = "Rewound to the start"
    }

    /**
     * Spec 006: transport seek used by the ruler scrubbing and by the manual
     * `Bar.Beat.Tick` input.
     *
     * The native side clamps the position to `>= 0` and publishes it through the
     * lock-free playhead atomic, so the change takes effect immediately, even while
     * the transport is running (the clips and the metronome continue from the new
     * position on the next audio block).
     */
    fun seekToFrame(frame: Long) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetPlayheadFrames(engineHandle, frame.coerceAtLeast(0L))
        }
    }

    /**
     * Converts a 1-based `Bar.Beat.Tick` position into transport frames with the
     * engine's own tempo grid, so the manual jump lands exactly on the grid position
     * the timeline displays (same rounding as `core-dsp`).
     */
    fun barBeatTickToFrame(bar: Int, beat: Int, tick: Int): Long = synchronized(engineLock) {
        AudioEngineBridge.nativeBarBeatTickToFrame(engineHandle, bar, beat, tick)
    }

    /**
     * Record: captures [source] into a unique WAV for [trackId], starting at [startFrame].
     *
     * The native output stream keeps mixing every other loaded clip and the metronome,
     * so this is an overdub rather than a replacement take.
     */
    suspend fun startRecording(
        trackId: Int,
        source: InputSource,
        startFrame: Long,
    ): Boolean = withContext(Dispatchers.IO) {
        // A still-pending take means the previous capture ended abnormally (the engine
        // stops itself on a channel-duplication failure): its live clip is dropped.
        pendingTake?.let { failed -> failedTake = failed }
        pendingTake = null
        livePeaks.reset()
        liveRecordingPeaks = emptyList()
        takeWaveformPeaks = emptyList()
        activeTake = null
        failedTake = null

        val takePath = uniqueTakePath(trackId)
        val take = RecordingTake(
            trackId = trackId,
            wavPath = takePath,
            startFrame = startFrame.coerceAtLeast(0L),
            lengthFrames = 0L,
        )
        pendingTake = take
        selectedSource = source
        val started = synchronized(engineLock) {
            AudioEngineBridge.nativeStartRecording(
                engineHandle,
                takePath,
                source.nativeValue,
                selectedDeviceId,
                selectedProfile.nativeValue,
                allowDuplicatedCapture,
                trackId - 1,
                take.startFrame,
            )
        }
        status = if (started) {
            "Recording to Track $trackId: ${File(takePath).name}" +
                if (allowDuplicatedCapture) " (diagnostic duplicate override)" else ""
        } else {
            pendingTake = null
            synchronized(engineLock) {
                AudioEngineBridge.nativeGetRecordingError(engineHandle)
            }.ifBlank { "Could not open the selected input; reconnect and retry" }
        }
        started
    }

    /** Stops capture and returns the finished take, or null when the capture failed. */
    suspend fun stopRecording(): RecordingTake? = withContext(Dispatchers.IO) {
        val take = pendingTake
        val result = synchronized(engineLock) {
            AudioEngineBridge.nativeStopRecording(engineHandle)
            val error = AudioEngineBridge.nativeGetRecordingError(engineHandle)
            val frames = AudioEngineBridge.nativeGetRecordedFrames(engineHandle)
            error to frames
        }
        val (error, frames) = result
        pendingTake = null
        if (error.isBlank() && take != null && frames > 0L) {
            val finished = take.copy(lengthFrames = frames)
            activeTake = finished
            failedTake = null
            // The disk worker closes the WAV before the engine returns, so the exact peak
            // envelope can be calculated here - on the IO dispatcher, never in the audio
            // thread.
            takeWaveformPeaks = WaveformPeaks.compute(File(finished.wavPath))
            status = "Recording saved on Track ${finished.trackId}: " +
                File(finished.wavPath).name
            finished
        } else {
            activeTake = null
            failedTake = take
            takeWaveformPeaks = emptyList()
            status = error.ifBlank { "Recording failed: no audio was captured" }
            null
        }
    }

    fun updateBpm(value: Double) {
        val clamped = value.coerceIn(20.0, 300.0)
        bpm = clamped
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetBpm(engineHandle, clamped)
        }
    }

    fun updateMetronomeEnabled(enabled: Boolean) {
        metronomeEnabled = enabled
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetMetronomeEnabled(engineHandle, enabled)
        }
    }

    fun setMetronomeGain(gain: Float) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetMetronomeGain(engineHandle, gain.coerceIn(0f, 1f))
        }
    }

    fun updateTimeSignature(numerator: Int, denominator: Int) {
        timeSignature = TimeSignatureUi(numerator, denominator)
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetTimeSignature(engineHandle, numerator, denominator)
        }
    }

    /** Pushes every fader / pan / mute / solo change to the realtime mixer immediately. */
    fun updateTrackMix(track: TrackUi) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetTrackMixParams(
                engineHandle,
                track.id - 1,
                dbToLinearGain(track.gainDb),
                track.pan,
                track.muted,
                track.solo,
            )
            // Spec 008: the EQ travels with the track, so the strip and the engine are
            // always in sync after an Undo / Redo or a project load.
            updateTrackEqLocked(track.id - 1, track.eq)
            // Spec 009: the reverb send travels with the track as well.
            AudioEngineBridge.nativeSetTrackReverbSend(
                engineHandle,
                track.id - 1,
                track.reverbSend.coerceIn(0f, 1f),
            )
            // Spec 014: track role drives the role-based buses / unmasking.
            AudioEngineBridge.nativeSetTrackRole(
                engineHandle,
                track.id - 1,
                track.role.nativeValue,
            )
        }
    }

    /** Pushes the channel EQ of one track to the realtime engine (control thread only). */
    fun updateTrackEq(trackId: Int, eq: ChannelEqUi) {
        synchronized(engineLock) {
            updateTrackEqLocked(trackId - 1, eq)
        }
    }

    private fun updateTrackEqLocked(engineIndex: Int, eq: ChannelEqUi) {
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
        masterLimiter = limiter
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetMasterLimiterParams(
                engineHandle,
                limiter.enabled,
                limiter.ceilingDb,
                limiter.releaseMs,
            )
        }
    }

    /**
     * Spec 014: style intensity 0..2 (1 = preset as authored, 0 = bypass). It scales the
     * Dynamic EQ / unmasking depths without touching the preset itself.
     */
    var styleIntensity by mutableStateOf(1.0f)
        private set

    /** Scales the applied style preset in the realtime engine (Spec 014). */
    fun updateStyleIntensity(intensity: Float) {
        val clamped = if (intensity.isFinite()) intensity.coerceIn(0f, 2f) else 1f
        styleIntensity = clamped
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetStyleIntensity(engineHandle, clamped)
        }
    }

    /**
     * Spec 014: A/B bypass of the whole style chain. It is a listening aid only: the
     * state is not stored in the project, no undo step is created and the saved
     * intensity stays untouched.
     */
    private val styleBypassControl = StyleBypassControl { bypass ->
        AudioEngineBridge.nativeSetStyleBypass(engineHandle, bypass)
    }
    val styleBypass: Boolean get() = styleBypassControl.bypassed

    fun toggleStyleBypass() {
        synchronized(engineLock) {
            styleBypassControl.toggle()
        }
    }

    /** Applies an author style preset (JSON) to the realtime engine (Spec 014). */
    fun applyStylePreset(presetJson: String) = synchronized(engineLock) {
        styleBypassControl.applyPreset {
            AudioEngineBridge.nativeApplyStylePreset(engineHandle, presetJson)
            val json = org.json.JSONObject(presetJson)
            val style = json.optJSONObject("style")
            val vde = style?.optJSONObject("vocalDynamicEq")
            val vdeEnabled = vde?.optBoolean("enabled", true) ?: true
            val bands = vde?.optJSONArray("bands")
            val count = bands?.length() ?: 0
            val freqs = FloatArray(count)
            val qs = FloatArray(count)
            val thresholds = FloatArray(count)
            val ratios = FloatArray(count)
            val attacks = FloatArray(count)
            val releases = FloatArray(count)
            val depths = FloatArray(count)
            for (i in 0 until count) {
                val o = bands?.optJSONObject(i) ?: continue
                freqs[i] = o.optDouble("frequencyHz", 1000.0).toFloat()
                qs[i] = o.optDouble("q", 2.0).toFloat()
                thresholds[i] = o.optDouble("thresholdDb", -18.0).toFloat()
                ratios[i] = o.optDouble("ratio", 3.0).toFloat()
                attacks[i] = o.optDouble("attackMs", 5.0).toFloat()
                releases[i] = o.optDouble("releaseMs", 50.0).toFloat()
                depths[i] = o.optDouble("depthDb", -6.0).toFloat()
            }
            AudioEngineBridge.nativeSetStyleDynamicEq(
                engineHandle, vdeEnabled,
                if (count > 0) freqs else null,
                if (count > 0) qs else null,
                if (count > 0) thresholds else null,
                if (count > 0) ratios else null,
                if (count > 0) attacks else null,
                if (count > 0) releases else null,
                if (count > 0) depths else null,
                count,
            )

            val su = style?.optJSONObject("synthUnmasking")
            val suEnabled = su?.optBoolean("enabled", true) ?: true
            val modeStr = su?.optString("mode", "sidechain_dynamic") ?: "sidechain_dynamic"
            val mode = if (modeStr == "static_carve") 1 else 2
            val staticBands = su?.optJSONArray("bands") // reuse? static carve bands not separate in json?
            // Static carve bands come from same bands array in preset? Spec uses synthUnmasking.bands for sidechain; static carve uses formants?
            // We'll pass empty static; sidechain bands from bands.
            val ubands = su?.optJSONArray("bands")
            val ucount = if (suEnabled) (ubands?.length() ?: 0) else 0
            val sfreqs = FloatArray(ucount)
            val sqs = FloatArray(ucount)
            val sthrs = FloatArray(ucount)
            val sratios = FloatArray(ucount)
            val sattacks = FloatArray(ucount)
            val sreleases = FloatArray(ucount)
            val smax = FloatArray(ucount)
            for (i in 0 until ucount) {
                val o = ubands?.optJSONObject(i) ?: continue
                sfreqs[i] = o.optDouble("frequencyHz", 1000.0).toFloat()
                sqs[i] = o.optDouble("q", 3.0).toFloat()
                sthrs[i] = o.optDouble("thresholdDb", -18.0).toFloat()
                sratios[i] = o.optDouble("ratio", 3.0).toFloat()
                sattacks[i] = o.optDouble("attackMs", 5.0).toFloat()
                sreleases[i] = o.optDouble("releaseMs", 50.0).toFloat()
                smax[i] = o.optDouble("maxReductionDb", -6.0).toFloat()
            }
            val actualMode = if (!suEnabled) 0 else mode
            AudioEngineBridge.nativeSetStyleUnmasking(
                engineHandle,
                actualMode,
                null, null, null, 0,
                if (ucount > 0) sfreqs else null,
                if (ucount > 0) sqs else null,
                if (ucount > 0) sthrs else null,
                if (ucount > 0) sratios else null,
                if (ucount > 0) sattacks else null,
                if (ucount > 0) sreleases else null,
                if (ucount > 0) smax else null,
                ucount,
            )

            val sr = style?.optJSONObject("smartReverb")
            val smartEnabled = sr?.optBoolean("enabled", true) ?: true
            AudioEngineBridge.nativeSetStyleSmartReverb(
                engineHandle,
                smartEnabled && (sr != null),
                (sr?.optDouble("wetHpfFreqHz", 500.0) ?: 500.0).toFloat(),
                (sr?.optDouble("wetLpfFreqHz", 6000.0) ?: 6000.0).toFloat(),
                (sr?.optDouble("preDelayMs", 25.0) ?: 25.0).toFloat(),
                (sr?.optDouble("duckThresholdDb", -20.0) ?: -20.0).toFloat(),
                (sr?.optDouble("duckRatio", 3.0) ?: 3.0).toFloat(),
                (sr?.optDouble("duckAttackMs", 5.0) ?: 5.0).toFloat(),
                (sr?.optDouble("duckReleaseMs", 150.0) ?: 150.0).toFloat(),
                (sr?.optDouble("decayTime", 1.8) ?: 1.8).toFloat(),
                (sr?.optDouble("damping", 0.3) ?: 0.3).toFloat(),
                (sr?.optDouble("wetGainDb", -12.0) ?: -12.0).toFloat(),
                (sr?.optDouble("dryGainDb", 0.0) ?: 0.0).toFloat(),
            )
        }
    }

    /** Clears only style-owned DSP state; project reverb and intensity are independent. */
    fun clearStylePreset() {
        val commands = clearStyleCommands()
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetStyleDynamicEq(engineHandle, commands.dynamicEqEnabled,
                null, null, null, null, null, null, null, 0)
            AudioEngineBridge.nativeSetStyleUnmasking(
                engineHandle, commands.unmaskingMode,
                null, null, null, 0, null, null, null, null, null, null, null, 0,
            )
            AudioEngineBridge.nativeSetStyleSmartReverb(
                engineHandle, commands.smartReverbEnabled,
                500f, 6000f, 25f, -20f, 3f, 5f, 150f, 1.8f, 0.3f, -12f, 0f,
            )
            styleBypassControl.setBypass(commands.styleBypass)
        }
    }

    fun readSpectrumSamples(buffer: FloatArray): Int {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeReadSpectrumSamples(engineHandle, buffer)
        }
    }

    fun setSpectrumTrackIndex(trackIndex: Int) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetSpectrumTrackIndex(engineHandle, trackIndex)
        }
    }

    fun setAnalysisTrackIndex(trackIndex: Int) {
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetAnalysisTrackIndex(engineHandle, trackIndex)
        }
    }

    fun spectrumFrameStamp(): Long {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeGetSpectrumFrameStamp(engineHandle)
        }
    }

    fun spectrumFrameNumber(): Long {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeGetSpectrumFrameNumber(engineHandle)
        }
    }

    fun spectrumDropCount(): Long {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeGetSpectrumDropCount(engineHandle)
        }
    }

    fun resetSpectrumBuffer() {
        synchronized(engineLock) {
            AudioEngineBridge.nativeResetSpectrumBuffer(engineHandle)
        }
    }

    fun computeSpectrum(samples: FloatArray, sampleRate: Int): FloatArray? {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeComputeSpectrum(engineHandle, samples, sampleRate)
        }
    }

    /** Spec 014 diagnostics: [published blocks, computed spectra, reduction updates]. */
    fun analysisCounters(): List<Long> {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeGetAnalysisCounters(engineHandle)?.toList() ?: emptyList()
        }
    }

    fun styleDynamicReductions(): List<Float> {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeGetStyleDynamicReductions(engineHandle)?.toList() ?: emptyList()
        }
    }

    fun styleUnmaskReductions(): List<Float> {
        synchronized(engineLock) {
            return AudioEngineBridge.nativeGetStyleUnmaskReductions(engineHandle)?.toList() ?: emptyList()
        }
    }

    /** Reads one owner's dynamic-EQ frame; a slot replacement during the read invalidates it. */
    fun trackStyleDynamicReductions(trackIndex: Int): List<Float>? =
        synchronized(engineLock) {
            val generation = AudioEngineBridge.nativeGetTrackTelemetryGeneration(
                engineHandle, trackIndex,
            )
            val values = AudioEngineBridge.nativeGetTrackStyleDynamicReductions(
                engineHandle, trackIndex, generation,
            )?.toList() ?: return@synchronized null
            stableTrackReductionFrame(
                generation,
                values,
                AudioEngineBridge.nativeGetTrackTelemetryGeneration(engineHandle, trackIndex),
            )
        }

    /** The Keys display is sourced from the shared bus, not an individual Keys track. */
    fun keysBusUnmaskReductions(): List<Float> = synchronized(engineLock) {
        AudioEngineBridge.nativeGetStyleUnmaskChannelReductions(engineHandle)?.toList()
            ?: emptyList()
    }

    /** Pushes the master reverb parameters to the realtime engine (Spec 009). */
    fun updateMasterReverb(reverb: MasterReverbUi) {
        masterReverb = reverb
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetMasterReverbParams(
                engineHandle,
                reverb.enabled,
                reverb.roomSize,
                reverb.damping,
                reverb.width,
                reverb.returnGain,
            )
        }
    }

    /** Exact EQ magnitude curve in dB via `dsp::ChannelEq::magnitudeDbAt` (JNI). */
    fun sampleEqCurve(
        eq: ChannelEqUi,
        freqsHz: DoubleArray,
        sampleRateHz: Double = 48000.0,
    ): FloatArray = synchronized(engineLock) {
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
    }

    fun updateMasterGainDb(db: Float) {
        masterGainDb = db
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetMasterGain(engineHandle, dbToLinearGain(db))
        }
    }

    fun updateManualLatencyOffsetMs(offsetMs: Float) {
        manualOffsetMs = offsetMs
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetManualLatencyOffsetMs(engineHandle, offsetMs)
        }
        if (selectedDeviceId != 0) {
            latencyCalibrationStore.save(
                selectedDeviceId,
                LatencyCalibration(
                    deviceId = selectedDeviceId,
                    manualOffsetMs = offsetMs,
                    autoEnabled = autoLatencyEnabled,
                ),
            )
        }
    }

    fun updateAutoLatencyEnabled(enabled: Boolean) {
        autoLatencyEnabled = enabled
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetAutoLatencyEnabled(engineHandle, enabled)
        }
        if (selectedDeviceId != 0) {
            latencyCalibrationStore.save(
                selectedDeviceId,
                LatencyCalibration(
                    deviceId = selectedDeviceId,
                    manualOffsetMs = manualOffsetMs,
                    autoEnabled = enabled,
                ),
            )
        }
    }

    fun selectInputDevice(id: Int) {
        if (selectedDeviceId != 0 && selectedDeviceId != id) {
            latencyCalibrationStore.save(
                selectedDeviceId,
                LatencyCalibration(
                    deviceId = selectedDeviceId,
                    manualOffsetMs = manualOffsetMs,
                    autoEnabled = autoLatencyEnabled,
                ),
            )
        }
        selectedDeviceId = id
        autoSelectUsbInput = false
        loadLatencyCalibrationForDevice(id)
    }

    private fun loadLatencyCalibrationForDevice(deviceId: Int) {
        if (deviceId == 0) return
        val calibration = latencyCalibrationStore.load(deviceId) ?: return
        manualOffsetMs = calibration.manualOffsetMs
        autoLatencyEnabled = calibration.autoEnabled
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetManualLatencyOffsetMs(engineHandle, manualOffsetMs)
            AudioEngineBridge.nativeSetAutoLatencyEnabled(engineHandle, autoLatencyEnabled)
        }
    }

    /** Plays a reference sine tone (lock-free). */
    fun playReferenceTone(freqHz: Float, durationMs: Int = 450) {
        synchronized(engineLock) {
            AudioEngineBridge.nativePlayReferenceTone(engineHandle, freqHz, durationMs)
        }
    }

    /** Analyzes a clip's pitch on Dispatchers.IO. Returns packed result. */
    suspend fun analyzeClipPitch(
        wavPath: String,
        trimStartFrames: Long,
        lengthFrames: Long,
        algo: Int,
    ): FloatArray = withContext(Dispatchers.IO) {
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
    ): VoiceAnalysisUi? = withContext(Dispatchers.IO) {
        assertNotOnMainThread()
        val json = AudioEngineBridge.nativeAnalyzeVoice(wavPath, trimStartFrames, lengthFrames)
        VoiceAnalysisParser.parse(json)
    }

    fun computeClipStartFrame(engineFrameAtRecordStart: Long): Long {
        return synchronized(engineLock) {
            AudioEngineBridge.nativeComputeClipStartFrame(engineHandle, engineFrameAtRecordStart)
        }
    }

    /**
     * Renders the full mix to a temporary WAV on the IO dispatcher, then publishes it into
     * `Downloads/MyAndroidDAW/` through MediaStore (no storage permission on Android 10+).
     *
     * Every clip of the timeline is exported with its own trim (`trimStartFrames` and
     * `lengthFrames`), so the export matches exactly what the timeline plays.
     */
    suspend fun exportMix(
        tracks: List<TrackUi>,
        clips: List<ClipUi>,
        formatId: Int,
        masterLimiter: MasterLimiterUi,
        masterReverb: MasterReverbUi = MasterReverbUi(),
        exportRange: ExportRangeUi = ExportRangeUi(),
    ): WavExportResult = withContext(Dispatchers.IO) {
        val trackById = tracks.associateBy { it.id }
        val exportClips = clips.filter { clip ->
            val path = clip.wavPath
            if (path.isNullOrBlank()) {
                return@filter false
            }
            val file = File(path)
            file.isFile && file.length() > 44L
        }
        if (exportClips.isEmpty()) {
            return@withContext WavExportResult(
                ok = false,
                error = "Record at least one clip before exporting",
            )
        }

        val wavPaths = Array(exportClips.size) { exportClips[it].wavPath.orEmpty() }
        val startFrames = LongArray(exportClips.size) {
            exportClips[it].startFrame.coerceAtLeast(0L)
        }
        val trimStartFrames = LongArray(exportClips.size) {
            exportClips[it].trimStartFrames.coerceAtLeast(0L)
        }
        val lengthFrames = LongArray(exportClips.size) {
            exportClips[it].lengthFrames.coerceAtLeast(0L)
        }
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

        val fileName = "MyAndroidDAW_mix_${timestamp()}.wav"
        val temp = File(appContext.cacheDir, "export_${System.nanoTime()}.wav")
        // Spec 013.1: the custom bar range is converted with the timeline grid, so the
        // exported window matches exactly what the ruler shows. Auto passes 0/0 and
        // lets the native side derive the length from the audible clips.
        val (rangeStartFrame, rangeEndFrame) =
            exportRangeFrames(exportRange, bpm, timeSignature)
        try {
            val response = synchronized(engineLock) {
                AudioEngineBridge.nativeExportMixToWav(
                    engineHandle,
                    wavPaths,
                    startFrames,
                    trimStartFrames,
                    lengthFrames,
                    gains,
                    pans,
                    muted,
                    solo,
                    dbToLinearGain(masterGainDb),
                    temp.absolutePath,
                    formatId,
                    eqEnabled,
                    eqHpfEnabled,
                    eqHpfFreqHz,
                    eqLowGainDb,
                    eqMidGainDb,
                    eqMidFreqHz,
                    eqHighGainDb,
                    masterLimiter.enabled,
                    masterLimiter.ceilingDb,
                    masterLimiter.releaseMs,
                    reverbSends,
                    trackRoles,
                    IntArray(exportClips.size) { index ->
                        tracks.indexOfFirst { it.id == exportClips[index].trackId }
                    },
                    masterReverb.enabled,
                    masterReverb.roomSize,
                    masterReverb.damping,
                    masterReverb.width,
                    masterReverb.returnGain,
                    rangeStartFrame,
                    rangeEndFrame,
                    exportRange.auto,
                )
            }
            val parts = response.split("|", limit = 5)
            if (parts.firstOrNull() != "OK") {
                return@withContext WavExportResult(
                    ok = false,
                    error = parts.getOrElse(1) { response }.ifBlank { "Offline mixdown failed" },
                )
            }
            val framesWritten = parts.getOrNull(1)?.toLongOrNull() ?: 0L
            val peakLinear = parts.getOrNull(2)?.toFloatOrNull() ?: 0.0f
            val renderedPath = parts.getOrNull(3)?.takeIf { it.isNotBlank() }
                ?: temp.absolutePath
            val sampleRate = parts.getOrNull(4)?.toIntOrNull()?.takeIf { it > 0 } ?: 48_000
            val location = publishToDownloads(File(renderedPath), fileName)
            WavExportResult(
                ok = true,
                fileName = fileName,
                location = location,
                durationSeconds = framesWritten.toDouble() / sampleRate,
                peakLinear = peakLinear,
            )
        } catch (error: Exception) {
            WavExportResult(
                ok = false,
                error = error.message ?: "Export failed",
            )
        } finally {
            temp.delete()
        }
    }

    /** Releases the native engine on a background thread when the UI goes away. */
    fun release() {
        val handle = engineHandle
        Thread {
            synchronized(engineLock) {
                AudioEngineBridge.nativeStopRecording(handle)
                AudioEngineBridge.nativeStopTransport(handle)
                AudioEngineBridge.nativeDestroy(handle)
            }
        }.start()
    }

    private fun uniqueTakePath(trackId: Int): String {
        sessionDir.mkdirs()
        val stamp = System.currentTimeMillis()
        var candidate = File(sessionDir, "track_${trackId}_take_${stamp}.wav")
        var suffix = 1
        while (candidate.exists()) {
            candidate = File(sessionDir, "track_${trackId}_take_${stamp}_${suffix}.wav")
            suffix++
        }
        return candidate.absolutePath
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
        val stamp = System.currentTimeMillis()
        var candidate = File(sessionDir, "${base}_track${trackId}_import_${stamp}.wav")
        var suffix = 1
        while (candidate.exists()) {
            candidate = File(sessionDir, "${base}_track${trackId}_import_${stamp}_${suffix}.wav")
            suffix++
        }
        return candidate.absolutePath
    }

    /** DISPLAY_NAME of a SAF document, or null when the provider does not report it. */
    private fun queryDisplayName(uri: Uri): String? =
        appContext.contentResolver.query(uri, null, null, null, null)?.use { cursor ->
            val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            if (index >= 0 && cursor.moveToFirst()) cursor.getString(index) else null
        }

    private fun timestamp(): String =
        SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())

    private fun publishToDownloads(source: File, fileName: String): String {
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
        val uri = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
            ?: throw IOException("MediaStore rejected the export destination")
        try {
            resolver.openOutputStream(uri)?.use { output ->
                source.inputStream().use { input -> input.copyTo(output) }
            } ?: throw IOException("Could not open the MediaStore output stream")
            values.clear()
            values.put(MediaStore.MediaColumns.IS_PENDING, 0)
            resolver.update(uri, values, null, null)
        } catch (error: Exception) {
            resolver.delete(uri, null, null)
            throw error
        }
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
