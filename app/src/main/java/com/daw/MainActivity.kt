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
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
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
import com.daw.BuildConfig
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

@OptIn(ExperimentalLayoutApi::class)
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
    var selectedProfile by remember { mutableIntStateOf(CaptureProfile.VOICE_RECOGNITION.ordinal) }
    var availableInputs by remember { mutableStateOf(emptyList<AudioDeviceInfo>()) }
    var selectedDeviceId by remember { mutableIntStateOf(0) }
    var autoSelectUsbInput by remember { mutableStateOf(true) }
    var rawPeakLeft by remember { mutableFloatStateOf(0f) }
    var rawPeakRight by remember { mutableFloatStateOf(0f) }
    var routedPeak by remember { mutableFloatStateOf(0f) }
    var channelDifference by remember { mutableFloatStateOf(0f) }
    var channelDuplicationDetected by remember { mutableStateOf(false) }
    var streamDiagnostics by remember { mutableStateOf("Input stream not opened") }
    var latencyMs by remember { mutableFloatStateOf(0f) }
    var manualOffsetMs by remember { mutableFloatStateOf(0f) }
    var captureOverruns by remember { mutableLongStateOf(0L) }
    var playbackUnderruns by remember { mutableLongStateOf(0L) }
    var recording by remember { mutableStateOf(false) }
    var allowDuplicatedCapture by remember { mutableStateOf(false) }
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
                autoSelectUsbInput = true
                if (recording) {
                    status = "Input disconnected; recording stopped. Reconnect and press Record to reopen the stream."
                }
            }
            if (selectedDeviceId == 0 && autoSelectUsbInput) {
                selectedDeviceId = devices.firstOrNull {
                    it.type == AudioDeviceInfo.TYPE_USB_DEVICE ||
                        it.type == AudioDeviceInfo.TYPE_USB_HEADSET
                }?.id ?: 0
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
                        rawPeakLeft = AudioEngineBridge.nativeGetRawInputPeakLeft(engineHandle.longValue),
                        rawPeakRight = AudioEngineBridge.nativeGetRawInputPeakRight(engineHandle.longValue),
                        routedPeak = AudioEngineBridge.nativeGetRoutedPeak(engineHandle.longValue),
                        channelDifference = AudioEngineBridge.nativeGetChannelDifference(engineHandle.longValue),
                        channelDuplicationDetected =
                            AudioEngineBridge.nativeIsChannelDuplicationDetected(engineHandle.longValue),
                        streamDiagnostics = AudioEngineBridge.nativeGetInputStreamDiagnostics(engineHandle.longValue),
                        recordingError = AudioEngineBridge.nativeGetRecordingError(engineHandle.longValue),
                        latencyMs = AudioEngineBridge.nativeGetEstimatedLatencyMs(engineHandle.longValue),
                        captureOverruns = AudioEngineBridge.nativeGetCaptureOverrunCount(engineHandle.longValue),
                        playbackUnderruns = AudioEngineBridge.nativeGetPlaybackUnderrunCount(engineHandle.longValue),
                        recordingActive = AudioEngineBridge.nativeIsRecordingActive(engineHandle.longValue),
                        playbackActive = AudioEngineBridge.nativeIsPlaybackActive(engineHandle.longValue),
                    )
                }
            }
            rawPeakLeft = telemetry.rawPeakLeft.coerceIn(0f, 1f)
            rawPeakRight = telemetry.rawPeakRight.coerceIn(0f, 1f)
            routedPeak = telemetry.routedPeak.coerceIn(0f, 1f)
            channelDifference = telemetry.channelDifference.coerceIn(0f, 1f)
            channelDuplicationDetected = telemetry.channelDuplicationDetected
            streamDiagnostics = telemetry.streamDiagnostics
            latencyMs = telemetry.latencyMs.toFloat()
            captureOverruns = telemetry.captureOverruns
            playbackUnderruns = telemetry.playbackUnderruns
            if (recording && !telemetry.recordingActive && !busy) {
                recording = false
                status = telemetry.recordingError.ifBlank {
                    "Recording stopped by an audio error. Reconnect the interface and press Record to reopen the stream."
                }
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
                modifier = Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 12.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                Text("Android DAW · Audio Core Test · Build ${BuildConfig.BUILD_GIT_SHA}", style = MaterialTheme.typography.titleMedium)
                if (!hasPermission) {
                    TextButton(onClick = { permissionLauncher.launch(Manifest.permission.RECORD_AUDIO) }) {
                        Text("Grant microphone permission")
                    }
                }

                Text(
                    "Input device · " +
                        if (selectedDeviceId == 0) "System default" else "ID $selectedDeviceId",
                    style = MaterialTheme.typography.titleSmall,
                )
                val deviceLabels = availableInputs.map { device ->
                    val channels = device.channelCounts.takeIf { it.isNotEmpty() }
                        ?.joinToString(",") { "$it" }.orEmpty()
                    "${device.productName} #${device.id}${if (channels.isNotEmpty()) " ($channels ch)" else ""}"
                }
                val deviceItems = listOf("System default") + deviceLabels
                RadioGrid(
                    items = deviceItems,
                    selectedIndex = availableInputs.indexOfFirst { it.id == selectedDeviceId }
                        .let { if (it >= 0) it + 1 else 0 },
                    onSelected = { idx ->
                        selectedDeviceId = if (idx == 0) 0 else availableInputs[idx - 1].id
                        autoSelectUsbInput = false
                    },
                )

                Text("Capture profile · Recording source", style = MaterialTheme.typography.titleSmall)
                RadioGrid(
                    items = CaptureProfile.entries.map { it.label },
                    selectedIndex = selectedProfile,
                    onSelected = { selectedProfile = it },
                )
                RadioGrid(
                    items = InputSource.entries.map { it.label },
                    selectedIndex = selectedSource,
                    onSelected = { selectedSource = it },
                )
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Checkbox(
                        checked = allowDuplicatedCapture,
                        onCheckedChange = { allowDuplicatedCapture = it },
                        enabled = !recording && !busy,
                    )
                    Text(
                        "Record anyway (diagnostic): save duplicated L/R take",
                        modifier = Modifier.weight(1f),
                        style = MaterialTheme.typography.bodySmall,
                    )
                }

                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Button(
                        enabled = hasPermission && !recording && !busy,
                        onClick = {
                            val source = InputSource.entries[selectedSource]
                            val deviceId = selectedDeviceId
                            busy = true
                            scope.launch {
                                val result = withContext(Dispatchers.IO) {
                                    synchronized(engineControlLock) {
                                        val started = AudioEngineBridge.nativeStartRecording(
                                            engineHandle.longValue,
                                            takePath,
                                            source.nativeValue,
                                            deviceId,
                                            CaptureProfile.entries[selectedProfile].nativeValue,
                                            allowDuplicatedCapture,
                                        )
                                        RecordingStartResult(
                                            started = started,
                                            error = if (started) "" else
                                                AudioEngineBridge.nativeGetRecordingError(engineHandle.longValue),
                                            diagnostics = AudioEngineBridge.nativeGetInputStreamDiagnostics(
                                                engineHandle.longValue,
                                            ),
                                        )
                                    }
                                }
                                recording = result.started
                                streamDiagnostics = result.diagnostics
                                status = if (result.started) {
                                    "Recording to $takePath" +
                                        if (allowDuplicatedCapture) {
                                            " (diagnostic duplicate override enabled)"
                                        } else {
                                            ""
                                        }
                                } else {
                                    result.error.ifBlank {
                                        "Could not open the selected input; reconnect and retry"
                                    }
                                }
                                busy = false
                            }
                        },
                    ) { Text("Record") }
                    Button(
                        enabled = recording && !busy,
                        onClick = {
                            busy = true
                            scope.launch {
                                val error = withContext(Dispatchers.IO) {
                                    synchronized(engineControlLock) {
                                        AudioEngineBridge.nativeStopRecording(engineHandle.longValue)
                                        AudioEngineBridge.nativeGetRecordingError(engineHandle.longValue)
                                    }
                                }
                                recording = false
                                status = if (error.isBlank()) {
                                    "Recording saved: $takePath" +
                                        if (allowDuplicatedCapture) {
                                            " (diagnostic duplicate override)"
                                        } else {
                                            ""
                                        }
                                } else {
                                    error
                                }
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

                Text(
                    "Raw L ${"%.3f".format(rawPeakLeft)} · Raw R ${"%.3f".format(rawPeakRight)} · " +
                        "Routed ${"%.3f".format(routedPeak)} · " +
                        "L/R independence ${"%.2f".format(channelDifference)} · " +
                        "self-test ${
                            "%.2f".format(AudioEngineBridge.nativeGetDetectorSelfTest())
                        } (exp. 0.88)",
                    style = MaterialTheme.typography.bodySmall,
                )
                Text(
                    "Feed DIFFERENT tones to In 1/In 2: real stereo gives ≈1.0 even with both active.",
                    style = MaterialTheme.typography.bodySmall,
                )
                if (channelDuplicationDetected) {
                    Text(
                        "WARNING: HAL duplicates mono into L/R — Mono In 1/2 isolation is unavailable. " +
                            if (allowDuplicatedCapture) {
                                "Diagnostic override is ON: the duplicated take will be saved and is " +
                                    "not channel-isolated."
                            } else {
                                "Recording is blocked and the invalid take is discarded."
                            },
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
                Text(streamDiagnostics, style = MaterialTheme.typography.bodySmall)
                Text(
                    "Capture overruns $captureOverruns · Playback underruns $playbackUnderruns · " +
                        "Latency ${"%.2f".format(latencyMs)} ms · Offset ${"%.1f".format(manualOffsetMs)} ms",
                    style = MaterialTheme.typography.bodySmall,
                )
                Slider(
                    value = manualOffsetMs,
                    onValueChange = { value ->
                        manualOffsetMs = value
                        AudioEngineBridge.nativeSetManualLatencyOffsetMs(engineHandle.longValue, value)
                    },
                    valueRange = -50f..100f,
                )
                Text("−50 ms  ·  0 ms  ·  +100 ms", style = MaterialTheme.typography.bodySmall)
                Text("Status: $status", style = MaterialTheme.typography.bodySmall)
                SelectionContainer {
                    Text(
                        "$takePath · v${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE}) · " +
                            "${BuildConfig.BUILD_TIME_UTC} · ${BuildConfig.BUILD_GIT_SHA}",
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
            }
        }
    }
}

@Composable
private fun RadioGrid(
    items: List<String>,
    selectedIndex: Int,
    onSelected: (Int) -> Unit,
) {
    Column(verticalArrangement = Arrangement.spacedBy(0.dp)) {
        items.withIndex().chunked(2).forEach { pair ->
            Row(modifier = Modifier.fillMaxWidth()) {
                pair.forEach { (index, label) ->
                    Row(
                        modifier = Modifier.weight(1f),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        RadioButton(
                            selected = selectedIndex == index,
                            onClick = { onSelected(index) },
                        )
                        Text(label, style = MaterialTheme.typography.bodySmall, maxLines = 2)
                    }
                }
                if (pair.size == 1) Spacer(Modifier.weight(1f))
            }
        }
    }
}

enum class CaptureProfile(val nativeValue: Int, val label: String) {
    NATIVE_PCM(0, "P0 · Native PCM"),
    NATIVE_PCM_FAST(1, "P1 · Native PCM+Fast"),
    OPENSL_ES(2, "P2 · OpenSL ES"),
    LEGACY(3, "P3 · Legacy A/B"),
    UNPROCESSED(4, "P4 · Unprocessed"),
    CAMCORDER(5, "P5 · Camcorder"),
    VOICE_RECOGNITION(6, "P6 · VoiceRecognition"),
    VOICE_PERFORMANCE(7, "P7 · VoicePerformance"),
}

private data class EngineTelemetry(
    val rawPeakLeft: Float,
    val rawPeakRight: Float,
    val routedPeak: Float,
    val channelDifference: Float,
    val channelDuplicationDetected: Boolean,
    val streamDiagnostics: String,
    val recordingError: String,
    val latencyMs: Double,
    val captureOverruns: Long,
    val playbackUnderruns: Long,
    val recordingActive: Boolean,
    val playbackActive: Boolean,
)

private data class RecordingStartResult(
    val started: Boolean,
    val error: String,
    val diagnostics: String,
)
