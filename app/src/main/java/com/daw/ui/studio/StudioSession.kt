package com.daw.ui.studio

import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioManager
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.daw.audio.AudioEngineBridge
import com.daw.audio.CaptureProfile
import com.daw.audio.InputSource
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Owns the native audio engine and the studio session state.
 *
 * Every JNI call is serialised through [engineLock]; the control calls that open or close
 * Oboe streams run on [Dispatchers.IO] so the UI thread never blocks on the audio backend.
 * The realtime audio callback itself never calls into this layer.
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

    val takePath: String =
        File(appContext.getExternalFilesDir(null) ?: appContext.filesDir, "take_latest.wav")
            .absolutePath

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
                bpm = AudioEngineBridge.nativeGetBpm(engineHandle),
                metronomeEnabled = AudioEngineBridge.nativeIsMetronomeEnabled(engineHandle),
            )
        }
        snapshot = next
        bpm = next.bpm
        metronomeEnabled = next.metronomeEnabled
    }

    /** Play: starts the transport with the recorded take when there is one. */
    suspend fun startTransport() = withContext(Dispatchers.IO) {
        val hasTake = File(takePath).exists() && File(takePath).length() > 0L
        val started = synchronized(engineLock) {
            if (hasTake) {
                AudioEngineBridge.nativeStartPlayback(engineHandle, takePath)
            } else {
                AudioEngineBridge.nativeStartTransport(engineHandle)
            }
        }
        status = if (started) {
            if (hasTake) "Playing take_latest.wav with the metronome" else "Transport running (metronome only)"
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

    /** Record: opens the selected input with the selected preset and writes the take WAV. */
    suspend fun startRecording(): Boolean = withContext(Dispatchers.IO) {
        val started = synchronized(engineLock) {
            AudioEngineBridge.nativeStartRecording(
                engineHandle,
                takePath,
                selectedSource.nativeValue,
                selectedDeviceId,
                selectedProfile.nativeValue,
                allowDuplicatedCapture,
            )
        }
        status = if (started) {
            "Recording to take_latest.wav" +
                if (allowDuplicatedCapture) " (diagnostic duplicate override)" else ""
        } else {
            synchronized(engineLock) {
                AudioEngineBridge.nativeGetRecordingError(engineHandle)
            }.ifBlank { "Could not open the selected input; reconnect and retry" }
        }
        started
    }

    suspend fun stopRecording() = withContext(Dispatchers.IO) {
        val error = synchronized(engineLock) {
            AudioEngineBridge.nativeStopRecording(engineHandle)
            AudioEngineBridge.nativeGetRecordingError(engineHandle)
        }
        status = if (error.isBlank()) {
            "Recording saved: take_latest.wav"
        } else {
            error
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

    fun updateMasterGainDb(db: Float) {
        masterGainDb = db
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetMasterGainDb(engineHandle, db)
        }
    }

    fun updateManualLatencyOffsetMs(offsetMs: Float) {
        manualOffsetMs = offsetMs
        synchronized(engineLock) {
            AudioEngineBridge.nativeSetManualLatencyOffsetMs(engineHandle, offsetMs)
        }
    }

    /** Releases the native engine on a background thread when the UI goes away. */
    fun release() {
        val handle = engineHandle
        Thread {
            synchronized(engineLock) {
                AudioEngineBridge.nativeStopRecording(handle)
                AudioEngineBridge.nativeStopPlayback(handle)
                AudioEngineBridge.nativeDestroy(handle)
            }
        }.start()
    }
}
