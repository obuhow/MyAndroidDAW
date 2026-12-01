package com.daw

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioDeviceCallback
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import com.daw.audio.AudioEngineBridge
import com.daw.audio.InputSource
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent { AudioHarness() }
    }
}

@androidx.compose.runtime.Composable
private fun AudioHarness() {
    val context = LocalContext.current
    val audioManager = remember {
        context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    }
    val scope = rememberCoroutineScope()
    val engineControlLock = remember { Any() }
    val engineHandle = remember { mutableLongStateOf(AudioEngineBridge.nativeCreate()) }
    val takePath = remember {
        File(context.getExternalFilesDir(null) ?: context.filesDir, "take_latest.wav").absolutePath
    }
    var hasPermission by remember {
        mutableStateOf(
            ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) ==
                PackageManager.PERMISSION_GRANTED,
        )
    }
    var selectedSource by remember { mutableIntStateOf(InputSource.MONO_IN_1.ordinal) }
    var availableInputs by remember { mutableStateOf(emptyList<AudioDeviceInfo>()) }
    var selectedDeviceId by remember { mutableIntStateOf(0) }
    var peak by remember { mutableFloatStateOf(0f) }
    var latencyMs by remember { mutableFloatStateOf(0f) }
    var manualOffsetMs by remember { mutableFloatStateOf(0f) }
    var captureOverruns by remember { mutableLongStateOf(0L) }
    var playbackUnderruns by remember { mutableLongStateOf(0L) }
    var recording by remember { mutableStateOf(false) }
    var playing by remember { mutableStateOf(false) }
    var busy by remember { mutableStateOf(false) }
    var status by remember { mutableStateOf("Ready") }

    val permissionLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) { granted ->
        hasPermission = granted
        status = if (granted) "Microphone permission granted" else "Microphone permission denied"
    }

    LaunchedEffect(Unit) {
        if (!hasPermission) permissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
    }

    DisposableEffect(engineHandle.longValue) {
        val handle = engineHandle.longValue
        onDispose {
            Thread {
                synchronized(engineControlLock) {
                    AudioEngineBridge.nativeStopRecording(handle)
                    AudioEngineBridge.nativeStopPlayback(handle)
                    AudioEngineBridge.nativeDestroy(handle)
                }
            }.start()
        }
    }

    DisposableEffect(audioManager) {
        fun refreshInputs() {
            val devices = audioManager.getDevices(AudioManager.GET_DEVICES_INPUTS).toList()
            availableInputs = devices
            if (selectedDeviceId != 0 && devices.none { it.id == selectedDeviceId }) {
                selectedDeviceId = 0
                if (recording) {
                    status = "Input disconnected; recording stopped. Reconnect and press Record to reopen the stream."
                }
            }
        }
        val callback = object : AudioDeviceCallback() {
            override fun onAudioDevicesAdded(addedDevices: Array<out AudioDeviceInfo>) = refreshInputs()
            override fun onAudioDevicesRemoved(removedDevices: Array<out AudioDeviceInfo>) = refreshInputs()
        }
        audioManager.registerAudioDeviceCallback(callback, null)
        refreshInputs()
        onDispose { audioManager.unregisterAudioDeviceCallback(callback) }
    }

    LaunchedEffect(engineHandle.longValue) {
        while (true) {
            val telemetry = withContext(Dispatchers.IO) {
                synchronized(engineControlLock) {
                    EngineTelemetry(
                        peak = AudioEngineBridge.nativeGetInputPeak(engineHandle.longValue),
                        latencyMs = AudioEngineBridge.nativeGetEstimatedLatencyMs(engineHandle.longValue),
                        captureOverruns = AudioEngineBridge.nativeGetCaptureOverrunCount(engineHandle.longValue),
                        playbackUnderruns = AudioEngineBridge.nativeGetPlaybackUnderrunCount(engineHandle.longValue),
                        recordingActive = AudioEngineBridge.nativeIsRecordingActive(engineHandle.longValue),
                        playbackActive = AudioEngineBridge.nativeIsPlaybackActive(engineHandle.longValue),
                    )
                }
            }
            peak = telemetry.peak.coerceIn(0f, 1f)
            latencyMs = telemetry.latencyMs.toFloat()
            captureOverruns = telemetry.captureOverruns
            playbackUnderruns = telemetry.playbackUnderruns
            if (recording && !telemetry.recordingActive && !busy) {
                recording = false
                status = "Recording stopped by an audio error. Reconnect the interface and press Record to reopen the stream."
            }
            if (playing && !telemetry.playbackActive && !busy) {
                playing = false
                status = "Playback stopped by an audio error"
            }
            delay(33)
        }
    }

    MaterialTheme {
        Surface(modifier = Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
            Column(
                modifier = Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text("Android DAW · Audio Core Test", style = MaterialTheme.typography.headlineSmall)
                Text(if (hasPermission) "Microphone permission: granted" else "Microphone permission: required")
                if (!hasPermission) {
                    TextButton(onClick = { permissionLauncher.launch(Manifest.permission.RECORD_AUDIO) }) {
                        Text("Grant microphone permission")
                    }
                }

                Text("Input device", style = MaterialTheme.typography.titleMedium)
                Row(verticalAlignment = Alignment.CenterVertically) {
                    RadioButton(selected = selectedDeviceId == 0, onClick = { selectedDeviceId = 0 })
                    Text("System default")
                }
                availableInputs.forEach { device ->
                    val channels = device.channelCounts.takeIf { it.isNotEmpty() }
                        ?.joinToString(separator = ", ") { "$it ch" }.orEmpty()
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        RadioButton(
                            selected = selectedDeviceId == device.id,
                            onClick = { selectedDeviceId = device.id },
                        )
                        Text("${device.productName} · ID ${device.id}${if (channels.isNotEmpty()) " · $channels" else ""}")
                    }
                }

                Text("Recording source", style = MaterialTheme.typography.titleMedium)
                InputSource.entries.forEachIndexed { index, source ->
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        RadioButton(
                            selected = selectedSource == index,
                            onClick = { selectedSource = index },
                        )
                        Text(source.label)
                    }
                }

                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    Button(
                        enabled = hasPermission && !recording && !busy,
                        onClick = {
                            val source = InputSource.entries[selectedSource]
                            val deviceId = selectedDeviceId
                            busy = true
                            scope.launch {
                                val started = withContext(Dispatchers.IO) {
                                    synchronized(engineControlLock) {
                                        AudioEngineBridge.nativeSetInputDeviceId(
                                            engineHandle.longValue, deviceId,
                                        )
                                        AudioEngineBridge.nativeStartRecording(
                                            engineHandle.longValue, takePath, source.nativeValue,
                                        )
                                    }
                                }
                                recording = started
                                status = if (started) "Recording to $takePath" else "Could not open the selected input; reconnect and retry"
                                busy = false
                            }
                        },
                    ) { Text("Record") }
                    Button(
                        enabled = recording && !busy,
                        onClick = {
                            busy = true
                            scope.launch {
                                withContext(Dispatchers.IO) {
                                    synchronized(engineControlLock) {
                                        AudioEngineBridge.nativeStopRecording(engineHandle.longValue)
                                    }
                                }
                                recording = false
                                status = "Recording saved: $takePath"
                                busy = false
                            }
                        },
                    ) { Text("Stop recording") }
                    Spacer(Modifier.width(4.dp))
                    Button(
                        enabled = !playing && !busy,
                        onClick = {
                            busy = true
                            scope.launch {
                                val started = withContext(Dispatchers.IO) {
                                    synchronized(engineControlLock) {
                                        AudioEngineBridge.nativeStartPlayback(engineHandle.longValue, takePath)
                                    }
                                }
                                playing = started
                                status = if (started) "Playing take_latest.wav" else "Could not start playback; record a WAV first"
                                busy = false
                            }
                        },
                    ) { Text("Play") }
                    Button(
                        enabled = playing && !busy,
                        onClick = {
                            busy = true
                            scope.launch {
                                withContext(Dispatchers.IO) {
                                    synchronized(engineControlLock) {
                                        AudioEngineBridge.nativeStopPlayback(engineHandle.longValue)
                                    }
                                }
                                playing = false
                                status = "Playback stopped"
                                busy = false
                            }
                        },
                    ) { Text("Stop playback") }
                }

                Text("Input peak: ${"%.3f".format(peak)}")
                Text("Capture overruns: $captureOverruns · Playback underruns: $playbackUnderruns")
                Text("Estimated Latency: ${"%.2f".format(latencyMs)} ms")
                Text("Manual latency offset: ${"%.1f".format(manualOffsetMs)} ms")
                Slider(
                    value = manualOffsetMs,
                    onValueChange = { value ->
                        manualOffsetMs = value
                        AudioEngineBridge.nativeSetManualLatencyOffsetMs(engineHandle.longValue, value)
                    },
                    valueRange = -50f..100f,
                )
                Text("−50 ms  ·  0 ms  ·  +100 ms")
                Text("Status: $status", style = MaterialTheme.typography.bodyMedium)
                Text("Take file: $takePath", style = MaterialTheme.typography.bodySmall)
                Spacer(Modifier.height(8.dp))
            }
        }
    }
}

private data class EngineTelemetry(
    val peak: Float,
    val latencyMs: Double,
    val captureOverruns: Long,
    val playbackUnderruns: Long,
    val recordingActive: Boolean,
    val playbackActive: Boolean,
)
