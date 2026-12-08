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
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.material3.Surface
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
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
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.daw.BuildConfig
import com.daw.audio.InputSource
import com.daw.ui.components.BpmDialog
import com.daw.ui.components.PitchAnalysisLoader
import com.daw.ui.components.PitchAnalysisState
import com.daw.ui.components.PitchClipRequest
import com.daw.ui.components.ChannelEqSheet
import com.daw.ui.components.DiagnosticsSheet
import com.daw.ui.components.ExportWavDialog
import com.daw.ui.components.JumpToPositionDialog
import com.daw.ui.components.MasterLimiterDialog
import com.daw.ui.components.MasterReverbDialog
import com.daw.ui.components.NumericInputDialog
import com.daw.ui.components.PitchRollSheet
import com.daw.ui.components.ProjectsDialog
import com.daw.ui.components.TopTransportBar
import com.daw.ui.components.WavExportFormat
import com.daw.ui.screens.MixerScreen
import com.daw.ui.screens.TimelineScreen
import com.daw.ui.studio.BarBeatTickUi
import com.daw.ui.studio.BringFrameIntoViewRequest
import com.daw.ui.studio.ChannelEqUi
import com.daw.ui.studio.ClipTrackMoveStatus
import com.daw.ui.studio.ClipUi
import com.daw.ui.studio.EQ_CURVE_FREQS_HZ
import com.daw.ui.studio.MAX_CLIPS_PER_TRACK
import com.daw.ui.studio.evaluateClipTrackMove
import com.daw.ui.studio.MAX_TRACKS
import com.daw.ui.studio.MasterLimiterUi
import com.daw.ui.studio.MasterReverbUi
import com.daw.ui.studio.ProjectSnapshot
import com.daw.ui.studio.ProjectStore
import com.daw.ui.studio.ProjectSummary
import com.daw.ui.studio.EngineState
import com.daw.ui.studio.StudioSession
import com.daw.ui.studio.StudioTab
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.studio.UndoRedoManager
import com.daw.ui.studio.UsbStatusUi
import com.daw.ui.studio.parseStreamTelemetry
import com.daw.ui.studio.restoreProjectStyle
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import java.io.File
import java.util.Locale
import kotlin.math.log10
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Autosave request of the studio shell. */
private data class ProjectSaveRequest(
    val projectId: String,
    val name: String,
    val snapshot: ProjectSnapshot,
)

/** Built-in author style presets (Spec 014). */
private val STYLE_PRESET_FILES = listOf(
    "intimate_vocal",
    "wide_ambient",
    "dry_punchy",
    "vintage_warmth",
)

/**
 * Studio shell of the app: the Top Transport Bar, the Timeline / Mixer screens and the
 * Audio & USB Diagnostics sheet (docs/UI_DESIGN.md).
 *
 * Spec 006 adds the timeline editing (Move, Trim, Split, pinch to zoom), the undo
 * history and the JSON project files to the shell.
 */
@Composable
fun StudioApp() {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val session = remember { StudioSession(context) }
    val engineState by session.engineState.collectAsState()
    DisposableEffect(session) {
        onDispose { session.release() }
    }
    LaunchedEffect(session) { session.initialize() }
    val startupMessage = when (val state = engineState) {
        EngineState.Initializing -> "Initializing audio engine…"
        is EngineState.Error -> state.message
        EngineState.Closed -> "Audio session closed"
        EngineState.Ready -> null
    }
    if (startupMessage != null) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
            Text(startupMessage)
        }
        return
    }
    val snapshot = session.snapshot
    val projectStore = remember { ProjectStore(context) }
    val undoRedo = remember { UndoRedoManager<ProjectSnapshot>(UndoRedoManager.DEFAULT_MAX_STEPS) }

    var selectedTab by remember { mutableStateOf(StudioTab.TIMELINE) }
    var diagnosticsOpen by remember { mutableStateOf(false) }
    var bpmDialogOpen by remember { mutableStateOf(false) }
    var numericDialog by remember { mutableStateOf<NumericDialogSpec?>(null) }
    var jumpDialogOpen by remember { mutableStateOf(false) }
    var bringIntoViewRequest by remember { mutableStateOf<BringFrameIntoViewRequest?>(null) }
    var exportDialogOpen by remember { mutableStateOf(false) }
    var exportInProgress by remember { mutableStateOf(false) }
    var exportResultText by remember { mutableStateOf<String?>(null) }
    var snapEnabled by remember { mutableStateOf(true) }
    var selectedClipId by remember { mutableStateOf<Int?>(null) }
    var zoomDpPerBeat by remember { mutableFloatStateOf(24f) }
    var tracks by remember {
        mutableStateOf(listOf(TrackUi(id = 1, name = "Track 1", armed = true)))
    }
    var clips by remember { mutableStateOf(emptyList<ClipUi>()) }
    // Bumped after every history change, so the Undo / Redo buttons follow the stack.
    var historyState by remember { mutableIntStateOf(0) }
    val canUndo = remember(historyState) { undoRedo.canUndo }
    val canRedo = remember(historyState) { undoRedo.canRedo }
    var projectId by remember { mutableStateOf(projectStore.newProjectId()) }
    var projectName by remember { mutableStateOf("Untitled") }
    var projectsDialogOpen by remember { mutableStateOf(false) }
    var projectList by remember { mutableStateOf(emptyList<ProjectSummary>()) }
    var pendingTempoSnapshot by remember { mutableStateOf<ProjectSnapshot?>(null) }
    val saveRequests = remember { Channel<ProjectSaveRequest>(Channel.CONFLATED) }

    // Spec 008: FX panels. The EQ sheet is bound to one track id, the limiter dialog is
    // a plain boolean; both read their live parameters from the session / track state.
    var eqSheetTrackId by remember { mutableStateOf<Int?>(null) }
    var limiterDialogOpen by remember { mutableStateOf(false) }
    // Spec 009: the master reverb dialog.
    var reverbDialogOpen by remember { mutableStateOf(false) }
    var styleDialogOpen by remember { mutableStateOf(false) }
    var appliedStylePresetName by remember { mutableStateOf<String?>(null) }
    var appliedStylePreset by remember { mutableStateOf<com.daw.ui.studio.StylePreset?>(null) }
    // Spec 014: the measured vocal analysis (formants + problem zones). It is produced
    // by the native analyser on Dispatchers.IO and stored with the project.
    var voiceAnalysis by remember { mutableStateOf<com.daw.ui.studio.VoiceAnalysisUi?>(null) }
    var voiceAnalysisBusy by remember { mutableStateOf(false) }
    var voiceAnalysisError by remember { mutableStateOf<String?>(null) }
    var pitchSheetOpen by remember { mutableStateOf(false) }
    var pitchAlgo by remember { mutableStateOf(1) } // 1=MPM,0=YIN
    // Spec 013 (M2): the loader owns the whole analysis lifecycle — one run per
    // open, successful results cached, explicit cancel on close. It is a plain
    // object outside Compose state, so recomposition of the dialog can no longer
    // dispose a freshly launched job (the first-open "нет данных" defect, M1).
    val pitchLoader = remember {
        PitchAnalysisLoader(analyzer = { request, algo ->
            session.analyzeClipPitch(
                request.wavPath,
                request.trimStartFrames,
                request.lengthFrames,
                algo,
            )
        })
    }
    val pitchState by pitchLoader.state.collectAsState()
    val pitchError = (pitchState as? PitchAnalysisState.Error)?.message

    // The autosave writer: the requests are processed one by one on the IO dispatcher.
    LaunchedEffect(saveRequests) {
        for (request in saveRequests) {
            withContext(Dispatchers.IO) {
                projectStore.save(request.projectId, request.name, request.snapshot)
                projectStore.setLastProjectId(request.projectId)
            }
        }
    }

    val nextClipId = (clips.maxOfOrNull { it.id } ?: 0) + 1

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
        while (session.isReady) {
            session.poll()
            delay(33)
        }
    }

    // --- Project helpers ---------------------------------------------------------------

    /** Immutable snapshot of the whole project (undo history and JSON files). */
    fun currentSnapshot(): ProjectSnapshot = ProjectSnapshot(
        tracks = tracks,
        clips = clips,
        bpm = session.bpm,
        timeSignature = session.timeSignature,
        masterGainDb = session.masterGainDb,
        // Spec 008: the limiter participates in Undo / Redo and in the JSON save.
        masterLimiter = session.masterLimiter,
        // Spec 009: the reverb participates in Undo / Redo and in the JSON save.
        masterReverb = session.masterReverb,
        // Spec 014: the style preset is restored from its name on project open.
        stylePresetName = appliedStylePresetName,
        styleIntensity = session.styleIntensity,
        // Spec 014: the measured vocal analysis travels with the project.
        voiceAnalysis = voiceAnalysis,
    )

    /** Loads a built-in style preset by display name; does asset I/O. */
    fun loadStylePreset(name: String): com.daw.ui.studio.StylePreset? {
        STYLE_PRESET_FILES.forEach { file ->
            val json = runCatching {
                context.assets.open("presets/style/$file.json")
                    .bufferedReader().use { it.readText() }
            }.getOrNull() ?: return@forEach
            val parsed = com.daw.ui.studio.StylePresetParser.parse(json).preset
                ?: return@forEach
            if (parsed.presetName == name) return parsed
        }
        return null
    }

    /** Restores a saved style preset (Spec 014), or clears style-only DSP state. */
    fun restoreStylePreset(name: String?, intensity: Float = session.styleIntensity): Boolean {
        val restored = restoreProjectStyle(
            name, intensity, ::loadStylePreset, session::applyStylePreset, session::updateStyleIntensity,
        ) {
            appliedStylePresetName = it?.presetName
            appliedStylePreset = it
        }
        if (!restored) session.updateStatus("The project style could not be restored")
        return restored
    }

    /** Records the state before an action, so the action can be undone. */
    fun pushUndoStep() {
        undoRedo.push(currentSnapshot())
        historyState += 1
    }

    /** Writes the project to its JSON file (background dispatcher). */
    fun persistProject() {
        // The request channel is conflated: only the newest snapshot is written, and the
        // writes happen one after another, so a slow save can never overwrite a newer
        // state with an older one.
        saveRequests.trySend(
            ProjectSaveRequest(projectId, projectName, currentSnapshot()),
        )
    }

    /**
     * Spec 014: analyses the vocal clip and stores the measured formants.
     *
     * The analysis runs on Dispatchers.IO (the native analyser reads the WAV and
     * computes the LTAS); the UI only shows its state.
     */
    fun analyzeVoice() {
        val vocalTrack = tracks.firstOrNull { it.role == com.daw.ui.studio.TrackRole.VOCAL }
        val clip = clips.firstOrNull {
            it.trackId == vocalTrack?.id && !it.wavPath.isNullOrBlank()
        }
        if (vocalTrack == null || clip == null || clip.wavPath.isNullOrBlank()) {
            voiceAnalysisError = "Нет вокальной дорожки с записью"
            return
        }
        voiceAnalysisBusy = true
        voiceAnalysisError = null
        scope.launch {
            val result = session.analyzeVoice(
                clip.wavPath,
                clip.trimStartFrames,
                clip.lengthFrames,
            )
            voiceAnalysisBusy = false
            if (result == null) {
                voiceAnalysisError = "Голос не проанализирован: нет формант"
            } else {
                voiceAnalysis = result.copy(clipId = clip.id.toString())
                persistProject()
            }
        }
    }

    // --- Spec 013.1: WAV import through SAF ----------------------------------------------

    var importInProgress by remember { mutableStateOf(false) }
    val importWavLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        importInProgress = true
        scope.launch {
            // Target track: the armed one, otherwise the first track (the same rule
            // as recording). A full lane refuses the import before any file work.
            val target = tracks.firstOrNull { it.armed }
                ?: tracks.firstOrNull()
                ?: TrackUi(id = 1, name = "Track 1")
            if (tracks.none { it.id == target.id }) {
                tracks = tracks + target
            }
            if (clips.count { it.trackId == target.id } >= MAX_CLIPS_PER_TRACK) {
                session.updateStatus(
                    "Дорожка ${target.id} заполнена: $MAX_CLIPS_PER_TRACK клипов",
                )
                importInProgress = false
                return@launch
            }
            val imported = session.importWav(uri, target.id, snapshot.playheadFrames)
            importInProgress = false
            if (imported != null) {
                pushUndoStep()
                val clip = ClipUi(
                    id = nextClipId,
                    trackId = target.id,
                    name = File(imported.dstPath).nameWithoutExtension,
                    startFrame = snapshot.playheadFrames.coerceAtLeast(0L),
                    lengthFrames = imported.frames,
                    totalFrames = imported.frames,
                    waveformPeaks = imported.waveformPeaks,
                    wavPath = imported.dstPath,
                )
                val updated = clips + clip
                clips = updated
                selectedClipId = clip.id
                session.syncTrackClips(target.id, updated.filter { it.trackId == target.id })
                persistProject()
            }
        }
    }

    /** Applies a snapshot from the undo history to the UI and to the engine. */
    fun applySnapshot(state: ProjectSnapshot): Boolean {
        if (!restoreStylePreset(state.stylePresetName, state.styleIntensity)) return false
        tracks = state.tracks
        clips = state.clips
        session.updateBpm(state.bpm)
        session.updateTimeSignature(
            state.timeSignature.numerator,
            state.timeSignature.denominator,
        )
        session.updateMasterGainDb(state.masterGainDb)
        // Spec 008: the limiter is resynchronised immediately; every track EQ follows
        // through syncTracks() below (it pushes gain/pan/mute/solo and the EQ).
        session.updateMasterLimiter(state.masterLimiter)
        // Spec 009: the reverb is resynchronised as well.
        session.updateMasterReverb(state.masterReverb)
        // ... and the measured vocal analysis.
        voiceAnalysis = state.voiceAnalysis
        scope.launch { session.syncTracks(state.tracks, state.clips) }
        return true
    }

    fun undo() {
        undoRedo.undo(currentSnapshot(), ::applySnapshot) ?: return
        historyState += 1
        persistProject()
        session.updateStatus("Undo")
    }

    fun redo() {
        undoRedo.redo(currentSnapshot(), ::applySnapshot) ?: return
        historyState += 1
        persistProject()
        session.updateStatus("Redo")
    }

    /** Refreshes the list of the saved projects. */
    fun refreshProjectList() {
        scope.launch(Dispatchers.IO) {
            projectList = projectStore.list()
        }
    }

    /** Opens a saved project and restores its clips into the engine. */
    fun openProject(id: String) {
        scope.launch {
            val file = withContext(Dispatchers.IO) { projectStore.load(id) }
            if (file == null) {
                session.updateStatus("The project file could not be read")
                return@launch
            }
            if (!session.validateTimelineRates(file.snapshot.clips)) return@launch
            if (!restoreStylePreset(file.snapshot.stylePresetName, file.snapshot.styleIntensity)) {
                return@launch
            }
            projectId = file.projectId
            projectName = file.name
            tracks = file.snapshot.tracks.ifEmpty {
                listOf(TrackUi(id = 1, name = "Track 1", armed = true))
            }
            clips = file.snapshot.clips
            undoRedo.clear()
            historyState += 1
            selectedClipId = null
            session.updateBpm(file.snapshot.bpm)
            session.updateTimeSignature(
                file.snapshot.timeSignature.numerator,
                file.snapshot.timeSignature.denominator,
            )
            session.updateMasterGainDb(file.snapshot.masterGainDb)
            // Spec 008: restore the saved FX state (limiter immediately, every track EQ
            // through syncTracks below).
            session.updateMasterLimiter(file.snapshot.masterLimiter)
            // Spec 009: restore the saved master reverb as well.
            session.updateMasterReverb(file.snapshot.masterReverb)
            // Spec 014: restore the measured vocal analysis.
            voiceAnalysis = file.snapshot.voiceAnalysis
            // The waveform envelopes are recalculated on the IO dispatcher.
            val peaks = withContext(Dispatchers.IO) {
                file.snapshot.clips.associate { clip -> clip.id to session.loadClipPeaks(clip) }
            }
            clips = clips.map { clip -> clip.copy(waveformPeaks = peaks[clip.id].orEmpty()) }
            session.syncTracks(tracks, clips, replaceProject = true)
            projectStore.setLastProjectId(projectId)
            session.updateStatus("Project opened: ${file.name}")
            projectsDialogOpen = false
        }
    }

    // Cold start: the last active project is restored automatically.
    LaunchedEffect(Unit) {
        val lastId = projectStore.lastProjectId()
        if (lastId.isNullOrBlank()) return@LaunchedEffect
        openProject(lastId)
    }

    // The current project is saved when the app goes to the background.
    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_STOP || event == Lifecycle.Event.ON_PAUSE) {
                persistProject()
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    // Keep the live waveform on the armed track while recording, finalize the clip with
    // the exact WAV envelope when the take stops, and drop the clip of a failed take.
    // The update addresses the live clip by its wavPath: the other clips of the track
    // (earlier takes) are never touched.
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
            // A failed take drops only its own clip; the other clips of the track stay.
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
        // The live clip is addressed by its wavPath: the update touches only the clip
        // of the running take, the other clips of the track keep their geometry and
        // waves.
        val existing = clips.firstOrNull { it.wavPath == take.wavPath }
        clips = if (existing == null) {
            // A new take is appended to the track: the previously recorded clips of the
            // same track are preserved (multi-take overdub on one lane).
            clips + ClipUi(
                id = nextClipId,
                trackId = take.trackId,
                name = "Take · Track ${take.trackId}",
                startFrame = take.startFrame,
                lengthFrames = length,
                totalFrames = length,
                waveformPeaks = peaks,
                wavPath = take.wavPath,
            )
        } else {
            clips.map { clip ->
                if (clip.wavPath == take.wavPath) {
                    clip.copy(
                        startFrame = if (snapshot.recordingActive) take.startFrame else clip.startFrame,
                        lengthFrames = length,
                        totalFrames = length,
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

    // --- Spec 008: channel EQ / master limiter edits ---------------------------------

    /** Live EQ change of one track (drag): pushes to the engine instantly, no undo step. */
    fun updateTrackEq(trackId: Int, eq: ChannelEqUi) {
        tracks = tracks.map { track -> if (track.id == trackId) track.copy(eq = eq) else track }
        session.updateTrackEq(trackId, eq)
    }

    /** Committed EQ change (toggle / reset / double tap reset): one undo step at once. */
    fun commitTrackEq(trackId: Int, eq: ChannelEqUi) {
        pushUndoStep()
        updateTrackEq(trackId, eq)
        persistProject()
    }

    /** Committed limiter change (toggle / reset): one undo step at once. */
    fun commitMasterLimiter(limiter: MasterLimiterUi) {
        pushUndoStep()
        session.updateMasterLimiter(limiter)
        persistProject()
    }

    // --- Spec 009: master reverb edits --------------------------------------------------

    /** Live reverb change (drag): pushes to the engine instantly, no undo step. */
    fun updateMasterReverb(reverb: MasterReverbUi) {
        session.updateMasterReverb(reverb)
    }

    /** Committed reverb change (toggle / preset / reset): one undo step at once. */
    fun commitMasterReverb(reverb: MasterReverbUi) {
        pushUndoStep()
        session.updateMasterReverb(reverb)
        persistProject()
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
        pushUndoStep()
        val nextId = (tracks.maxOfOrNull { it.id } ?: 0) + 1
        tracks = tracks + TrackUi(id = nextId, name = "Track $nextId")
        persistProject()
    }

    /** Live Move / Trim of a clip: one undo step for the whole gesture. */
    fun applyClipGeometry(
        clipId: Int,
        startFrame: Long,
        trimStartFrames: Long,
        lengthFrames: Long,
    ) {
        val current = clips.firstOrNull { it.id == clipId } ?: return
        if (current.startFrame == startFrame &&
            current.trimStartFrames == trimStartFrames &&
            current.lengthFrames == lengthFrames
        ) {
            return
        }
        pushUndoStep()
        val updated = current.copy(
            startFrame = startFrame,
            trimStartFrames = trimStartFrames,
            lengthFrames = lengthFrames,
        )
        clips = clips.map { if (it.id == clipId) updated else it }
        scope.launch {
            session.updateTrackClipGeometry(updated.trackId, updated)
        }
        persistProject()
    }

    /**
     * Spec 013.1 (D1–D5): moves a clip onto another track — one undo step on release,
     * the geometry/wavPath/pitch data stay attached to the clip. A full target lane
     * (D3, 16 clips) and the lane that is currently recording refuse the move; a drop
     * back onto the source lane does nothing (no undo step).
     */
    fun moveClipToTrack(
        clipId: Int,
        targetTrackId: Int,
        startFrame: Long,
        trimStartFrames: Long,
        lengthFrames: Long,
    ) {
        val clip = clips.firstOrNull { it.id == clipId } ?: return
        val recordingTrackId = if (snapshot.recordingActive) session.pendingTake?.trackId else null
        when (evaluateClipTrackMove(clips, clipId, targetTrackId, recordingTrackId)) {
            ClipTrackMoveStatus.OK -> Unit
            ClipTrackMoveStatus.SAME_TRACK, ClipTrackMoveStatus.NOT_FOUND -> return
            ClipTrackMoveStatus.TARGET_FULL -> {
                session.updateStatus(
                    "Дорожка $targetTrackId заполнена: $MAX_CLIPS_PER_TRACK клипов",
                )
                return
            }
            ClipTrackMoveStatus.RECORDING_TARGET -> {
                session.updateStatus("Дорожка $targetTrackId сейчас записывается")
                return
            }
        }
        pushUndoStep()
        val moved = clip.copy(
            trackId = targetTrackId,
            startFrame = startFrame.coerceAtLeast(0L),
            trimStartFrames = trimStartFrames.coerceAtLeast(0L),
            lengthFrames = lengthFrames,
        )
        val sourceTrackClips = clips.filter { it.trackId == clip.trackId && it.id != clipId }
        val targetTrackClips = clips.filter { it.trackId == targetTrackId } + moved
        clips = clips.map { if (it.id == clipId) moved else it }
        selectedClipId = clipId
        // D7: both affected lanes resync with the engine outside the audio callback.
        scope.launch {
            session.syncTrackClips(clip.trackId, sourceTrackClips)
            session.syncTrackClips(targetTrackId, targetTrackClips)
        }
        persistProject()
        session.updateStatus("Клип перенесён на дорожку $targetTrackId")
    }

    /** Splits the selected clip at the playhead. */
    fun splitSelectedClip() {
        val clip = clips.firstOrNull { it.id == selectedClipId }
        val playhead = snapshot.playheadFrames
        if (clip == null) {
            session.updateStatus("Select a clip before splitting")
            return
        }
        if (playhead <= clip.startFrame || playhead >= clip.startFrame + clip.lengthFrames) {
            session.updateStatus("Split needs the playhead inside the selected clip")
            return
        }
        pushUndoStep()
        val leftFrames = playhead - clip.startFrame
        val rightFrames = clip.lengthFrames - leftFrames
        val left = clip.copy(lengthFrames = leftFrames)
        val right = clip.copy(
            id = nextClipId,
            startFrame = playhead,
            lengthFrames = rightFrames,
            trimStartFrames = clip.trimStartFrames + leftFrames,
        )
        val index = clips.indexOfFirst { it.id == clip.id }
        val updated = clips.toMutableList()
        updated[index] = left
        updated.add(index + 1, right)
        clips = updated
        selectedClipId = right.id
        scope.launch {
            session.syncTrackClips(clip.trackId, clips.filter { it.trackId == clip.trackId })
        }
        persistProject()
        session.updateStatus("Clip split at ${snapshot.barBeatTick.format()}")
    }

    /** Deletes the selected clip. */
    fun deleteSelectedClip() {
        val clip = clips.firstOrNull { it.id == selectedClipId }
        if (clip == null) {
            session.updateStatus("Select a clip before deleting")
            return
        }
        pushUndoStep()
        clips = clips.filterNot { it.id == clip.id }
        selectedClipId = null
        scope.launch {
            session.syncTrackClips(clip.trackId, clips.filter { it.trackId == clip.trackId })
        }
        persistProject()
        session.updateStatus("Clip deleted")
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
                        if (!session.syncTracks(tracks, clips)) return@launch
                        if (snapshot.transportActive) session.stopTransport()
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
                                    startFrame = finished.startFrame,
                                    lengthFrames = finished.lengthFrames,
                                    totalFrames = finished.lengthFrames,
                                    waveformPeaks = session.takeWaveformPeaks,
                                ) ?: ClipUi(
                                    id = nextClipId,
                                    trackId = finished.trackId,
                                    name = "Take · Track ${finished.trackId}",
                                    startFrame = finished.startFrame,
                                    lengthFrames = finished.lengthFrames,
                                    totalFrames = finished.lengthFrames,
                                    waveformPeaks = session.takeWaveformPeaks,
                                    wavPath = finished.wavPath,
                                )
                                // The new take is finalized: the undo step pushed at
                                // record start already covers the whole take (Undo
                                // removes exactly this clip, Redo restores it), and the
                                // save persists every clip with its own wavPath.
                                clips = clips + clip
                                session.syncTrackClips(
                                    finished.trackId,
                                    clips.filter { it.trackId == finished.trackId },
                                )
                                selectedClipId = clip.id
                                persistProject()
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
                            // Clip limit: a new take appends a clip, so recording must
                            // not start when the lane already holds the maximum.
                            val trackClipCount = clips.count { it.trackId == target.id }
                            if (trackClipCount >= MAX_CLIPS_PER_TRACK) {
                                session.updateStatus(
                                    "Track ${target.id} is full: $MAX_CLIPS_PER_TRACK clips" +
                                        " — delete a clip before recording again",
                                )
                                return@launch
                            }
                            selectedClipId = null
                            pushUndoStep()
                            if (!session.syncTracks(tracks, clips)) return@launch
                            session.startRecording(
                                target.id,
                                target.input.toInputSource(),
                            )
                        }
                    }
                },
                onBpmClick = {
                    // A tap opens the full Tempo dialog (Tap Tempo + time signature).
                    pendingTempoSnapshot = currentSnapshot()
                    bpmDialogOpen = true
                },
                onBpmLongClick = {
                    // Numeric BPM entry stays available as its own explicit action.
                    numericDialog = NumericDialogSpec(
                        title = "BPM",
                        initial = session.bpm.toFloat(),
                        min = 20f,
                        max = 300f,
                        decimals = 1,
                        onCommit = { v ->
                            pushUndoStep()
                            session.updateBpm(v.toDouble())
                            persistProject()
                        },
                    )
                },
                onPositionClick = { jumpDialogOpen = true },
                onMetronomeToggle = { session.updateMetronomeEnabled(it) },
                onTabSelected = { selectedTab = it },
                onUsbStatusClick = { diagnosticsOpen = true },
                onProjectsClick = {
                    refreshProjectList()
                    projectsDialogOpen = true
                },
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
                        zoomDpPerBeat = zoomDpPerBeat,
                        canUndo = canUndo,
                        canRedo = canRedo,
                        bringIntoViewRequest = bringIntoViewRequest,
                        onToggleSnap = { snapEnabled = !snapEnabled },
                        onSplit = { splitSelectedClip() },
                        onDelete = { deleteSelectedClip() },
                        onImportWav = {
                            importWavLauncher.launch(
                                arrayOf("audio/wav", "audio/x-wav", "audio/*"),
                            )
                        },
                        onUndo = { undo() },
                        onPitch = {
                            val clip = clips.firstOrNull { it.id == selectedClipId }
                            if (clip != null && !clip.wavPath.isNullOrBlank()) {
                                pitchSheetOpen = true
                                pitchLoader.load(
                                    PitchClipRequest(
                                        wavPath = clip.wavPath!!,
                                        trimStartFrames = clip.trimStartFrames,
                                        lengthFrames = clip.lengthFrames,
                                    ),
                                    pitchAlgo,
                                )
                            }
                        },
                        onRedo = { redo() },
                        onSelectClip = { selectedClipId = it },
                        onClipGeometryChanged = { clipId, start, trim, length ->
                            applyClipGeometry(clipId, start, trim, length)
                        },
                        onMoveClipToTrack = { clipId, targetTrackId, start, trim, length ->
                            moveClipToTrack(clipId, targetTrackId, start, trim, length)
                        },
                        onSeekToFrame = { frame ->
                            // Ruler scrubbing: the native seek is lock-free, so the
                            // playhead follows the finger during playback as well.
                            session.seekToFrame(frame)
                        },
                        onZoomChange = { zoomDpPerBeat = it },
                        onAddTrack = { addTrack() },
                        onTrackInputChange = { trackId, input ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(input = input) }
                            if (trackId == tracks.firstOrNull { it.armed }?.id) {
                                session.selectedSource = input.toInputSource()
                            }
                            persistProject()
                        },
                        onToggleArm = { trackId ->
                            pushUndoStep()
                            selectArmedTrack(trackId)
                            persistProject()
                        },
                        onToggleMute = { trackId ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(muted = !it.muted) }
                            persistProject()
                        },
                        onToggleSolo = { trackId ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(solo = !it.solo) }
                            persistProject()
                        },
                    )

                    StudioTab.MIXER -> MixerScreen(
                        tracks = trackLevels,
                        masterPeakLeft = snapshot.masterPeakLeft,
                        masterPeakRight = snapshot.masterPeakRight,
                        masterGainReductionDb = snapshot.masterGainReductionDb,
                        masterGainDb = session.masterGainDb,
                        limiterEnabled = session.masterLimiter.enabled,
                        reverbEnabled = session.masterReverb.enabled,
                        onMasterGainChange = { session.updateMasterGainDb(it) },
                        onExportWav = {
                            exportResultText = null
                            exportDialogOpen = true
                        },
                        onOpenTrackEq = { trackId -> eqSheetTrackId = trackId },
                        onOpenMasterLimiter = { limiterDialogOpen = true },
                        onOpenMasterReverb = { reverbDialogOpen = true },
                        onOpenStyle = { styleDialogOpen = true },
                        stylePresetApplied = appliedStylePreset != null,
                        activeStylePresetName = appliedStylePresetName,
                        onMixEditStart = { pushUndoStep() },
                        onMixEditEnd = { persistProject() },
                        onTrackInputChange = { trackId, input ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(input = input) }
                            if (trackId == tracks.firstOrNull { it.armed }?.id) {
                                session.selectedSource = input.toInputSource()
                            }
                            persistProject()
                        },
                        onTrackRoleChange = { trackId, role ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(role = role) }
                            persistProject()
                        },
                        onToggleArm = { trackId ->
                            pushUndoStep()
                            selectArmedTrack(trackId)
                            persistProject()
                        },
                        onToggleMute = { trackId ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(muted = !it.muted) }
                            persistProject()
                        },
                        onToggleSolo = { trackId ->
                            pushUndoStep()
                            updateTrack(trackId) { it.copy(solo = !it.solo) }
                            persistProject()
                        },
                        onTrackGainChange = { trackId, db ->
                            updateTrack(trackId) { it.copy(gainDb = db) }
                        },
                        onTrackPanChange = { trackId, pan ->
                            updateTrack(trackId) { it.copy(pan = pan) }
                        },
                        onTrackReverbSendChange = { trackId, send ->
                            updateTrack(trackId) { it.copy(reverbSend = send.coerceIn(0f, 1f)) }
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
                val id = if (index == 0) {
                    0
                } else {
                    session.availableInputs[index - 1].id
                }
                session.selectInputDevice(id)
            },
            selectedProfile = session.selectedProfile,
            onSelectProfile = session::selectCaptureProfile,
            selectedSource = session.selectedSource,
            onSelectSource = { session.selectedSource = it },
            allowDuplicatedCapture = session.allowDuplicatedCapture,
            onAllowDuplicatedCaptureChange = { session.allowDuplicatedCapture = it },
            manualOffsetMs = session.manualOffsetMs,
            onManualOffsetChange = { session.updateManualLatencyOffsetMs(it) },
            autoLatencyEnabled = session.autoLatencyEnabled,
            onAutoLatencyEnabledChange = { session.updateAutoLatencyEnabled(it) },
            autoLatencyAvailable = session.autoLatencyAvailable,
            autoLatencyOffsetFrames = session.autoLatencyOffsetFrames,
            totalLatencyOffsetFrames = session.totalLatencyOffsetFrames,
            sampleRate = 48000,
            onDismiss = { diagnosticsOpen = false },
        )
    }

    if (jumpDialogOpen) {
        JumpToPositionDialog(
            position = snapshot.barBeatTick,
            timeSignature = session.timeSignature,
            onGo = { bar, beat, tick ->
                jumpDialogOpen = false
                // The conversion runs in the engine's own dsp::TempoGrid, so the
                // manual position lands exactly on the grid of the timeline.
                val frame = session.barBeatTickToFrame(bar, beat, tick)
                session.seekToFrame(frame)
                // Bring the new position into the viewport (the request id makes a
                // repeated jump to the same position scroll again).
                bringIntoViewRequest = BringFrameIntoViewRequest(
                    frame = frame,
                    requestId = (bringIntoViewRequest?.requestId ?: 0) + 1,
                )
                session.updateStatus("Jumped to ${BarBeatTickUi(bar, beat, tick).format()}")
            },
            onDismiss = { jumpDialogOpen = false },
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
            onDismiss = {
                val pending = pendingTempoSnapshot
                pendingTempoSnapshot = null
                bpmDialogOpen = false
                if (pending != null &&
                    (pending.bpm != session.bpm || pending.timeSignature != session.timeSignature)
                ) {
                    undoRedo.push(pending)
                    historyState += 1
                    persistProject()
                    session.updateStatus("Tempo changed")
                }
            },
        )
    }

    // --- Spec 008: FX panels ------------------------------------------------------------

    LaunchedEffect(eqSheetTrackId, snapshot.transportActive) {
        session.setSpectrumTrackIndex(
            if (snapshot.transportActive) eqSheetTrackId?.let { it - 1 } ?: -1 else -1,
        )
    }

    eqSheetTrackId?.let { trackId ->
        tracks.firstOrNull { it.id == trackId }?.let { eqTrack ->
            // Peak of the same track whose post-EQ signal feeds the spectrum tap.
            val trackPeakDb = snapshot.trackPeaks.getOrNull(trackId - 1)
                ?.takeIf { it > 0f }
                ?.let { 20f * log10(it) }
            ChannelEqSheet(
                trackName = eqTrack.name,
                eq = eqTrack.eq,
                onEqChange = { updateTrackEq(trackId, it) },
                onEditStart = { pushUndoStep() },
                onEditEnd = { persistProject() },
                onCommit = { commitTrackEq(trackId, it) },
                sampleCurve = { eq ->
                    session.sampleEqCurve(
                        eq,
                        EQ_CURVE_FREQS_HZ,
                        if (usbStatus.sampleRate > 0) usbStatus.sampleRate.toDouble() else 48000.0,
                    )
                },
                onDismiss = { eqSheetTrackId = null },
                dynamicEqBands = if (eqTrack.role == com.daw.ui.studio.TrackRole.VOCAL) {
                    appliedStylePreset?.vocalDynamicEqBands ?: emptyList()
                } else emptyList(),
                unmaskBands = if (eqTrack.role == com.daw.ui.studio.TrackRole.KEYS) {
                    appliedStylePreset?.unmaskingBands ?: emptyList()
                } else emptyList(),
                formantFreqs = if (eqTrack.role == com.daw.ui.studio.TrackRole.KEYS) {
                    // Spec 014: the measured formants win over the preset hints.
                    val measured = voiceAnalysis?.formants?.map { it.toInt() } ?: emptyList()
                    if (measured.isNotEmpty()) measured else (appliedStylePreset?.vocalFormants ?: emptyList())
                } else emptyList(),
                formantsMeasured = voiceAnalysis?.formants?.isNotEmpty() == true,
                transportActive = snapshot.transportActive,
                transportPlayheadFrames = snapshot.playheadFrames,
                sampleRate = if (usbStatus.sampleRate > 0) usbStatus.sampleRate else 48000,
                spectrumFrameStampReader = { session.spectrumFrameStamp() },
                reductionUpdateBlocks = snapshot.reductionUpdateBlocks,
                stylePresetName = appliedStylePresetName,
                unmaskingMode = appliedStylePreset?.unmaskingMode ?: "sidechain_dynamic",
                trackSolo = eqTrack.solo,
                onToggleSolo = {
                    pushUndoStep()
                    updateTrack(trackId) { it.copy(solo = !it.solo) }
                    persistProject()
                },
                styleIntensity = session.styleIntensity,
                onStyleIntensityChange = { session.updateStyleIntensity(it) },
                styleBypass = session.styleBypass,
                onToggleStyleBypass = session::toggleStyleBypass,
                spectrumReader = {
                    withContext(kotlinx.coroutines.Dispatchers.IO) {
                        val sr = if (usbStatus.sampleRate > 0) usbStatus.sampleRate else 48000
                        val buf = FloatArray(8192)
                        val read = session.readSpectrumSamples(buf)
                        if (read <= 0) emptyList() else {
                            val samples = buf.copyOf(read)
                            val spec = session.computeSpectrum(samples, sr) ?: FloatArray(0)
                            // transform spectrum bins to 64 curve points
                            com.daw.ui.components.spectrumBinsToCurvePoints(spec, sr, 4096)
                        }
                    }
                },
                styleTelemetryReader = {
                    when (eqTrack.role) {
                        com.daw.ui.studio.TrackRole.VOCAL -> session.trackStyleDynamicTelemetry(trackId - 1)
                        com.daw.ui.studio.TrackRole.KEYS -> session.keysBusUnmaskTelemetry()
                        else -> null
                    }
                },
                trackPeakDb = trackPeakDb,
                selectedTrackRole = eqTrack.role.name,
                spectrumSourceDescription = if (eqTrack.role == com.daw.ui.studio.TrackRole.KEYS) {
                    "${eqTrack.name} · Keys · post-EQ individual track (not shared bus)"
                } else {
                    "${eqTrack.name} · ${eqTrack.role.name} · post-EQ track tap"
                },
                selectedTrackKey = trackId.toString(),
            )
        }
    }

    if (limiterDialogOpen) {
        MasterLimiterDialog(
            limiter = session.masterLimiter,
            onLimiterChange = { session.updateMasterLimiter(it) },
            onEditStart = { pushUndoStep() },
            onEditEnd = { persistProject() },
            onCommit = { commitMasterLimiter(it) },
            onDismiss = { limiterDialogOpen = false },
            stylePresetName = appliedStylePresetName,
        )
    }

    if (reverbDialogOpen) {
        MasterReverbDialog(
            reverb = session.masterReverb,
            onReverbChange = { session.updateMasterReverb(it) },
            onEditStart = { pushUndoStep() },
            onEditEnd = { persistProject() },
            onCommit = { commitMasterReverb(it) },
            onDismiss = { reverbDialogOpen = false },
            stylePresetName = appliedStylePresetName,
        )
    }

    if (styleDialogOpen) {
        val context = androidx.compose.ui.platform.LocalContext.current
        val presetFiles = STYLE_PRESET_FILES
        val parsedPresets = remember {
            presetFiles.mapNotNull { file ->
                runCatching {
                    val json = context.assets.open("presets/style/$file.json")
                        .bufferedReader().use { it.readText() }
                    com.daw.ui.studio.StylePresetParser.parse(json).preset?.let { it to file }
                }.getOrNull()
            }
        }
        var error by remember { mutableStateOf<String?>(null) }
        val hasKeys = tracks.any { it.role == com.daw.ui.studio.TrackRole.KEYS }
        // Spec 014: the preset whose expected formants fit the measured voice best.
        val recommendedPreset = com.daw.ui.studio.matchStylePreset(
            voiceAnalysis,
            parsedPresets.map { it.first },
        )
        // Spec 014: the dialog is a custom surface instead of an AlertDialog: the
        // Material alert clips its content on a tablet in landscape, so the presets
        // were cut off. The surface now has a fixed width, the safe drawing insets
        // and a scrollable body without clipping.
        Dialog(
            onDismissRequest = { styleDialogOpen = false },
            properties = DialogProperties(usePlatformDefaultWidth = false),
        ) {
            androidx.compose.foundation.layout.Column(
                modifier = Modifier
                    .fillMaxWidth(0.92f)
                    .widthIn(max = 640.dp)
                    .heightIn(max = 640.dp)
                    .background(
                        com.daw.ui.theme.StudioColors.SurfaceElevated,
                        androidx.compose.foundation.shape.RoundedCornerShape(12.dp),
                    )
                    .windowInsetsPadding(WindowInsets.safeDrawing)
                    .padding(horizontal = 16.dp, vertical = 12.dp)
                    .testTag("style_dialog"),
                verticalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(8.dp),
            ) {
                androidx.compose.foundation.layout.Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
                    horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(8.dp),
                ) {
                    androidx.compose.material3.Text(
                        text = "Стиль",
                        style = com.daw.ui.theme.StudioText.Mono,
                        color = com.daw.ui.theme.StudioColors.TextPrimary,
                        modifier = Modifier.weight(1f),
                    )
                    androidx.compose.material3.TextButton(
                        onClick = { styleDialogOpen = false },
                        modifier = Modifier.testTag("style_dialog_close"),
                    ) {
                        androidx.compose.material3.Text("Закрыть")
                    }
                }
                androidx.compose.foundation.layout.Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f, fill = false)
                        .verticalScroll(rememberScrollState()),
                    verticalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(6.dp),
                ) {
                    androidx.compose.material3.TextButton(
                        onClick = {
                            val previous = currentSnapshot()
                            if (restoreStylePreset(null)) {
                                undoRedo.push(previous)
                                historyState += 1
                                persistProject()
                                styleDialogOpen = false
                            }
                        },
                        enabled = appliedStylePreset != null,
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("style_clear"),
                    ) {
                        androidx.compose.material3.Text("Без стиля")
                    }
                    if (!hasKeys) {
                        androidx.compose.material3.Text(
                            "нет дорожки клавиш",
                            modifier = Modifier.testTag("style_no_keys"),
                        )
                    }
                    // Spec 014: the measured voice and the preset that fits it best.
                    androidx.compose.foundation.layout.Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
                        horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(8.dp),
                    ) {
                        androidx.compose.material3.Text(
                            text = voiceAnalysis?.summary() ?: "Голос не проанализирован",
                            style = androidx.compose.material3.MaterialTheme.typography.bodySmall,
                            modifier = Modifier
                                .weight(1f)
                                .testTag("voice_analysis_summary"),
                        )
                        androidx.compose.material3.TextButton(
                            onClick = { analyzeVoice() },
                            enabled = !voiceAnalysisBusy,
                            modifier = Modifier.testTag("voice_analyze_button"),
                        ) {
                            androidx.compose.material3.Text(
                                if (voiceAnalysisBusy) "Анализ…" else "Анализ голоса",
                            )
                        }
                    }
                    recommendedPreset?.let { recommended ->
                        androidx.compose.material3.Text(
                            text = "Подходит по формантам: ${recommended.presetName}",
                            style = androidx.compose.material3.MaterialTheme.typography.bodySmall,
                            modifier = Modifier.testTag("style_voice_match"),
                        )
                    }
                    voiceAnalysisError?.let { message ->
                        androidx.compose.material3.Text(
                            text = message,
                            style = androidx.compose.material3.MaterialTheme.typography.bodySmall,
                            color = androidx.compose.material3.MaterialTheme.colorScheme.error,
                            modifier = Modifier.testTag("voice_analysis_error"),
                        )
                    }
                    error?.let {
                        androidx.compose.material3.Text(
                            it,
                            modifier = Modifier.testTag("style_error"),
                        )
                    }
                    parsedPresets.forEach { (preset, file) ->
                        val isApplied = appliedStylePresetName == preset.presetName
                        androidx.compose.material3.TextButton(
                            onClick = {
                                try {
                                    val json = context.assets.open("presets/style/$file.json")
                                        .bufferedReader().use { it.readText() }
                                    val result = com.daw.ui.studio.StylePresetParser.parse(json)
                                    val parsed = result.preset
                                    val attemptedName = runCatching {
                                        org.json.JSONObject(json).optString("presetName", file)
                                    }.getOrNull()?.takeIf { it.isNotBlank() } ?: file
                                    if (parsed == null) {
                                        val reason = result.errors.firstOrNull() ?: "невалидный пресет"
                                        error = "Пресет не применён: $attemptedName. $reason"
                                    } else {
                                        val accepted =
                                            com.daw.ui.studio.applyStylePresetIfNativeAccepted(
                                                { session.applyStylePreset(parsed) },
                                            ) {
                                                pushUndoStep()
                                                appliedStylePresetName = parsed.presetName
                                                appliedStylePreset = parsed
                                                persistProject()
                                                error = null
                                                styleDialogOpen = false
                                            }
                                        if (!accepted) {
                                            error = "Пресет не применён: $attemptedName. Native validation failed"
                                        }
                                    }
                                } catch (e: Exception) {
                                    error = e.message ?: "Ошибка"
                                }
                            },
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("style_preset_$file"),
                        ) {
                            androidx.compose.foundation.layout.Column {
                                androidx.compose.material3.Text(
                                    text = (if (isApplied) "✓ " else "") + preset.presetName,
                                    style = com.daw.ui.theme.StudioText.Mono,
                                    color = com.daw.ui.theme.StudioColors.TextPrimary,
                                )
                                if (preset.description.isNotBlank()) {
                                    androidx.compose.material3.Text(
                                        text = preset.description,
                                        style = androidx.compose.material3.MaterialTheme.typography.bodySmall,
                                        color = com.daw.ui.theme.StudioColors.TextMuted,
                                    )
                                }
                                preset.processingLines().forEach { line ->
                                    androidx.compose.material3.Text(
                                        text = line,
                                        style = androidx.compose.material3.MaterialTheme.typography.bodySmall,
                                        color = com.daw.ui.theme.StudioColors.TextMuted,
                                    )
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    numericDialog?.let { spec ->
        NumericInputDialog(
            title = spec.title,
            initialValue = spec.initial,
            minValue = spec.min,
            maxValue = spec.max,
            decimals = spec.decimals,
            onCommit = { v ->
                spec.onCommit(v)
                numericDialog = null
            },
            onDismiss = { numericDialog = null },
        )
    }

    if (projectsDialogOpen) {
        ProjectsDialog(
            projects = projectList,
            currentProjectId = projectId,
            currentName = projectName,
            onNewProject = {
                undoRedo.clear()
                historyState += 1
                projectId = projectStore.newProjectId()
                projectName = "Untitled"
                tracks = listOf(TrackUi(id = 1, name = "Track 1", armed = true))
                clips = emptyList()
                selectedClipId = null
                // Spec 008: a new session starts with a bypass limiter; the default EQ of
                // the fresh track reaches the engine through syncTracks below.
                session.updateMasterLimiter(MasterLimiterUi())
                eqSheetTrackId = null
                scope.launch { session.syncTracks(tracks, clips, replaceProject = true) }
                persistProject()
                refreshProjectList()
                projectsDialogOpen = false
                session.updateStatus("New project")
            },
            onSaveAs = { name ->
                projectId = projectStore.newProjectId()
                projectName = name
                persistProject()
                refreshProjectList()
                projectsDialogOpen = false
                session.updateStatus("Project saved as \"$name\"")
            },
            onRename = { id, name ->
                scope.launch(Dispatchers.IO) {
                    val file = projectStore.load(id) ?: return@launch
                    projectStore.save(id, name, file.snapshot, file.updatedAt)
                }
                if (id == projectId) {
                    projectName = name
                }
                refreshProjectList()
            },
            onOpen = { id -> openProject(id) },
            onDelete = { id ->
                scope.launch(Dispatchers.IO) { projectStore.delete(id) }
                if (id == projectId) {
                    // The open project is gone: the session continues in a new project,
                    // otherwise the next autosave would recreate the deleted one.
                    undoRedo.clear()
                    historyState += 1
                    projectId = projectStore.newProjectId()
                    projectName = "Untitled"
                    tracks = listOf(TrackUi(id = 1, name = "Track 1", armed = true))
                    clips = emptyList()
                    selectedClipId = null
                    session.updateMasterLimiter(MasterLimiterUi())
                    session.updateMasterReverb(MasterReverbUi())
                    scope.launch { session.syncTracks(tracks, clips, replaceProject = true) }
                    session.updateStatus("Project deleted")
                }
                refreshProjectList()
            },
            onDismiss = { projectsDialogOpen = false },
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
            onExport = { format, exportRange ->
                exportInProgress = true
                exportResultText = null
                scope.launch {
                    val result = session.exportMix(
                        tracks,
                        clips,
                        format.nativeValue,
                        session.masterLimiter,
                        session.masterReverb,
                        exportRange,
                    )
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

    if (pitchSheetOpen) {
        val clip = clips.firstOrNull { it.id == selectedClipId }
        // P5: the dialog window does not report the system bars on its own, so the
        // activity's safe-drawing insets are consumed by the sheet and the inspector
        // stays above the gesture navigation bar.
        val safeInsets = WindowInsets.safeDrawing
        Dialog(
            onDismissRequest = {
                // Spec 013 (M2): explicit cancel on dismiss — no DisposableEffect that
                // can race with a just-launched analysis.
                pitchLoader.cancel()
                pitchSheetOpen = false
            },
            properties = DialogProperties(
                dismissOnBackPress = true,
                dismissOnClickOutside = false,
                usePlatformDefaultWidth = false,
                decorFitsSystemWindows = false,
            ),
        ) {
            PitchRollSheet(
                modifier = Modifier.fillMaxSize().windowInsetsPadding(safeInsets),
                clipName = clip?.let { "Take · Track ${it.trackId}" } ?: "Take · Track 1",
                packed = (pitchState as? PitchAnalysisState.Ready)?.packed,
                loading = pitchState is PitchAnalysisState.Loading,
                error = pitchError,
                onRetryAnalysis = { pitchLoader.retry() },
                algoLabel = if (pitchAlgo == 1) "MPM" else "YIN",
                onAlgoToggle = {
                    pitchAlgo = if (pitchAlgo == 1) 0 else 1
                    val c = clips.firstOrNull { it.id == selectedClipId }
                    if (c != null && !c.wavPath.isNullOrBlank()) {
                        pitchLoader.load(
                            PitchClipRequest(
                                wavPath = c.wavPath!!,
                                trimStartFrames = c.trimStartFrames,
                                lengthFrames = c.lengthFrames,
                            ),
                            pitchAlgo,
                        )
                    }
                },
                onClose = {
                    pitchLoader.cancel()
                    if (snapshot.transportActive) {
                        scope.launch { session.stopTransport() }
                    }
                    pitchSheetOpen = false
                },
                onReferenceTone = { freqHz ->
                    session.playReferenceTone(freqHz)
                },
                bpm = session.bpm.toFloat(),
                beatsPerBar = session.timeSignature.numerator,
                clipStartFrame = clip?.startFrame ?: 0L,
                trimStartFrames = clip?.trimStartFrames ?: 0L,
                clipLengthFrames = clip?.lengthFrames ?: 0L,
                wavPath = clip?.wavPath,
                sampleRate = usbStatus.sampleRate,
                isPlaying = snapshot.transportActive,
                playheadFrames = snapshot.playheadFrames,
                onTogglePlayClip = { startFrame ->
                    scope.launch {
                        if (snapshot.transportActive) {
                            session.stopTransport()
                        } else {
                            session.syncTracks(tracks, clips)
                            session.seekToFrame(startFrame)
                            session.startTransport()
                        }
                    }
                },
                onSeekToFrame = { frame ->
                    scope.launch { session.seekToFrame(frame) }
                },
            )
        }
    }
}

private fun TrackInput.toInputSource(): InputSource = when (this) {
    TrackInput.IN_1 -> InputSource.MONO_IN_1
    TrackInput.IN_2 -> InputSource.MONO_IN_2
    TrackInput.STEREO -> InputSource.STEREO_IN_1_2
}

private data class NumericDialogSpec(
    val title: String,
    val initial: Float,
    val min: Float,
    val max: Float,
    val decimals: Int,
    val onCommit: (Float) -> Unit,
)
