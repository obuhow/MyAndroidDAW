package com.daw.ui.studio

import android.content.ContentValues
import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.os.Environment
import android.provider.MediaStore
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.daw.audio.AudioEngineBridge
import com.daw.audio.CaptureProfile
import com.daw.audio.InputSource
import java.io.File
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.Dispatchers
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

    var manualOffsetMs by mutableFloatStateOf(0f)
        private set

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
            )
        }
        snapshot = next
        bpm = next.bpm
        metronomeEnabled = next.metronomeEnabled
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
    suspend fun syncTracks(tracks: List<TrackUi>, clips: List<ClipUi>) =
        withContext(Dispatchers.IO) {
            synchronized(engineLock) {
                tracks.forEach { track ->
                    val clip = clips.firstOrNull { it.trackId == track.id }
                    AudioEngineBridge.nativeSetTrackClip(
                        engineHandle,
                        track.id - 1,
                        clip?.wavPath,
                        clip?.startFrame ?: 0L,
                        clip?.trimStartFrames ?: 0L,
                        clip?.lengthFrames ?: 0L,
                    )
                    AudioEngineBridge.nativeSetTrackMixParams(
                        engineHandle,
                        track.id - 1,
                        dbToLinearGain(track.gainDb),
                        track.pan,
                        track.muted,
                        track.solo,
                    )
                }
                for (index in tracks.size until MAX_TRACKS) {
                    AudioEngineBridge.nativeSetTrackClip(
                        engineHandle,
                        index,
                        null,
                        0L,
                        0L,
                        0L,
                    )
                }
            }
        }

    /** Loads or clears one track clip after a take has been recorded. */
    suspend fun syncTrackClip(trackId: Int, clip: ClipUi?): Boolean =
        withContext(Dispatchers.IO) {
            synchronized(engineLock) {
                AudioEngineBridge.nativeSetTrackClip(
                    engineHandle,
                    trackId - 1,
                    clip?.wavPath,
                    clip?.startFrame ?: 0L,
                    clip?.trimStartFrames ?: 0L,
                    clip?.lengthFrames ?: 0L,
                )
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
        }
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
    }

    /**
     * Renders the full mix to a temporary WAV on the IO dispatcher, then publishes it into
     * `Downloads/MyAndroidDAW/` through MediaStore (no storage permission on Android 10+).
     */
    suspend fun exportMix(
        tracks: List<TrackUi>,
        clips: List<ClipUi>,
        formatId: Int,
    ): WavExportResult = withContext(Dispatchers.IO) {
        val exportTracks = tracks.mapNotNull { track ->
            val clip = clips.firstOrNull { it.trackId == track.id && !it.wavPath.isNullOrBlank() }
                ?: return@mapNotNull null
            val path = clip.wavPath ?: return@mapNotNull null
            val file = File(path)
            if (!file.isFile || file.length() <= 44L) return@mapNotNull null
            track to clip
        }
        if (exportTracks.isEmpty()) {
            return@withContext WavExportResult(
                ok = false,
                error = "Record at least one clip before exporting",
            )
        }

        val wavPaths = Array(exportTracks.size) { exportTracks[it].second.wavPath.orEmpty() }
        val startFrames = LongArray(exportTracks.size) {
            exportTracks[it].second.startFrame.coerceAtLeast(0L)
        }
        val gains = FloatArray(exportTracks.size) {
            dbToLinearGain(exportTracks[it].first.gainDb)
        }
        val pans = FloatArray(exportTracks.size) { exportTracks[it].first.pan }
        val muted = BooleanArray(exportTracks.size) { exportTracks[it].first.muted }
        val solo = BooleanArray(exportTracks.size) { exportTracks[it].first.solo }

        val fileName = "MyAndroidDAW_mix_${timestamp()}.wav"
        val temp = File(appContext.cacheDir, "export_${System.nanoTime()}.wav")
        try {
            val response = synchronized(engineLock) {
                AudioEngineBridge.nativeExportMixToWav(
                    engineHandle,
                    wavPaths,
                    startFrames,
                    gains,
                    pans,
                    muted,
                    solo,
                    dbToLinearGain(masterGainDb),
                    temp.absolutePath,
                    formatId,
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
