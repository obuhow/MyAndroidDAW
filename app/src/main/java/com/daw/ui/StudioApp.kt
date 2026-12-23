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
import com.daw.ui.components.M5Panel
import com.daw.ui.components.UserStylePresets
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
import com.daw.ui.studio.ExportProcessing
import com.daw.ui.studio.ExportRangeUi
import com.daw.ui.studio.MAX_CLIPS_PER_TRACK
import com.daw.ui.studio.ClipOperations
import com.daw.ui.studio.evaluateClipTrackMove
import com.daw.ui.studio.MAX_TRACKS
import com.daw.ui.studio.MasterLimiterUi
import com.daw.ui.studio.MasterReverbUi
import com.daw.ui.studio.AdaptiveAcousticsJson
import com.daw.ui.studio.M5PathStatus
import com.daw.ui.studio.M5SessionConfiguration
import com.daw.ui.studio.M5StyleSettings
import com.daw.ui.studio.ProjectFile
import com.daw.ui.studio.ProjectOperationCoordinator
import com.daw.ui.studio.PresetDeletion
import com.daw.ui.studio.ProjectSnapshot
import com.daw.ui.studio.ProjectStore
import com.daw.ui.studio.ProjectSummary
import com.daw.ui.studio.ProjectVoiceAnalysis
import com.daw.ui.studio.ProjectVoiceCalibration
import com.daw.ui.studio.ProjectVoiceSection
import com.daw.ui.studio.applyPortableRoleMix
import com.daw.ui.studio.EngineState
import com.daw.ui.studio.StudioSession
import com.daw.ui.studio.StudioTab
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.studio.UndoRedoManager
import com.daw.ui.studio.UsbStatusUi
import com.daw.ui.studio.parseStreamTelemetry
import com.daw.ui.studio.StoredStylePreset
import com.daw.ui.studio.StylePreset
import com.daw.ui.studio.StylePresetStore
import com.daw.ui.studio.hasSameM4Settings
import com.daw.ui.studio.commitStyleDialogEdit
import com.daw.ui.studio.forVocalClips
import com.daw.ui.studio.playTimeline
import com.daw.ui.studio.syncTimelineForPlayback
import com.daw.ui.studio.styleForSave
import com.daw.ui.studio.withMeasuredVoice
import com.daw.ui.studio.withoutStylePreset
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import java.io.File
import java.util.Locale
import kotlin.math.log10
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.isActive
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

private fun TrackUi.playbackStrip() =
    copy(name = "", armed = false, input = TrackInput.IN_1, level = 0f)

internal suspend fun restoreHistory(
    undo: Boolean,
    history: UndoRedoManager<ProjectSnapshot>,
    snapshot: () -> ProjectSnapshot,
    commit: suspend (ProjectSnapshot, Boolean, List<TrackUi>, () -> Boolean) -> Boolean,
    onRestored: suspend () -> Unit,
) {
    val target = history.target(undo) ?: return
    val caller = currentCoroutineContext()
    // Only audio geometry and source paths require reloading the lanes.
    fun audioClips(items: List<ClipUi>) = items.map {
        it.copy(name = "", waveformPeaks = emptyList(), totalFrames = 0)
    }

    val before = snapshot()
    val reload = audioClips(before.clips) != audioClips(target.clips) ||
        before.tracks.map { it.id } != target.tracks.map { it.id }
    val previousById = before.tracks.associateBy { it.id }
    val changedTracks = if (reload) target.tracks else target.tracks.filter { track ->
        previousById[track.id]?.playbackStrip() != track.playbackStrip()
    }
    if (!caller.isActive) return

    withContext(NonCancellable) {
        val restored = history.restore(before, undo) { selected ->
            commit(selected, reload, changedTracks) { caller.isActive }
        }
        if (restored != null) onRestored()
    }
}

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
    val presetStore = remember(context) {
        StylePresetStore(File(context.filesDir, "presets/style")) { id ->
            context.assets.open("presets/style/$id.json").bufferedReader().use { it.readText() }
        }
    }
    val presetDeletion = remember(presetStore, projectStore) { PresetDeletion(presetStore, projectStore) }
    var startupPending by remember { mutableStateOf(true) }
    var presetRecoveryRequired by remember { mutableStateOf(false) }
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
    var exportM4Offer by remember { mutableStateOf<Pair<Long, M5PathStatus>?>(null) }
    var snapEnabled by remember { mutableStateOf(true) }
    var selectedClipId by remember { mutableStateOf<Int?>(null) }
    var zoomDpPerBeat by remember { mutableFloatStateOf(24f) }
    var tracks by remember {
        mutableStateOf(listOf(TrackUi(id = 1, name = "Track 1", armed = true)))
    }
    var clips by remember { mutableStateOf(emptyList<ClipUi>()) }
    var timelineNeedsSync by remember { mutableStateOf(false) }
    val clipOperations = remember { ClipOperations() }
    val clipCommitMutex = remember { Mutex() }
    // Bumped after every history change, so the Undo / Redo buttons follow the stack.
    var historyState by remember { mutableIntStateOf(0) }
    val projectEditController = remember { com.daw.ui.studio.ProjectEditController<ProjectSnapshot>() }
    val canUndo = remember(historyState) { undoRedo.canUndo }
    val canRedo = remember(historyState) { undoRedo.canRedo }
    var projectId by remember { mutableStateOf(projectStore.newProjectId()) }
    val projectOperations = remember {
        ProjectOperationCoordinator(projectStore, clipCommitMutex, undoRedo, projectId)
    }
    val projectGeneration = projectOperations.generation
    var projectName by remember { mutableStateOf("Untitled") }
    var projectsDialogOpen by remember { mutableStateOf(false) }
    var projectList by remember { mutableStateOf(emptyList<ProjectSummary>()) }
    var pendingTempoSnapshot by remember { mutableStateOf<ProjectSnapshot?>(null) }
    // Retain pending saves across identities (e.g. A's autosave followed by Save As B).
    // The store skips superseded revisions within each identity.
    val saveRequests = remember { Channel<ProjectOperationCoordinator.SaveRequest>(Channel.UNLIMITED) }
    val enqueueSave: (ProjectOperationCoordinator.SaveRequest) -> Unit = { saveRequests.trySend(it) }

    // Spec 008: FX panels. The EQ sheet is bound to one track id, the limiter dialog is
    // a plain boolean; both read their live parameters from the session / track state.
    var eqSheetTrackId by remember { mutableStateOf<Int?>(null) }
    var limiterDialogOpen by remember { mutableStateOf(false) }
    // Spec 009: the master reverb dialog.
    var reverbDialogOpen by remember { mutableStateOf(false) }
    var styleDialogOpen by remember { mutableStateOf(false) }
    var presetEntries by remember { mutableStateOf(emptyList<StoredStylePreset>()) }
    var appliedPresetId by remember { mutableStateOf<String?>(null) }
    var appliedStylePreset by remember { mutableStateOf<StylePreset?>(null) }
    var m5Settings by remember { mutableStateOf(M5StyleSettings()) }
    var voiceSections by remember { mutableStateOf(emptyList<ProjectVoiceSection>()) }
    var voiceCalibration by remember { mutableStateOf(emptyMap<String, ProjectVoiceCalibration>()) }
    val appliedStylePresetName = appliedStylePreset?.presetName
    // Spec 014: the measured vocal analysis (formants + problem zones). It is produced
    // by the native analyser on Dispatchers.IO and stored with the project.
    var voiceAnalysis by remember { mutableStateOf<com.daw.ui.studio.VoiceAnalysisUi?>(null) }
    var voiceAnalysisError by remember { mutableStateOf<String?>(null) }
    val voiceAnalysisOperation = remember {
        ProjectVoiceAnalysis(projectOperations) { request ->
            session.analyzeVoice(request.wavPath, request.trimStartFrames, request.lengthFrames)
        }
    }
    val voiceAnalysisBusy = voiceAnalysisOperation.isRunning(clips)
    DisposableEffect(session) {
        onDispose {
            voiceAnalysisOperation.release()
            session.release()
        }
    }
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
            val saved = projectOperations.writeQueuedSave(request) ?: continue
            projectOperations.finishSave(request, saved, session::updateStatus)
        }
    }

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
        stylePresetName = appliedStylePreset?.presetName,
        styleIntensity = session.styleIntensity,
        // Spec 014: the measured vocal analysis travels with the project.
        voiceAnalysis = voiceAnalysis,
        presetId = appliedPresetId,
        stylePreset = appliedStylePreset,
        m5 = m5Settings,
        voiceSections = voiceSections,
        voiceCalibration = voiceCalibration.forVocalClips(tracks, clips),
    )

    fun requestedConfiguration(state: ProjectSnapshot, requestM5: Boolean) =
        (if (!requestM5 && state.m5.sessionConfiguration() == m5Settings.sessionConfiguration()) {
            session.acceptedM5Configuration
        } else state.m5.sessionConfiguration()).copy(voiceSections = state.voiceSections)

    fun canApplyStyleParameters(
        state: ProjectSnapshot,
        requested: M5SessionConfiguration,
    ): Boolean {
        if (!AdaptiveAcousticsJson.validate(state.m5, stored = true)) {
            session.updateStatus("Стиль не применён: недопустимые настройки M5.")
            return false
        }
        if (!state.m5.supportsGhostActivation(requested)) {
            session.updateStatus("M5 не применён: длительность Ghost Harmony меньше 150 мс. Значение сохранено.")
            return false
        }
        if (!state.m5.supportsTunerActivation(requested)) {
            session.updateStatus("M5 не применён: MicroTuner требует положительный slew и поддерживает только TrackGlobal JI.")
            return false
        }
        return true
    }

    suspend fun applyStyleParameters(
        state: ProjectSnapshot,
        requestM5: Boolean = false,
        reapplyM4: Boolean = false,
        trackChanges: List<TrackUi>,
        generation: Long,
    ): ProjectSnapshot? {
        val requested = requestedConfiguration(state, requestM5)
        if (!canApplyStyleParameters(state, requested)) return null
        val changesRequest = requested != session.acceptedM5Configuration
        val changesStyle = !state.stylePreset.hasSameM4Settings(appliedStylePreset)
        val bypass = if (changesStyle || reapplyM4) false else null
        val needsStyleUpdate = changesRequest || changesStyle ||
            (bypass != null && bypass != session.styleBypass) || state.styleIntensity != session.styleIntensity
        if (trackChanges.isNotEmpty()) {
            val expected = session.configurationVersion()
            return expected?.let {
                session.commitTimeline(
                    state, trackChanges, reload = false, nextProject = null,
                    configuration = requested, applyM4 = changesStyle || reapplyM4,
                    bypass = bypass, expected = it,
                    canCommit = {
                        !timelineNeedsSync && !projectOperations.presetRecoveryRequired &&
                            projectOperations.isCurrent(it.projectId, generation)
                    },
                )
            }.also { committed ->
                if (committed == null) {
                    session.updateStatus("Пресет не применён: настройки дорожек или стиля отклонены.")
                }
            }
        }
        if (!needsStyleUpdate) return state
        val accepted = session.updateM5Configuration(
            requested, style = state.stylePreset, applyM4 = changesStyle || reapplyM4,
            intensity = state.styleIntensity, bypass = bypass,
        )
        if (!accepted) session.updateStatus("Стиль не применён: проверьте настройки и остановите транспорт.")
        return state.takeIf { accepted }
    }

    fun publishStyle(state: ProjectSnapshot) {
        appliedStylePreset = state.stylePreset
        appliedPresetId = state.presetId
        m5Settings = state.m5
        voiceSections = state.voiceSections
        voiceCalibration = state.voiceCalibration
    }

    /** Records the state before an action, so the action can be undone. */
    fun pushUndoStep() {
        undoRedo.push(currentSnapshot())
        historyState += 1
    }

    /** Writes the project to its JSON file (background dispatcher). */
    fun persistProject() {
        if (startupPending || projectOperations.presetRecoveryRequired) return
        enqueueSave(projectOperations.reserveSave(projectName, currentSnapshot()))
    }

    fun editTimeline(edit: suspend () -> Unit) {
        val generation = projectOperations.generation
        scope.launch { projectOperations.edit(generation, edit) }
    }

    fun beginProjectEdit() = editTimeline {
        projectEditController.begin(currentSnapshot())
    }

    fun finishProjectEdit() {
        val before = projectEditController.finish(currentSnapshot()) ?: return
        undoRedo.push(before)
        historyState += 1
        persistProject()
    }

    fun endProjectEdit() = editTimeline { finishProjectEdit() }

    suspend fun commitNewClip(
        identity: ClipOperations.Reservation,
        clip: ClipUi,
        preparedToken: Long = 0L,
        isCurrent: () -> Boolean = { true },
        onAccepted: () -> Unit = {},
    ): Boolean =
        projectOperations.commitClip {
            val caller = currentCoroutineContext()
            fun canCommit() = caller.isActive && session.isReady && isCurrent() &&
                tracks.any { it.id == clip.trackId } && clipOperations.canCommit(identity, clip.trackId, clips)

            if (!canCommit()) return@commitClip false
            withContext(NonCancellable) {
                var accepted = false
                val coherent = session.withM5ResourceUpdate {
                    if (!session.appendClip(clip, preparedToken, ::canCommit)) return@withM5ResourceUpdate true
                    val updated = if (canCommit()) {
                        clipOperations.commit(identity, clip, clips, ::pushUndoStep)
                    } else null
                    if (updated == null) {
                        return@withM5ResourceUpdate session.removeUncommittedClip(clip) {
                            clipOperations.isCurrent(identity)
                        }
                    }
                    clips = updated
                    onAccepted()
                    selectedClipId = clip.id
                    persistProject()
                    accepted = true
                    true
                }
                if (!coherent) timelineNeedsSync = true
                accepted
            }
        }

    suspend fun discardUncommittedWav(
        identity: ClipOperations.Reservation,
        path: String,
        reason: String,
    ) {
        val current = clipOperations.isCurrent(identity)
        if (!clipOperations.discard(identity)) return
        val removed = withContext(Dispatchers.IO) {
            runCatching { java.nio.file.Files.deleteIfExists(File(path).toPath()) }.isSuccess
        }
        if (!removed) session.updateStatus("$reason; could not remove unused WAV: ${File(path).name}")
        else if (current) session.updateStatus(reason)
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
        val run = voiceAnalysisOperation.start(clip) ?: return
        voiceAnalysisError = null
        scope.launch {
            voiceAnalysisOperation.analyze(run, { clips }, { result ->
                if (result == null) voiceAnalysisError = "Голос не проанализирован: нет формант"
                else voiceAnalysis = result
            }, ::persistProject)
        }
    }

    fun selectedVocalClip(): ClipUi? = clips.firstOrNull { clip ->
        clip.id == selectedClipId && !clip.wavPath.isNullOrBlank() &&
            tracks.any { it.id == clip.trackId && it.role == com.daw.ui.studio.TrackRole.VOCAL }
    }

    suspend fun calibrateVoiceRegister(
        clip: ClipUi,
        profile: String,
        expected: StudioSession.ConfigurationVersion,
    ): Boolean {
        val measured = session.measureM5VoiceRegister(clip, profile, expected)
        return clipCommitMutex.withLock {
            fun canCommit() = !projectOperations.presetRecoveryRequired &&
                projectOperations.isCurrent(expected.projectId, expected.generation) &&
                !timelineNeedsSync && !session.snapshot.transportActive && !session.snapshot.recordingActive &&
                selectedVocalClip() == clip
            if (!canCommit() || session.configurationVersion() != expected) {
                session.updateStatus("Калибровка отменена: проект, клип или состояние транспорта изменились.")
                return@withLock false
            }
            if (measured == null) {
                session.updateStatus("Не удалось измерить регистр. Проверьте выбранный участок вокала.")
                return@withLock false
            }
            val measurement = ProjectVoiceCalibration(
                clip.id, clip.trackId, requireNotNull(clip.wavPath), clip.trimStartFrames,
                clip.lengthFrames, measured.statistics, measured.pcmFingerprint, measured.eligibility,
            )
            withContext(NonCancellable) {
                val requested = currentSnapshot().voiceCalibration + (profile to measurement)
                val admitted = session.commitVoiceCalibration(requested, profile, expected, ::canCommit)
                if (admitted == null) {
                    session.updateStatus("Калибровка отменена: движок не подтвердил выбранный участок вокала.")
                    return@withContext false
                }
                if (voiceCalibration != admitted) {
                    pushUndoStep()
                    voiceCalibration = admitted
                }
                projectOperations.saveStyleEdit(projectName, currentSnapshot(), session::updateStatus)
            }
        }
    }

    // --- Spec 013.1: WAV import through SAF ----------------------------------------------

    val importWavLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        val generation = projectOperations.generation
        val startFrame = session.snapshot.playheadFrames.coerceAtLeast(0L)
        scope.launch {
            if (generation != projectOperations.generation) return@launch
            // Target track: the armed one, otherwise the first track (the same rule
            // as recording). A full lane refuses the import before any file work.
            val target = tracks.firstOrNull { it.armed } ?: tracks.firstOrNull() ?: return@launch
            if (clips.count { it.trackId == target.id } >= MAX_CLIPS_PER_TRACK) {
                session.updateStatus(
                    "Дорожка ${target.id} заполнена: $MAX_CLIPS_PER_TRACK клипов",
                )
                return@launch
            }
            val identity = clipOperations.reserve() ?: return@launch
            val caller = currentCoroutineContext()
            val isCurrent = {
                caller.isActive && generation == projectOperations.generation &&
                    clipOperations.isCurrent(identity)
            }
            try {
                session.importWav(uri, target.id, isCurrent) { imported, token, accept ->
                    val clip = ClipUi(
                        id = identity.id,
                        trackId = target.id,
                        name = File(imported.dstPath).nameWithoutExtension,
                        startFrame = startFrame,
                        lengthFrames = imported.frames,
                        totalFrames = imported.frames,
                        waveformPeaks = imported.waveformPeaks,
                        wavPath = imported.dstPath,
                    )
                    commitNewClip(identity, clip, token, isCurrent, accept)
                }
            } finally {
                clipOperations.discard(identity)
            }
        }
    }

    suspend fun commitSnapshot(
        state: ProjectSnapshot,
        reload: Boolean,
        changedTracks: List<TrackUi>,
        nextProject: Pair<String, Long>?,
        canCommit: () -> Boolean,
    ): ProjectSnapshot? {
        val replacing = nextProject != null
        val expected = session.configurationVersion() ?: return null
        val requested = requestedConfiguration(state, requestM5 = replacing)
        if (!canApplyStyleParameters(state, requested)) return null
        val changesStyle = replacing || !state.stylePreset.hasSameM4Settings(appliedStylePreset)
        return session.commitTimeline(
            state, changedTracks, reload, nextProject, requested,
            applyM4 = changesStyle, bypass = if (changesStyle) false else null, expected, canCommit,
        )
    }

    fun publishHistorySnapshot(state: ProjectSnapshot) {
        publishStyle(state)
        voiceAnalysisOperation.invalidate()
        pitchLoader.cancel()
        tracks = state.tracks
        tracks.firstOrNull { it.armed }?.let { session.selectedSource = it.input.toInputSource() }
        clipOperations.observe(state.clips)
        clips = state.clips
        voiceAnalysis = state.voiceAnalysis
        voiceAnalysisError = null
    }

    suspend fun commitStyleEdit(
        requestM5: Boolean = false,
        reapplyM4: Boolean = false,
        change: suspend (ProjectSnapshot) -> ProjectSnapshot?,
    ): Boolean {
        val generation = projectOperations.generation
        return clipCommitMutex.withLock {
            if (projectOperations.presetRecoveryRequired || generation != projectOperations.generation) {
                session.updateStatus("Стиль не применён: проект сменился")
                return@withLock false
            }
            withContext(NonCancellable) {
                val previous = currentSnapshot()
                val next = change(previous) ?: return@withContext false
                var committed = next
                val accepted = commitStyleDialogEdit(
                    previous, next,
                    apply = { candidate ->
                        val previousTracks = previous.tracks.associateBy { it.id }
                        val trackChanges = candidate.tracks.filter { previousTracks[it.id] != it }
                        val result = applyStyleParameters(
                            candidate, requestM5 = requestM5, reapplyM4 = reapplyM4,
                            trackChanges = trackChanges, generation = generation,
                        )
                        if (result != null) committed = result
                        result != null
                    },
                ) { before, _ ->
                    undoRedo.push(before)
                    tracks = committed.tracks
                    publishStyle(committed)
                    historyState += 1
                }
                if (accepted && previous != next) {
                    projectOperations.saveStyleEdit(projectName, currentSnapshot(), session::updateStatus)
                }
                accepted
            }
        }
    }

    suspend fun refreshStylePresets() {
        presetEntries = withContext(Dispatchers.IO) { presetStore.list() }
    }

    suspend fun applyLibraryPreset(entry: StoredStylePreset): Boolean = commitStyleEdit(reapplyM4 = true) {
        val current = withContext(Dispatchers.IO) { presetStore.resolve(entry.id, null) }
            ?: error("Пресет недоступен")
        val withRoleMix = applyPortableRoleMix(it, current.preset.portableRoleMix)
        if (!withRoleMix.isSuccess) {
            session.updateStatus("Пресет не применён: ${withRoleMix.error}")
            return@commitStyleEdit null
        }
        withRoleMix.snapshot!!.copy(
            presetId = current.id, stylePresetName = current.preset.presetName,
            stylePreset = current.preset, m5 = current.preset.m5,
        )
    }

    suspend fun renameStylePreset(entry: StoredStylePreset, name: String): StoredStylePreset = clipCommitMutex.withLock {
        check(!projectOperations.presetRecoveryRequired)
        withContext(NonCancellable) {
            val renamed = withContext(Dispatchers.IO) { presetStore.rename(entry.id, name) }
            val newName = renamed.preset.presetName
            fun update(state: ProjectSnapshot) = if (state.presetId == entry.id) {
                state.copy(stylePresetName = newName, stylePreset = state.stylePreset?.copy(presetName = newName))
            } else state
            undoRedo.rewrite(::update)
            if (appliedPresetId == entry.id) {
                publishStyle(update(currentSnapshot()))
                persistProject()
            }
            renamed
        }
    }

    suspend fun deleteStylePreset(entry: StoredStylePreset) {
        require(!entry.factory) { "Заводской пресет изменить нельзя" }
        val generation = projectOperations.generation
        val result = projectOperations.deletePreset(generation) { caller ->
            val before = currentSnapshot()
            val name = projectName
            val id = projectOperations.activeProjectId
            val applied = before.presetId == entry.id
            val version = session.configurationVersion()
            val previousRequest = session.acceptedM5Configuration
            val previousBypass = session.styleBypass
            fun withoutDeletedStyle(state: ProjectSnapshot) =
                if (state.presetId == entry.id) state.withoutStylePreset() else state
            val after = withoutDeletedStyle(before)
            presetDeletion.delete(
                presetId = entry.id,
                prepareProject = { if (applied) projectStore.preparePresetRemoval(id, name, after) else null },
                validate = {
                    !applied || session.updateM5Configuration(
                        M5SessionConfiguration(voiceSections = after.voiceSections), style = null, applyM4 = true,
                        intensity = before.styleIntensity, bypass = false, expected = version,
                        validateOnly = true,
                    )
                },
                canApply = {
                    projectOperations.isCurrent(id, generation) && currentSnapshot() == before && session.isReady &&
                        (!applied || (version?.projectId == id && version.generation == generation &&
                            !session.snapshot.transportActive && session.pendingTake == null))
                },
                apply = {
                    !applied || session.updateM5Configuration(
                        M5SessionConfiguration(voiceSections = after.voiceSections), style = null, applyM4 = true,
                        intensity = before.styleIntensity, bypass = false, expected = version,
                    )
                },
                canCommit = { session.isReady && projectOperations.isCurrent(id, generation) },
                restore = {
                    !applied || session.updateM5Configuration(
                        previousRequest, style = before.stylePreset, applyM4 = true,
                        intensity = before.styleIntensity, bypass = previousBypass,
                    )
                },
                publish = {
                    if (applied) publishStyle(after)
                    undoRedo.rewrite(::withoutDeletedStyle)
                    projectEditController.rewrite(::withoutDeletedStyle)
                    pendingTempoSnapshot = pendingTempoSnapshot?.let(::withoutDeletedStyle)
                    historyState += 1
                },
                caller = caller,
            )
        }
        when (result) {
            PresetDeletion.Result.Completed -> Unit
            PresetDeletion.Result.Rejected -> error("Пресет не удалён. Остановите транспорт и проверьте проект и библиотеку.")
            PresetDeletion.Result.Restored -> error("Пресет не удалён. Настройки восстановлены; подготовку M5 может потребоваться повторить.")
            PresetDeletion.Result.RecoveryRequired -> {
                presetRecoveryRequired = true
                error("Для завершения восстановления перезапустите приложение.")
            }
        }
    }

    fun restoreHistory(undo: Boolean) = editTimeline {
        finishProjectEdit()
        restoreHistory(
            undo = undo,
            history = undoRedo,
            snapshot = ::currentSnapshot,
            commit = { target, reload, changedTracks, canCommit ->
                val committed = commitSnapshot(target, reload, changedTracks, null, canCommit)
                if (committed != null) publishHistorySnapshot(committed)
                committed != null
            },
            onRestored = {
                historyState += 1
                session.updateStatus(session.missingAudioMessage() ?: if (undo) "Undo" else "Redo")
                projectOperations.saveStyleEdit(projectName, currentSnapshot(), session::updateStatus)
            },
        )
    }

    fun undo() = restoreHistory(undo = true)

    fun redo() = restoreHistory(undo = false)

    /** Refreshes the list of the saved projects. */
    fun refreshProjectList() {
        scope.launch(Dispatchers.IO) {
            projectList = projectStore.list()
        }
    }

    val projectEditor = object : ProjectOperationCoordinator.Editor {
        override fun beginResourceUpdate() = session.beginM5ResourceUpdate()

        override fun finishResourceUpdate(coherent: Boolean, replacedProject: Boolean) {
            session.finishM5ResourceUpdate(coherent, replacedProject)
            if (!coherent) timelineNeedsSync = true
        }

        override fun publishProjectContext(projectId: String, generation: Long) =
            session.publishM5ProjectContext(projectId, generation)

        override fun snapshot() = currentSnapshot()

        override suspend fun prepare(file: ProjectFile): ProjectFile? {
            val state = file.snapshot
            if (!session.validateTimelineRates(state.clips)) return null
            return withContext(Dispatchers.IO) {
                val resolved = presetStore.resolveProjectStyle(state) ?: return@withContext null
                file.copy(snapshot = resolved.copy(
                    tracks = state.tracks.ifEmpty { listOf(ProjectOperationCoordinator.defaultTrack()) },
                    clips = state.clips.map { it.copy(waveformPeaks = session.loadClipPeaks(it)) },
                ))
            }
        }

        override suspend fun commitReplacement(
            file: ProjectFile, generation: Long, canCommit: () -> Boolean,
        ): ProjectSnapshot? {
            val snapshot = file.snapshot
            return commitSnapshot(snapshot, true, snapshot.tracks, file.projectId to generation, canCommit)
        }

        override fun publish(file: ProjectFile, replacing: Boolean) {
            if (replacing) {
                val snapshot = file.snapshot
                publishStyle(snapshot)
                timelineNeedsSync = false
            }
            pitchLoader.cancel()
            projectId = file.projectId
            projectName = file.name
            clipOperations.replaceProject(file.snapshot.clips)
            session.pendingTake?.identity?.let { previous ->
                scope.launch { session.stopRecording(previous) }
            }
            voiceAnalysisError = null
            if (replacing) {
                tracks = file.snapshot.tracks
                tracks.firstOrNull { it.armed }?.let { session.selectedSource = it.input.toInputSource() }
                clips = file.snapshot.clips
                projectEditController.cancel()
                historyState += 1
                selectedClipId = null
                pendingTempoSnapshot = null
                session.setSpectrumTrackIndex(-1)
                eqSheetTrackId = null
                voiceAnalysis = file.snapshot.voiceAnalysis
            }
        }

        override fun status(message: String) {
            val missing = session.missingAudioMessage()
            session.updateStatus(if (missing == null) message else "$message · $missing")
        }
    }

    /** Opens a saved project and restores its clips into the engine. */
    fun openProject(id: String) {
        val request = projectOperations.begin()
        scope.launch {
            val opened = projectOperations.open(
                request, id, { withContext(Dispatchers.IO) { projectStore.load(it) } }, projectEditor,
            )
            if (opened) projectsDialogOpen = false
        }
    }

    // Cold start: the last active project is restored automatically.
    LaunchedEffect(Unit) {
        if (presetDeletion.recover() == PresetDeletion.Result.RecoveryRequired) {
            projectOperations.requirePresetRecovery()
            presetRecoveryRequired = true
            return@LaunchedEffect
        }
        projectOperations.publishInitialProject(projectEditor)
        val lastId = projectStore.lastProjectId()
        if (!lastId.isNullOrBlank()) {
            val request = projectOperations.begin()
            projectOperations.open(
                request, lastId, { withContext(Dispatchers.IO) { projectStore.load(it) } }, projectEditor,
            )
        }
        startupPending = false
    }

    // The current project is saved when the app goes to the background.
    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_STOP || event == Lifecycle.Event.ON_PAUSE) {
                editTimeline { persistProject() }
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    val completion = session.recordingCompletion.value
    val preview = session.recordingCompletion.preview(
        session.pendingTake, session.liveRecordingFrames, session.liveRecordingPeaks, clipOperations,
    )
    LaunchedEffect(completion) {
        val result = completion ?: return@LaunchedEffect
        val take = result.take
        if (result.error.isNotEmpty()) {
            val current = clipOperations.isCurrent(take.identity)
            if (clipOperations.discard(take.identity) && current) session.updateStatus(result.error)
        } else {
            val clip = take.clip(take.lengthFrames, emptyList())
            val peaks = if (clipOperations.isCurrent(take.identity)) session.loadClipPeaks(clip)
                else emptyList()
            if (commitNewClip(take.identity, clip.copy(waveformPeaks = peaks))) {
                session.updateStatus("Recording saved on Track ${take.trackId}: ${File(take.wavPath).name}")
            } else {
                discardUncommittedWav(take.identity, take.wavPath, "Recording could not be added to the current track")
            }
        }
        session.recordingCompletion.acknowledge(result)
    }

    fun updateTrack(trackId: Int, recordStep: Boolean = false, transform: (TrackUi) -> TrackUi) {
        val before = tracks.firstOrNull { it.id == trackId } ?: return
        val after = transform(before)
        if (after == before) return
        val playbackChanged = after.playbackStrip() != before.playbackStrip()
        if (playbackChanged && !session.updateTrackMix(after)) return
        val record = recordStep || after.role != before.role || after.m5KeysRole != before.m5KeysRole
        if (record) pushUndoStep()
        tracks = tracks.map { track -> if (track.id == trackId) after else track }
        if (after.role != before.role) voiceCalibration = voiceCalibration.forVocalClips(tracks, clips)
        if (record) persistProject()
    }

    // --- Spec 008: channel EQ / master limiter edits ---------------------------------

    /** Live EQ change of one track (drag): pushes to the engine instantly, no undo step. */
    fun updateTrackEq(trackId: Int, eq: ChannelEqUi) {
        if (tracks.none { it.id == trackId }) return
        tracks = tracks.map { track -> if (track.id == trackId) track.copy(eq = eq) else track }
        session.updateTrackEq(trackId, eq)
    }

    suspend fun updateTrackReverbSend(trackId: Int, send: Float) {
        val track = tracks.firstOrNull { it.id == trackId } ?: return
        val level = send.coerceIn(0f, 1f)
        if (track.reverbSend == level || !session.updateTrackReverbSend(trackId, level)) return
        tracks = tracks.map { if (it.id == trackId) it.copy(reverbSend = level) else it }
    }

    /** Committed EQ change (toggle / reset / double tap reset): one undo step at once. */
    fun commitTrackEq(trackId: Int, eq: ChannelEqUi) = editTimeline {
        val before = tracks.firstOrNull { it.id == trackId } ?: return@editTimeline
        if (before.eq == eq) return@editTimeline
        pushUndoStep()
        updateTrackEq(trackId, eq)
        persistProject()
    }

    /** Committed limiter change (toggle / reset): one undo step at once. */
    fun commitMasterLimiter(limiter: MasterLimiterUi) = editTimeline {
        if (session.masterLimiter == limiter) return@editTimeline
        pushUndoStep()
        session.updateMasterLimiter(limiter)
        persistProject()
    }

    // --- Spec 009: master reverb edits --------------------------------------------------

    /** Committed reverb change (toggle / preset / reset): one undo step at once. */
    fun commitMasterReverb(reverb: MasterReverbUi) = editTimeline {
        if (session.masterReverb == reverb) return@editTimeline
        pushUndoStep()
        session.updateMasterReverb(reverb)
        persistProject()
    }

    fun commitStyleIntensity(intensity: Float) = editTimeline {
        val clamped = intensity.coerceIn(0f, 2f)
        if (session.styleIntensity == clamped) return@editTimeline
        val before = currentSnapshot()
        if (!session.updateStyleIntensity(clamped)) return@editTimeline
        undoRedo.push(before)
        historyState += 1
        persistProject()
    }

    fun selectArmedTrack(trackId: Int) {
        val target = tracks.firstOrNull { it.id == trackId } ?: return
        val arm = !target.armed
        pushUndoStep()
        tracks = tracks.map { track ->
            track.copy(armed = arm && track.id == trackId)
        }
        if (arm) session.selectedSource = target.input.toInputSource()
        persistProject()
    }

    fun changeTrackInput(trackId: Int, input: TrackInput) = editTimeline {
        updateTrack(trackId, recordStep = true) { it.copy(input = input) }
        tracks.firstOrNull { it.id == trackId && it.armed }?.let { session.selectedSource = it.input.toInputSource() }
    }

    fun toggleTrackArm(trackId: Int) = editTimeline {
        selectArmedTrack(trackId)
    }

    fun toggleTrackMute(trackId: Int) = editTimeline {
        updateTrack(trackId, recordStep = true) { it.copy(muted = !it.muted) }
    }

    fun toggleTrackSolo(trackId: Int) = editTimeline {
        updateTrack(trackId, recordStep = true) { it.copy(solo = !it.solo) }
    }

    fun addTrack() = editTimeline {
        if (tracks.size >= MAX_TRACKS) {
            session.updateStatus("Track limit reached: $MAX_TRACKS tracks")
            return@editTimeline
        }
        val nextId = (tracks.maxOfOrNull { it.id } ?: 0) + 1
        val track = TrackUi(id = nextId, name = "Track $nextId")
        if (!session.updateTrackMix(track)) return@editTimeline
        pushUndoStep()
        tracks = tracks + track
        persistProject()
    }

    /** Live Move / Trim of a clip: one undo step for the whole gesture. */
    fun applyClipGeometry(
        clipId: Int,
        startFrame: Long,
        trimStartFrames: Long,
        lengthFrames: Long,
    ) = editTimeline {
        val current = clips.firstOrNull { it.id == clipId } ?: return@editTimeline
        if (current.startFrame == startFrame &&
            current.trimStartFrames == trimStartFrames &&
            current.lengthFrames == lengthFrames
        ) {
            return@editTimeline
        }
        val updated = current.copy(
            startFrame = startFrame,
            trimStartFrames = trimStartFrames,
            lengthFrames = lengthFrames,
        )
        withContext(NonCancellable) {
            var accepted = false
            session.withM5ResourceUpdate {
                accepted = session.updateTrackClipGeometry(updated.trackId, updated)
                true // The geometry setter rejects before publishing.
            }
            if (accepted) {
                pushUndoStep()
                clips = clips.map { if (it.id == clipId) updated else it }
                voiceCalibration = voiceCalibration.forVocalClips(tracks, clips)
                persistProject()
            }
        }
    }

    suspend fun commitClipLanes(next: List<ClipUi>, trackIds: List<Int>, selection: Int?): Boolean =
        withContext(NonCancellable) {
            var accepted = false
            val coherent = session.withM5ResourceUpdate {
                val before = clips
                val refreshCalibration = voiceCalibration.values.any {
                    it.trackId in trackIds && it.hasAdmissionEvidence
                }
                if (!trackIds.all { session.syncTrackClips(it, next, resourceUpdateOwned = true) }) {
                    val restored = trackIds.map {
                        session.syncTrackClips(it, before, resourceUpdateOwned = true)
                    }.all { it }
                    if (restored && refreshCalibration) {
                        session.commitVoiceCalibration(voiceCalibration.forVocalClips(tracks, before))?.let {
                            voiceCalibration = it
                        }
                    }
                    return@withM5ResourceUpdate restored
                }
                val admitted = if (refreshCalibration) {
                    session.commitVoiceCalibration(voiceCalibration.forVocalClips(tracks, next))
                } else null
                pushUndoStep()
                clips = next
                voiceCalibration = admitted ?: voiceCalibration.forVocalClips(tracks, next)
                selectedClipId = selection
                persistProject()
                accepted = true
                true
            }
            if (!coherent) timelineNeedsSync = true
            if (!accepted) session.updateStatus("The clip edit could not be applied")
            accepted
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
    ) = editTimeline {
        val clip = clips.firstOrNull { it.id == clipId } ?: return@editTimeline
        if (tracks.none { it.id == targetTrackId }) return@editTimeline
        val recordingTrackId = session.pendingTake?.trackId
        when (evaluateClipTrackMove(clips, clipId, targetTrackId, recordingTrackId)) {
            ClipTrackMoveStatus.OK -> Unit
            ClipTrackMoveStatus.SAME_TRACK, ClipTrackMoveStatus.NOT_FOUND -> return@editTimeline
            ClipTrackMoveStatus.TARGET_FULL -> {
                session.updateStatus(
                    "Дорожка $targetTrackId заполнена: $MAX_CLIPS_PER_TRACK клипов",
                )
                return@editTimeline
            }
            ClipTrackMoveStatus.RECORDING_TARGET -> {
                session.updateStatus("Дорожка $targetTrackId сейчас записывается")
                return@editTimeline
            }
        }
        val moved = clip.copy(
            trackId = targetTrackId,
            startFrame = startFrame.coerceAtLeast(0L),
            trimStartFrames = trimStartFrames.coerceAtLeast(0L),
            lengthFrames = lengthFrames,
        )
        if (commitClipLanes(clips.map { if (it.id == clipId) moved else it }, listOf(clip.trackId, targetTrackId), clipId)) {
            session.updateStatus("Клип перенесён на дорожку $targetTrackId")
        }
    }

    /** Splits the selected clip at the playhead. */
    fun splitSelectedClip() = editTimeline {
        val clip = clips.firstOrNull { it.id == selectedClipId }
        val playhead = snapshot.playheadFrames
        if (clip == null) {
            session.updateStatus("Select a clip before splitting")
            return@editTimeline
        }
        if (playhead <= clip.startFrame || playhead >= clip.startFrame + clip.lengthFrames) {
            session.updateStatus("Split needs the playhead inside the selected clip")
            return@editTimeline
        }
        val identity = clipOperations.reserve() ?: return@editTimeline
        if (!clipOperations.canCommit(identity, clip.trackId, clips)) {
            clipOperations.discard(identity)
            session.updateStatus("Track ${clip.trackId} is full")
            return@editTimeline
        }
        val leftFrames = playhead - clip.startFrame
        val rightFrames = clip.lengthFrames - leftFrames
        val left = clip.copy(lengthFrames = leftFrames)
        val right = clip.copy(
            id = identity.id,
            startFrame = playhead,
            lengthFrames = rightFrames,
            trimStartFrames = clip.trimStartFrames + leftFrames,
        )
        val index = clips.indexOfFirst { it.id == clip.id }
        val next = clips.toMutableList().apply {
            set(index, left)
            add(index + 1, right)
        }
        clipOperations.discard(identity) // The ID remains reserved monotonically even if the edit fails.
        if (commitClipLanes(next, listOf(clip.trackId), right.id)) {
            session.updateStatus("Clip split at ${snapshot.barBeatTick.format()}")
        }
    }

    /** Deletes the selected clip. */
    fun deleteSelectedClip() = editTimeline {
        val clip = clips.firstOrNull { it.id == selectedClipId }
        if (clip == null) {
            session.updateStatus("Select a clip before deleting")
            return@editTimeline
        }
        if (commitClipLanes(clips.filterNot { it.id == clip.id }, listOf(clip.trackId), null)) {
            session.updateStatus("Clip deleted")
        }
    }

    suspend fun syncTimelineIfNeeded(): Boolean =
        syncTimelineForPlayback(timelineNeedsSync, session::hasRestoredTimelineAudio) { repair ->
            withContext(NonCancellable) {
                session.syncTracks(tracks, clips, replaceProject = repair, resourceUpdateOwned = false).also {
                    timelineNeedsSync = !it
                }
            }
        }

    fun play(selectedClipStart: Long? = null) {
        val playbackRevision = session.timelinePlaybackRequests.capture()
        editTimeline {
            playTimeline(
                playing = session.snapshot.transportActive,
                selectedClipStart = selectedClipStart,
                stop = { session.stopTransport() },
                synchronizeIfNeeded = ::syncTimelineIfNeeded,
                isCurrent = { session.timelinePlaybackRequests.isCurrent(playbackRevision) },
                start = { session.startTransport(playbackRevision, it) },
            )
        }
    }

    fun stopPlayback() {
        session.timelinePlaybackRequests.invalidate()
        scope.launch { session.stopTransport() }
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

    if (presetRecoveryRequired || startupPending) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
            Text(if (presetRecoveryRequired) {
                "Библиотека пресетов требует восстановления. Перезапустите приложение."
            } else "Восстановление проекта…")
        }
        return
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
                onPlay = { play() },
                onStop = ::stopPlayback,
                onRecord = {
                    val pending = session.pendingTake
                    if (pending != null) {
                        scope.launch { session.stopRecording(pending.identity) }
                    } else {
                        editTimeline {
                            if (session.pendingTake != null || session.recordingCompletion.value != null) {
                                return@editTimeline
                            }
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
                                return@editTimeline
                            }
                            selectedClipId = null
                            if (!syncTimelineIfNeeded()) return@editTimeline
                            val identity = clipOperations.reserve() ?: return@editTimeline
                            if (!session.startRecording(target.id, target.input.toInputSource(), identity)) {
                                clipOperations.discard(identity)
                            }
                        }
                    }
                },
                onBpmClick = {
                    // A tap opens the full Tempo dialog (Tap Tempo + time signature).
                    editTimeline {
                        pendingTempoSnapshot = currentSnapshot()
                        bpmDialogOpen = true
                    }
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
                            editTimeline {
                                pushUndoStep()
                                session.updateBpm(v.toDouble())
                                persistProject()
                            }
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
                        projectGeneration = projectGeneration,
                        tracks = trackLevels,
                        clips = if (preview == null) clips else clips + preview,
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
                                        projectId = projectId,
                                        projectGeneration = projectGeneration,
                                        sourceVersion = "${clip.id}:${clip.wavPath}:${clip.totalFrames}",
                                    ),
                                    pitchAlgo,
                                )
                            }
                        },
                        onRedo = { redo() },
                        onSelectClip = { if (projectGeneration == projectOperations.generation) selectedClipId = it },
                        onClipGeometryChanged = { clipId, start, trim, length ->
                            if (projectGeneration == projectOperations.generation) {
                                applyClipGeometry(clipId, start, trim, length)
                            }
                        },
                        onMoveClipToTrack = { clipId, targetTrackId, start, trim, length ->
                            if (projectGeneration == projectOperations.generation) {
                                moveClipToTrack(clipId, targetTrackId, start, trim, length)
                            }
                        },
                        onSeekToFrame = { frame ->
                            // Ruler scrubbing: the native seek is lock-free, so the
                            // playhead follows the finger during playback as well.
                            session.seekToFrame(frame)
                        },
                        onZoomChange = { zoomDpPerBeat = it },
                        onAddTrack = { addTrack() },
                        onTrackInputChange = ::changeTrackInput,
                        onToggleArm = ::toggleTrackArm,
                        onToggleMute = ::toggleTrackMute,
                        onToggleSolo = ::toggleTrackSolo,
                    )

                    StudioTab.MIXER -> MixerScreen(
                        tracks = trackLevels,
                        masterPeakLeft = snapshot.masterPeakLeft,
                        masterPeakRight = snapshot.masterPeakRight,
                        masterGainReductionDb = snapshot.masterGainReductionDb,
                        masterGainDb = session.masterGainDb,
                        limiterEnabled = session.masterLimiter.enabled,
                        reverbEnabled = session.masterReverb.enabled,
                        onMasterGainChange = { gain -> editTimeline { session.updateMasterGainDb(gain) } },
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
                        onMixEditStart = { beginProjectEdit() },
                        onMixEditEnd = { endProjectEdit() },
                        onTrackInputChange = ::changeTrackInput,
                        onTrackRoleChange = { trackId, role ->
                            editTimeline { updateTrack(trackId) { it.copy(role = role) } }
                        },
                        onTrackM5KeysRoleChange = { trackId, role ->
                            editTimeline { updateTrack(trackId) { it.copy(m5KeysRole = role) } }
                        },
                        onToggleArm = ::toggleTrackArm,
                        onToggleMute = ::toggleTrackMute,
                        onToggleSolo = ::toggleTrackSolo,
                        onTrackGainChange = { trackId, db ->
                            editTimeline { updateTrack(trackId) { it.copy(gainDb = db) } }
                        },
                        onTrackPanChange = { trackId, pan ->
                            editTimeline { updateTrack(trackId) { it.copy(pan = pan) } }
                        },
                        onTrackReverbSendChange = { trackId, send ->
                            editTimeline { updateTrackReverbSend(trackId, send) }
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
            onBpmChange = { bpm -> editTimeline { session.updateBpm(bpm) } },
            onTimeSignatureChange = { numerator, denominator ->
                editTimeline { session.updateTimeSignature(numerator, denominator) }
            },
            onDismiss = {
                bpmDialogOpen = false
                editTimeline {
                    val pending = pendingTempoSnapshot
                    pendingTempoSnapshot = null
                    if (pending != null &&
                        (pending.bpm != session.bpm || pending.timeSignature != session.timeSignature)
                    ) {
                        undoRedo.push(pending)
                        historyState += 1
                        persistProject()
                        session.updateStatus("Tempo changed")
                    }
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
                onEqChange = { eq -> editTimeline { updateTrackEq(trackId, eq) } },
                onEditStart = { beginProjectEdit() },
                onEditEnd = { endProjectEdit() },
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
                reductionUpdateBlocks = snapshot.reductionUpdateBlocks,
                stylePresetName = appliedStylePresetName,
                unmaskingMode = appliedStylePreset?.unmaskingMode ?: "sidechain_dynamic",
                trackSolo = eqTrack.solo,
                onToggleSolo = { toggleTrackSolo(trackId) },
                styleIntensity = session.styleIntensity,
                onStyleIntensityChange = { value -> editTimeline { session.updateStyleIntensity(value) } },
                styleBypass = session.styleBypass,
                onToggleStyleBypass = { editTimeline { session.toggleStyleBypass() } },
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
            onLimiterChange = { limiter -> editTimeline { session.updateMasterLimiter(limiter) } },
            onEditStart = { beginProjectEdit() },
            onEditEnd = { endProjectEdit() },
            onCommit = { commitMasterLimiter(it) },
            onDismiss = { limiterDialogOpen = false },
            stylePresetName = appliedStylePresetName,
        )
    }

    if (reverbDialogOpen) {
        MasterReverbDialog(
            reverb = session.masterReverb,
            onReverbChange = { reverb -> editTimeline { session.updateMasterReverb(reverb) } },
            onEditStart = { beginProjectEdit() },
            onEditEnd = { endProjectEdit() },
            onCommit = { commitMasterReverb(it) },
            onDismiss = { reverbDialogOpen = false },
            stylePresetName = appliedStylePresetName,
        )
    }

    if (styleDialogOpen) {
        var error by remember { mutableStateOf<String?>(null) }
        var applying by remember { mutableStateOf(false) }
        var measuringRegister by remember { mutableStateOf<String?>(null) }
        val styleDialogScope = rememberCoroutineScope()
        val m5Status by session.m5Status.collectAsState()
        val factoryPresets = presetEntries.filter { it.factory }
        val selectedVocal = selectedVocalClip()
        LaunchedEffect(presetStore) {
            try {
                refreshStylePresets()
            } catch (failure: java.io.IOException) {
                error = failure.message ?: "Не удалось загрузить пресеты"
            } catch (failure: IllegalArgumentException) {
                error = failure.message ?: "Не удалось загрузить пресеты"
            }
        }
        fun applyStyle(closeOnSuccess: Boolean = false, edit: suspend () -> Boolean) {
            if (applying) return
            applying = true
            error = null
            styleDialogScope.launch {
                try {
                    if (!edit()) error = session.status
                    else if (closeOnSuccess) styleDialogOpen = false
                } catch (failure: CancellationException) {
                    throw failure
                } catch (failure: Exception) {
                    error = failure.message ?: "Стиль не применён"
                } finally {
                    applying = false
                }
            }
        }
        val hasKeys = tracks.any { it.role == com.daw.ui.studio.TrackRole.KEYS }
        // Spec 014: the preset whose expected formants fit the measured voice best.
        val recommendedPreset = com.daw.ui.studio.matchStylePreset(
            voiceAnalysis,
            factoryPresets.map { it.preset },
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
                            applyStyle(closeOnSuccess = true) { commitStyleEdit { it.withoutStylePreset() } }
                        },
                        enabled = !applying && (appliedStylePreset != null || m5Settings != M5StyleSettings()),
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
                    M5Panel(
                        settings = m5Settings,
                        acceptedConfiguration = session.acceptedM5Configuration,
                        status = m5Status,
                        transportRunning = snapshot.transportActive || snapshot.recordingActive,
                        applying = applying,
                        selectedVocalName = selectedVocal?.name,
                        measuredRegisters = voiceCalibration.forVocalClips(tracks, clips)
                            .filterValues { it.hasAdmissionEvidence }.keys,
                        measuringRegister = measuringRegister,
                        voiceSections = voiceSections,
                        onCalibrate = { profile ->
                            val chosen = selectedVocalClip()
                            val expected = session.configurationVersion()
                            if (chosen == null || expected == null || startupPending || timelineNeedsSync) {
                                error = "Калибровка недоступна: выбранный клип ещё не загружен в движок."
                            } else if (session.snapshot.transportActive || session.snapshot.recordingActive) {
                                error = "Остановите транспорт для калибровки."
                            } else {
                                applyStyle {
                                    measuringRegister = profile
                                    try {
                                        calibrateVoiceRegister(chosen, profile, expected)
                                    } finally {
                                        measuringRegister = null
                                    }
                                }
                            }
                        },
                        onApply = { settings, sections ->
                            applyStyle {
                                commitStyleEdit(requestM5 = true) { before ->
                                    before.copy(
                                        m5 = settings, voiceSections = sections,
                                        stylePreset = before.stylePreset?.let { preset ->
                                            preset.copy(
                                                m5 = settings,
                                                presetOrigin = if (settings == preset.m5) preset.presetOrigin else "user",
                                            )
                                        },
                                    )
                                }
                            }
                        },
                    )
                    factoryPresets.forEach { entry ->
                        val preset = entry.preset
                        val isApplied = appliedPresetId == entry.id
                        androidx.compose.material3.TextButton(
                            onClick = { applyStyle(closeOnSuccess = true) { applyLibraryPreset(entry) } },
                            enabled = !applying,
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("style_preset_${entry.id}"),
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
                    UserStylePresets(
                        store = presetStore,
                        entries = presetEntries.filterNot { it.factory },
                        appliedId = appliedPresetId,
                        currentStyle = { includeRoleMix -> currentSnapshot().styleForSave(includeRoleMix) },
                        canMeasure = selectedVocal != null && !voiceAnalysisBusy,
                        measure = { style ->
                            val run = selectedVocal?.let(voiceAnalysisOperation::start)
                            var measured: StylePreset? = null
                            if (run != null) {
                                voiceAnalysisOperation.analyze(run, { clips }, { analysis ->
                                    if (analysis?.hasFormants == true) measured = style.withMeasuredVoice(analysis)
                                }, autosave = {})
                            }
                            measured
                        },
                        apply = { check(applyLibraryPreset(it)) { session.status } },
                        delete = ::deleteStylePreset,
                        rename = ::renameStylePreset,
                        refresh = ::refreshStylePresets,
                    )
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
                val request = projectOperations.begin()
                scope.launch {
                    if (projectOperations.newProject(request, projectEditor, enqueueSave)) {
                        refreshProjectList()
                        projectsDialogOpen = false
                        session.updateStatus("New project")
                    }
                }
            },
            onSaveAs = { name ->
                val request = projectOperations.begin()
                scope.launch {
                    if (projectOperations.saveAs(request, name, projectEditor, enqueueSave)) {
                        refreshProjectList()
                        projectsDialogOpen = false
                    }
                }
            },
            onRename = { id, name ->
                scope.launch {
                    val renamed = withContext(Dispatchers.IO) { projectStore.rename(id, name) }
                    if (!renamed) {
                        session.updateStatus("Project could not be renamed")
                        return@launch
                    }
                    if (id == projectId) {
                        projectName = name
                        persistProject()
                    }
                }
                refreshProjectList()
            },
            onOpen = { id -> openProject(id) },
            onDelete = { id ->
                val request = projectOperations.begin()
                scope.launch {
                    projectOperations.delete(request, id, projectEditor,
                        { withContext(Dispatchers.IO) { projectStore.delete(it) } }, enqueueSave)
                    refreshProjectList()
                }
            },
            onDismiss = { projectsDialogOpen = false },
        )
    }

    if (exportDialogOpen) {
        fun exportWav(format: WavExportFormat, exportRange: ExportRangeUi, m4FallbackReason: M5PathStatus?) {
            val generation = projectOperations.generation
            if (exportInProgress || (m4FallbackReason != null && exportM4Offer != (generation to m4FallbackReason))) return
            exportInProgress = true
            exportResultText = null
            exportM4Offer = null
            scope.launch {
                val publication = session.exportPublication(coroutineContext.job, clipCommitMutex) {
                    !projectOperations.presetRecoveryRequired && generation == projectOperations.generation
                }
                val result = try {
                    session.exportMix(
                        ::currentSnapshot,
                        format.nativeValue,
                        exportRange,
                        publication,
                        m4FallbackReason = m4FallbackReason,
                    )
                } finally {
                    exportInProgress = false
                }
                if (generation != projectOperations.generation || !session.isReady) return@launch
                val processing = result.processing
                val reason = processing?.fallbackReason
                val offerM4 = m4FallbackReason == null && !result.ok && processing?.requested == ExportProcessing.M5 &&
                    processing.effective == ExportProcessing.None &&
                    (reason == M5PathStatus.Missing || reason == M5PathStatus.Unavailable)
                if (offerM4 && reason != null) exportM4Offer = generation to reason
                exportResultText = if (result.ok) {
                    val peakDb = if (result.peakLinear > 0.00001f) {
                        20f * log10(result.peakLinear)
                    } else {
                        -60f
                    }
                    buildString {
                        appendLine("Saved: ${result.location}")
                        appendLine("Duration: ${String.format(Locale.US, "%.2f s", result.durationSeconds)}")
                        append("Peak: ${String.format(Locale.US, "%.2f dBFS", peakDb)}")
                        when (processing?.effective) {
                            ExportProcessing.M5 -> {
                                append("\nProcessing: M5 · request ${processing.requestId}, ")
                                append("generation ${processing.generation}, configuration ${processing.effectiveConfigurationIdentity}")
                            }
                            ExportProcessing.M4 -> {
                                append("\nProcessing: M4")
                                if (processing.requested == ExportProcessing.M5) {
                                    append(" (selected fallback from M5: ${processing.fallbackReason})")
                                    append(" · configuration ${processing.effectiveConfigurationIdentity}")
                                }
                            }
                            else -> Unit
                        }
                        if (result.peakLinear > 1.0f) append("\nWarning: the mix clips above 0 dBFS.")
                    }
                } else if (offerM4) {
                    "${result.error}. You can export the M4 mix now, or wait for M5 preparation and retry. " +
                        "A deferred preparation may require stopping playback."
                } else {
                    "Export failed:\n${result.error}"
                }
            }
        }
        ExportWavDialog(
            onDismiss = {
                if (!exportInProgress) {
                    exportDialogOpen = false
                    exportResultText = null
                    exportM4Offer = null
                }
            },
            onExport = { format, range -> exportWav(format, range, m4FallbackReason = null) },
            isExporting = exportInProgress,
            resultText = exportResultText,
            onExportM4 = exportM4Offer?.takeIf { it.first == projectOperations.generation }?.let { (_, reason) ->
                { format, range -> exportWav(format, range, reason) }
            },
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
                        stopPlayback()
                    } else {
                        session.timelinePlaybackRequests.invalidate()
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
                onTogglePlayClip = { startFrame -> play(startFrame) },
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
