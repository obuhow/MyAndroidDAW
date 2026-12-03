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
import androidx.compose.runtime.mutableIntStateOf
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
import com.daw.ui.studio.MAX_TRACKS
import com.daw.ui.studio.StudioSession
import com.daw.ui.studio.StudioTab
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.studio.UsbStatusUi
import com.daw.ui.studio.parseStreamTelemetry
import com.daw.ui.studio.slicePeaks
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import java.util.Locale
import kotlin.math.log10
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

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
    var exportInProgress by remember { mutableStateOf(false) }
    var exportResultText by remember { mutableStateOf<String?>(null) }
    var snapEnabled by remember { mutableStateOf(true) }
    var selectedClipId by remember { mutableStateOf<Int?>(null) }
    var nextClipId by remember { mutableIntStateOf(1) }
    var tracks by remember {
        mutableStateOf(listOf(TrackUi(id = 1, name = "Track 1", armed = true)))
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

    // Keep the live waveform on the armed track while recording, finalize the clip with
    // the exact WAV envelope when the take stops, and drop the clip of a failed take.
    LaunchedEffect(
        snapshot.recordingActive,
        snapshot.recordedFrames,
        session.pendingTake,
        session.activeTake,
        session.failedTake,
        session.liveRecordingPeaks,
        session.takeWaveformPeaks,
    ) {
        session.failedTake?.let { failed ->
            clips = clips.filterNot { it.wavPath == failed.wavPath }
            return@LaunchedEffect
        }
        val take = session.activeTake
            ?: (if (snapshot.recordingActive) session.pendingTake else null)
            ?: return@LaunchedEffect
        val peaks = session.takeWaveformPeaks.ifEmpty { session.liveRecordingPeaks }
        val length = when {
            snapshot.recordingActive -> snapshot.recordedFrames.coerceAtLeast(1L)
            take.lengthFrames > 0L -> take.lengthFrames
            else -> 1L
        }
        val existing = clips.firstOrNull { it.wavPath == take.wavPath }
        if (existing == null) {
            // A fresh take replaces the previous clip of the same track.
            clips = clips.filterNot { it.trackId == take.trackId } + ClipUi(
                id = nextClipId++,
                trackId = take.trackId,
                name = "Take · Track ${take.trackId}",
                startFrame = take.startFrame,
                lengthFrames = length,
                waveformPeaks = peaks,
                wavPath = take.wavPath,
            )
        } else {
            clips = clips.map { clip ->
                if (clip.wavPath == take.wavPath) {
                    clip.copy(
                        lengthFrames = length,
                        waveformPeaks = peaks.ifEmpty { clip.waveformPeaks },
                    )
                } else {
                    clip
                }
            }
        }
    }

    fun updateTrack(trackId: Int, transform: (TrackUi) -> TrackUi) {
        tracks = tracks.map { track -> if (track.id == trackId) transform(track) else track }
        tracks.firstOrNull { it.id == trackId }?.let { session.updateTrackMix(it) }
    }

    fun selectArmedTrack(trackId: Int) {
        val target = tracks.firstOrNull { it.id == trackId } ?: return
        val arm = !target.armed
        tracks = tracks.map { track ->
            track.copy(armed = arm && track.id == trackId)
        }
    }

    fun addTrack() {
        if (tracks.size >= MAX_TRACKS) {
            session.updateStatus("Track limit reached: $MAX_TRACKS tracks")
            return
        }
        val nextId = (tracks.maxOfOrNull { it.id } ?: 0) + 1
        tracks = tracks + TrackUi(id = nextId, name = "Track $nextId")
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

    val trackLevels = remember(snapshot.trackPeaks, tracks) {
        tracks.map { track ->
            track.copy(level = snapshot.trackPeaks.getOrElse(track.id - 1) { 0f })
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
                onPlay = {
                    scope.launch {
                        if (snapshot.transportActive) session.stopTransport()
                        session.syncTracks(tracks, clips)
                        session.startTransport()
                    }
                },
                onStop = { scope.launch { session.stopTransport() } },
                onRecord = {
                    scope.launch {
                        if (snapshot.recordingActive) {
                            val finished = session.stopRecording()
                            if (finished != null) {
                                val clip = clips.firstOrNull {
                                    it.wavPath == finished.wavPath
                                }?.copy(
                                    lengthFrames = finished.lengthFrames,
                                    waveformPeaks = session.takeWaveformPeaks,
                                ) ?: ClipUi(
                                    id = nextClipId++,
                                    trackId = finished.trackId,
                                    name = "Take · Track ${finished.trackId}",
                                    startFrame = finished.startFrame,
                                    lengthFrames = finished.lengthFrames,
                                    waveformPeaks = session.takeWaveformPeaks,
                                    wavPath = finished.wavPath,
                                )
                                clips = clips.filterNot {
                                    it.trackId == finished.trackId
                                } + clip
                                session.syncTrackClip(finished.trackId, clip)
                                selectedClipId = clip.id
                            }
                        } else {
                            // Radio Arm: exactly one target. If the user cleared every
                            // arm, fall back to the first track instead of refusing.
                            val target = tracks.firstOrNull { it.armed }
                                ?: tracks.firstOrNull()
                                ?: TrackUi(id = 1, name = "Track 1")
                            if (tracks.none { it.id == target.id }) {
                                tracks = tracks + target
                            }
                            tracks = tracks.map {
                                it.copy(armed = it.id == target.id)
                            }
                            selectedClipId = null
                            session.syncTracks(tracks, clips)
                            session.startRecording(
                                target.id,
                                target.input.toInputSource(),
                                snapshot.playheadFrames,
                            )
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
                                    id = nextClipId++,
                                    startFrame = playhead,
                                    lengthFrames = rightFrames,
                                    waveformPeaks = clip.waveformPeaks.slicePeaks(leftRatio, 1f),
                                    trimStartFrames = clip.trimStartFrames + leftFrames,
                                )
                                clips = clips.filterNot { it.id == clip.id } + left + right
                                selectedClipId = right.id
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
                                session.updateStatus("Clip deleted")
                            }
                        },
                        onSelectClip = { selectedClipId = it },
                        onAddTrack = { addTrack() },
                        onTrackInputChange = { trackId, input ->
                            updateTrack(trackId) { it.copy(input = input) }
                            if (trackId == tracks.firstOrNull { it.armed }?.id) {
                                session.selectedSource = input.toInputSource()
                            }
                        },
                        onToggleArm = { trackId -> selectArmedTrack(trackId) },
                        onToggleMute = { trackId ->
                            updateTrack(trackId) { it.copy(muted = !it.muted) }
                        },
                        onToggleSolo = { trackId ->
                            updateTrack(trackId) { it.copy(solo = !it.solo) }
                        },
                    )

                    StudioTab.MIXER -> MixerScreen(
                        tracks = trackLevels,
                        masterPeakLeft = snapshot.masterPeakLeft,
                        masterPeakRight = snapshot.masterPeakRight,
                        masterGainDb = session.masterGainDb,
                        onMasterGainChange = { session.updateMasterGainDb(it) },
                        onExportWav = {
                            exportResultText = null
                            exportDialogOpen = true
                        },
                        onTrackInputChange = { trackId, input ->
                            updateTrack(trackId) { it.copy(input = input) }
                            if (trackId == tracks.firstOrNull { it.armed }?.id) {
                                session.selectedSource = input.toInputSource()
                            }
                        },
                        onToggleArm = { trackId -> selectArmedTrack(trackId) },
                        onToggleMute = { trackId ->
                            updateTrack(trackId) { it.copy(muted = !it.muted) }
                        },
                        onToggleSolo = { trackId ->
                            updateTrack(trackId) { it.copy(solo = !it.solo) }
                        },
                        onTrackGainChange = { trackId, db ->
                            updateTrack(trackId) { it.copy(gainDb = db) }
                        },
                        onTrackPanChange = { trackId, pan ->
                            updateTrack(trackId) { it.copy(pan = pan) }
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
            onDismiss = {
                if (!exportInProgress) {
                    exportDialogOpen = false
                    exportResultText = null
                }
            },
            onExport = { format ->
                exportInProgress = true
                exportResultText = null
                scope.launch {
                    val result = session.exportMix(tracks, clips, format.nativeValue)
                    exportInProgress = false
                    exportResultText = if (result.ok) {
                        val peakDb = if (result.peakLinear > 0.00001f) {
                            20f * log10(result.peakLinear)
                        } else {
                            -60f
                        }
                        val warning = if (result.peakLinear > 1.0f) {
                            "\nWarning: the mix clips above 0 dBFS."
                        } else {
                            ""
                        }
                        buildString {
                            appendLine("Saved: ${result.location}")
                            append("Duration: ")
                            append(String.format(Locale.US, "%.2f s", result.durationSeconds))
                            appendLine()
                            append("Peak: ")
                            append(String.format(Locale.US, "%.2f dBFS", peakDb))
                            append(warning)
                        }
                    } else {
                        "Export failed:\n${result.error}"
                    }
                }
            },
            isExporting = exportInProgress,
            resultText = exportResultText,
        )
    }
}

private fun TrackInput.toInputSource(): InputSource = when (this) {
    TrackInput.IN_1 -> InputSource.MONO_IN_1
    TrackInput.IN_2 -> InputSource.MONO_IN_2
    TrackInput.STEREO -> InputSource.STEREO_IN_1_2
}
