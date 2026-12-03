package com.daw.ui

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioDeviceCallback
import android.media.AudioDeviceInfo
import android.media.AudioManager
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import com.daw.BuildConfig
import com.daw.audio.InputSource
import com.daw.ui.components.BpmDialog
import com.daw.ui.components.DiagnosticsSheet
import com.daw.ui.components.ExportWavDialog
import com.daw.ui.components.TopTransportBar
import com.daw.ui.components.WavExportFormat
import com.daw.ui.screens.MixerScreen
import com.daw.ui.screens.TimelineScreen
import com.daw.ui.studio.ClipUi
import com.daw.ui.studio.StudioSession
import com.daw.ui.studio.StudioTab
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.studio.UsbStatusUi
import com.daw.ui.studio.parseStreamTelemetry
import com.daw.ui.studio.slicePeaks
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** Id of the clip that holds the recorded take. */
private const val TakeClipId = 1

/**
 * Studio shell of the app: the Top Transport Bar, the Timeline / Mixer screens and the
 * Audio & USB Diagnostics sheet (docs/UI_DESIGN.md).
 */
@Composable
fun StudioApp() {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val session = remember { StudioSession(context) }
    val snapshot = session.snapshot

    var selectedTab by remember { mutableStateOf(StudioTab.TIMELINE) }
    var diagnosticsOpen by remember { mutableStateOf(false) }
    var bpmDialogOpen by remember { mutableStateOf(false) }
    var exportDialogOpen by remember { mutableStateOf(false) }
    var snapEnabled by remember { mutableStateOf(true) }
    var selectedClipId by remember { mutableStateOf<Int?>(null) }
    var takeEdited by remember { mutableStateOf(false) }
    var tracks by remember {
        mutableStateOf(listOf(TrackUi(id = 1, name = "Track 1")))
    }
    var clips by remember { mutableStateOf(emptyList<ClipUi>()) }

    var hasPermission by remember {
        mutableStateOf(
            ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) ==
                PackageManager.PERMISSION_GRANTED,
        )
    }
    val permissionLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.RequestPermission(),
    ) { granted ->
        hasPermission = granted
        session.updateStatus(
            if (granted) "Microphone permission granted" else "Microphone permission denied",
        )
    }

    LaunchedEffect(Unit) {
        if (!hasPermission) {
            permissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
        }
    }

    DisposableEffect(Unit) {
        onDispose { session.release() }
    }

    val audioManager = remember {
        context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    }

    DisposableEffect(audioManager) {
        val callback = object : AudioDeviceCallback() {
            override fun onAudioDevicesAdded(addedDevices: Array<out AudioDeviceInfo>) {
                session.refreshDevices(audioManager)
            }

            override fun onAudioDevicesRemoved(removedDevices: Array<out AudioDeviceInfo>) {
                session.refreshDevices(audioManager)
            }
        }
        audioManager.registerAudioDeviceCallback(callback, null)
        session.refreshDevices(audioManager)
        onDispose { audioManager.unregisterAudioDeviceCallback(callback) }
    }

    // Telemetry polling at ~30 Hz, always outside the audio callback.
    LaunchedEffect(session) {
        while (true) {
            session.poll()
            delay(33)
        }
    }

    // The recorded take becomes a clip on Track 1: the live envelope while the capture
    // runs, the exact bins of the WAV file once the take is finished.
    LaunchedEffect(snapshot.recordingActive, snapshot.recordedFrames) {
        if (snapshot.recordingActive) {
            if (clips.none { it.id == TakeClipId }) {
                clips = listOf(
                    ClipUi(
                        id = TakeClipId,
                        trackId = 1,
                        name = "Take 1",
                        startFrame = 0,
                        lengthFrames = snapshot.recordedFrames.coerceAtLeast(1L),
                    ),
                )
            }
        } else if (snapshot.recordedFrames > 0L) {
            // The take is final: the clip covers the whole recording. A take that was
            // split or deleted by the user is never overwritten.
            if (!takeEdited) {
                clips = clips.map { clip ->
                    if (clip.id == TakeClipId) {
                        clip.copy(lengthFrames = snapshot.recordedFrames)
                    } else {
                        clip
                    }
                }
            }
        } else {
            clips = clips.filterNot { it.id == TakeClipId }
        }
    }

    // The waveform envelope of the take: the polled routed peak while recording, the exact
    // peak bins read from the WAV file after the capture.
    LaunchedEffect(
        session.liveRecordingPeaks,
        session.takeWaveformPeaks,
        snapshot.recordedFrames,
        takeEdited,
    ) {
        if (takeEdited) return@LaunchedEffect
        val peaks = session.takeWaveformPeaks.ifEmpty { session.liveRecordingPeaks }
        if (peaks.isEmpty()) return@LaunchedEffect
        clips = clips.map { clip ->
            if (clip.id == TakeClipId) {
                clip.copy(
                    waveformPeaks = peaks,
                    lengthFrames = if (snapshot.recordingActive) {
                        snapshot.recordedFrames.coerceAtLeast(1L)
                    } else {
                        clip.lengthFrames
                    },
                )
            } else {
                clip
            }
        }
    }

    val usbStatus = remember(snapshot, session.availableInputs, session.selectedDeviceId) {
        val telemetry = parseStreamTelemetry(snapshot.streamDiagnostics)
        val device = session.availableInputs.firstOrNull { it.id == session.selectedDeviceId }
        UsbStatusUi(
            connected = snapshot.hasOpenStream,
            deviceName = device?.productName?.toString()
                ?: if (snapshot.hasOpenStream) "Input" else "No input",
            sampleRate = telemetry["SampleRate"]?.toIntOrNull() ?: 0,
            latencyMs = snapshot.latencyMs.toFloat(),
        )
    }

    val trackLevels = remember(snapshot, tracks) {
        tracks.map { track ->
            if (track.id == 1) track.copy(level = snapshot.routedPeak) else track
        }
    }

    Surface(
        modifier = Modifier.fillMaxSize(),
        color = StudioColors.Canvas,
    ) {
        // The window draws edge to edge: the safe drawing insets keep the transport bar
        // below the status bar and the status line above the gesture navigation bar.
        Column(
            modifier = Modifier
                .fillMaxSize()
                .windowInsetsPadding(WindowInsets.safeDrawing),
        ) {
            TopTransportBar(
                usbStatus = usbStatus,
                transportActive = snapshot.transportActive,
                recordingActive = snapshot.recordingActive,
                recordEnabled = hasPermission,
                bpm = session.bpm,
                metronomeEnabled = session.metronomeEnabled,
                position = snapshot.barBeatTick,
                selectedTab = selectedTab,
                onRewind = { scope.launch { session.rewindTransport() } },
                onPlay = { scope.launch { session.startTransport() } },
                onStop = { scope.launch { session.stopTransport() } },
                onRecord = {
                    scope.launch {
                        if (snapshot.recordingActive) {
                            session.stopRecording()
                        } else {
                            // A new take replaces the previous one.
                            takeEdited = false
                            selectedClipId = null
                            clips = emptyList()
                            session.startRecording()
                        }
                    }
                },
                onBpmClick = { bpmDialogOpen = true },
                onMetronomeToggle = { session.updateMetronomeEnabled(it) },
                onTabSelected = { selectedTab = it },
                onUsbStatusClick = { diagnosticsOpen = true },
            )

            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth(),
            ) {
                when (selectedTab) {
                    StudioTab.TIMELINE -> TimelineScreen(
                        tracks = trackLevels,
                        clips = clips,
                        selectedClipId = selectedClipId,
                        playheadFrames = snapshot.playheadFrames,
                        bpm = session.bpm,
                        sampleRate = usbStatus.sampleRate,
                        timeSignature = session.timeSignature,
                        snapEnabled = snapEnabled,
                        onToggleSnap = { snapEnabled = !snapEnabled },
                        onSplit = {
                            val clip = clips.firstOrNull { it.id == selectedClipId }
                            val playhead = snapshot.playheadFrames
                            if (clip == null) {
                                session.updateStatus("Select a clip before splitting")
                            } else if (playhead <= clip.startFrame ||
                                playhead >= clip.startFrame + clip.lengthFrames
                            ) {
                                session.updateStatus(
                                    "Split needs the playhead inside the selected clip",
                                )
                            } else {
                                val totalFrames = clip.lengthFrames
                                val leftFrames = playhead - clip.startFrame
                                val rightFrames = totalFrames - leftFrames
                                val leftRatio = leftFrames.toFloat() / totalFrames.toFloat()
                                // Both halves keep the peaks of their own part of the take.
                                val left = clip.copy(
                                    lengthFrames = leftFrames,
                                    waveformPeaks = clip.waveformPeaks.slicePeaks(0f, leftRatio),
                                )
                                val right = clip.copy(
                                    id = clip.id + 1,
                                    startFrame = playhead,
                                    lengthFrames = rightFrames,
                                    waveformPeaks = clip.waveformPeaks.slicePeaks(leftRatio, 1f),
                                )
                                clips = clips.filterNot { it.id == clip.id } + left + right
                                selectedClipId = right.id
                                if (clip.id == TakeClipId) takeEdited = true
                                session.updateStatus("Clip split at ${snapshot.barBeatTick.format()}")
                            }
                        },
                        onDelete = {
                            val clip = clips.firstOrNull { it.id == selectedClipId }
                            if (clip == null) {
                                session.updateStatus("Select a clip before deleting")
                            } else {
                                clips = clips.filterNot { it.id == clip.id }
                                selectedClipId = null
                                if (clip.id == TakeClipId) takeEdited = true
                                session.updateStatus("Clip deleted")
                            }
                        },
                        onSelectClip = { selectedClipId = it },
                        onAddTrack = {
                            val nextId = (tracks.maxOfOrNull { it.id } ?: 0) + 1
                            tracks = tracks + TrackUi(id = nextId, name = "Track $nextId")
                        },
                        onTrackInputChange = { trackId, input ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(input = input) else track
                            }
                            if (trackId == 1) {
                                session.selectedSource = input.toInputSource()
                            }
                        },
                        onToggleArm = { trackId ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(armed = !track.armed) else track
                            }
                        },
                        onToggleMute = { trackId ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(muted = !track.muted) else track
                            }
                        },
                        onToggleSolo = { trackId ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(solo = !track.solo) else track
                            }
                        },
                    )

                    StudioTab.MIXER -> MixerScreen(
                        tracks = trackLevels,
                        masterPeakLeft = snapshot.masterPeakLeft,
                        masterPeakRight = snapshot.masterPeakRight,
                        masterGainDb = session.masterGainDb,
                        onMasterGainChange = { session.updateMasterGainDb(it) },
                        onExportWav = { exportDialogOpen = true },
                        onTrackInputChange = { trackId, input ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(input = input) else track
                            }
                            if (trackId == 1) {
                                session.selectedSource = input.toInputSource()
                            }
                        },
                        onToggleArm = { trackId ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(armed = !track.armed) else track
                            }
                        },
                        onToggleMute = { trackId ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(muted = !track.muted) else track
                            }
                        },
                        onToggleSolo = { trackId ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(solo = !track.solo) else track
                            }
                        },
                        onTrackGainChange = { trackId, db ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(gainDb = db) else track
                            }
                        },
                        onTrackPanChange = { trackId, pan ->
                            tracks = tracks.map { track ->
                                if (track.id == trackId) track.copy(pan = pan) else track
                            }
                        },
                    )
                }
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(24.dp)
                    .background(StudioColors.Surface)
                    .padding(horizontal = 10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    text = session.status,
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                    modifier = Modifier.weight(1f),
                )
                Text(
                    text = "v${BuildConfig.VERSION_NAME} · ${BuildConfig.BUILD_GIT_SHA}",
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                    modifier = Modifier.testTag("build_info"),
                )
            }
        }
    }

    if (diagnosticsOpen) {
        DiagnosticsSheet(
            snapshot = snapshot,
            devices = buildList {
                add("System default")
                session.availableInputs.forEach { device ->
                    val channels = device.channelCounts.takeIf { it.isNotEmpty() }
                        ?.joinToString(",") { "$it" }.orEmpty()
                    add(
                        "${device.productName} #${device.id}" +
                            if (channels.isNotEmpty()) " ($channels ch)" else "",
                    )
                }
            },
            selectedDeviceIndex = session.availableInputs
                .indexOfFirst { it.id == session.selectedDeviceId }
                .let { if (it >= 0) it + 1 else 0 },
            onSelectDevice = { index ->
                session.selectedDeviceId = if (index == 0) {
                    0
                } else {
                    session.availableInputs[index - 1].id
                }
                session.autoSelectUsbInput = false
            },
            selectedProfile = session.selectedProfile,
            onSelectProfile = { session.selectedProfile = it },
            selectedSource = session.selectedSource,
            onSelectSource = { session.selectedSource = it },
            allowDuplicatedCapture = session.allowDuplicatedCapture,
            onAllowDuplicatedCaptureChange = { session.allowDuplicatedCapture = it },
            manualOffsetMs = session.manualOffsetMs,
            onManualOffsetChange = { session.updateManualLatencyOffsetMs(it) },
            onDismiss = { diagnosticsOpen = false },
        )
    }

    if (bpmDialogOpen) {
        BpmDialog(
            bpm = session.bpm,
            timeSignature = session.timeSignature,
            onBpmChange = { session.updateBpm(it) },
            onTimeSignatureChange = { numerator, denominator ->
                session.updateTimeSignature(numerator, denominator)
            },
            onDismiss = { bpmDialogOpen = false },
        )
    }

    if (exportDialogOpen) {
        ExportWavDialog(
            onDismiss = { exportDialogOpen = false },
            onExport = { format ->
                exportDialogOpen = false
                session.updateStatus(
                    "Export requested: ${format.label}. The offline mixdown renderer is " +
                        "scheduled for the next iteration.",
                )
            },
        )
    }
}

private fun TrackInput.toInputSource(): InputSource = when (this) {
    TrackInput.IN_1 -> InputSource.MONO_IN_1
    TrackInput.IN_2 -> InputSource.MONO_IN_2
    TrackInput.STEREO -> InputSource.STEREO_IN_1_2
}
