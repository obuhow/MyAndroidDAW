package com.daw.ui.studio

import android.content.SharedPreferences
import com.daw.ui.restoreHistory
import java.io.File
import java.io.IOException
import java.lang.reflect.Proxy
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.async
import kotlinx.coroutines.launch
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.job
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class ProjectStoreRevisionTest {
    @get:Rule val folder = TemporaryFolder()

    private fun store(root: File = folder.root): ProjectStore {
        val values = mutableMapOf<String, String>()
        val editor = Proxy.newProxyInstance(
            SharedPreferences.Editor::class.java.classLoader,
            arrayOf(SharedPreferences.Editor::class.java),
        ) { proxy, method, args ->
            when (method.name) {
                "putString" -> proxy.also { values[args[0] as String] = args[1] as String }
                "apply" -> null
                else -> error("Unexpected edit: ${method.name}")
            }
        }
        val preferences = Proxy.newProxyInstance(
            SharedPreferences::class.java.classLoader,
            arrayOf(SharedPreferences::class.java),
        ) { _, method, args ->
            when (method.name) {
                "getString" -> values[args[0]] ?: args[1]
                "edit" -> editor
                else -> error("Unexpected preference access: ${method.name}")
            }
        }
        return ProjectStore(root, preferences as SharedPreferences)
    }

    private fun snapshot(name: String) = ProjectSnapshot(
        tracks = listOf(TrackUi(id = 1, name = name)),
        clips = emptyList(),
        bpm = 120.0,
        timeSignature = TimeSignatureUi(4, 4),
        masterGainDb = 0f,
    )

    private inner class Editor(initial: ProjectFile) : ProjectOperationCoordinator.Editor {
        var current = initial
        var native = initial.snapshot
        var failPreparation = false
        var failTrackName: String? = null
        var failParameters = false
        var rejectsPreview = false
        var resourceUpdates = 0
        var afterTracks: suspend (String) -> Unit = {}
        var afterParameters: suspend () -> Unit = {}
        val commands = mutableListOf<String>()
        val messages = mutableListOf<String>()
        private var updatingResources = false
        private var projectContext: Triple<String, Long, ProjectSnapshot>? = null
        private var coherent = true
        var rejectHandoff = false
        fun captureContext() = projectContext.takeIf { !updatingResources && coherent }

        override fun beginResourceUpdate(): Boolean {
            check(!updatingResources)
            resourceUpdates++
            updatingResources = true
            return true
        }

        override fun finishResourceUpdate(coherent: Boolean, replacedProject: Boolean) {
            check(updatingResources)
            this.coherent = coherent && (replacedProject || this.coherent)
            updatingResources = false
        }

        override fun publishProjectContext(projectId: String, generation: Long): Boolean {
            check(updatingResources)
            if (rejectHandoff) return false
            projectContext = Triple(projectId, generation, native)
            return true
        }

        override fun snapshot() = current.snapshot
        override suspend fun prepare(file: ProjectFile) = file.takeUnless { failPreparation }
        override suspend fun commitReplacement(
            file: ProjectFile, generation: Long, canCommit: () -> Boolean,
        ): ProjectSnapshot? {
            if (rejectsPreview) return null
            val snapshot = file.snapshot
            val name = snapshot.tracks.single().name
            commands += "tracks:$name"
            afterTracks(name)
            if (!canCommit() || name == failTrackName) return null
            commands += "parameters:${snapshot.bpm}"
            if (failParameters || rejectHandoff) return null
            native = snapshot
            projectContext = Triple(file.projectId, generation, snapshot)
            coherent = true
            afterParameters()
            return snapshot
        }

        override fun publish(file: ProjectFile, replacing: Boolean) { current = file }
        override fun status(message: String) { messages += message }
    }

    @Test
    fun openAndUndoWithRejectedPreviewKeepTheCommittedResourceBoundary() = runBlocking {
        val flow = Lifecycle()
        val before = flow.editor.current
        val target = before.snapshot.copy(clips = listOf(flow.clip.copy(startFrame = 50)))
        flow.history.push(target)
        assertTrue(flow.store.save("B", "B", target))
        val generation = flow.operations.generation
        val context = flow.editor.captureContext()
        val resourceUpdates = flow.editor.resourceUpdates
        flow.editor.rejectsPreview = true
        assertFalse(flow.open("B"))
        restoreHistory(
            undo = true, history = flow.history, snapshot = flow.editor::snapshot,
            commit = { _, reload, _, _ ->
                assertTrue(reload)
                assertTrue(flow.editor.rejectsPreview)
                false
            },
            onRestored = { error("Rejected preview must not publish") },
        )
        assertEquals(resourceUpdates, flow.editor.resourceUpdates)
        assertEquals(context, flow.editor.captureContext())
        assertEquals(generation, flow.operations.generation)
        assertSame(before, flow.editor.current)
        assertEquals(before.snapshot, flow.editor.native)
        assertSame(target, flow.history.target(undo = true))
    }

    @Test
    fun concurrentProjectOpenLatestWins() = runBlocking {
        val store = store()
        val x = ProjectFile("X", "X", 0, snapshot("X"))
        val b = snapshot("B").copy(bpm = 140.0)
        assertTrue(store.save("A", "A", snapshot("A")))
        assertTrue(store.save("B", "B", b))
        store.setLastProjectId("X")
        val editor = Editor(x)
        val history = UndoRedoManager<ProjectSnapshot>()
        history.push(x.snapshot)
        history.push(x.snapshot)
        history.undo(x.snapshot)
        val operations = ProjectOperationCoordinator(store, Mutex(), history, "X")
        val started = CompletableDeferred<Unit>()
        val finishA = CompletableDeferred<Unit>()
        val requestA = operations.begin()
        val pendingA = async {
            operations.open(requestA, "A", {
                started.complete(Unit)
                finishA.await()
                store.load(it)
            }, editor)
        }
        started.await()
        assertTrue(operations.open(operations.begin(), "B", store::load, editor))
        finishA.complete(Unit)
        assertFalse(pendingA.await())
        assertEquals("B", editor.current.projectId)
        assertEquals(b, editor.current.snapshot)
        assertEquals(b, editor.native)
        assertEquals(listOf("tracks:B", "parameters:140.0"), editor.commands)
        assertEquals(Triple("B", 1L, b), editor.captureContext())
        assertEquals(1L, operations.generation)
        assertFalse(history.canUndo)
        assertFalse(history.canRedo)
        assertEquals("B", store.lastProjectId())
    }

    @Test
    fun reopeningActiveProjectWaitsForAdmittedStyleClearToSave() = runBlocking {
        val store = store()
        val preset = authoredM5Preset()
        val applied = snapshot("A").copy(stylePresetName = preset.presetName, stylePreset = preset)
        val cleared = applied.withoutStylePreset()
        assertTrue(store.save("A", "A", applied))
        val editor = Editor(ProjectFile("A", "A", 0, applied))
        val operations = ProjectOperationCoordinator(store, Mutex(), UndoRedoManager(), "A")
        val clearAdmitted = CompletableDeferred<Unit>()
        val finishClear = CompletableDeferred<Unit>()
        val clear = launch {
            operations.edit(operations.generation) {
                clearAdmitted.complete(Unit)
                finishClear.await()
                operations.saveStyleEdit("A", cleared, editor::status)
            }
        }
        clearAdmitted.await()
        var read = false
        val open = async(start = CoroutineStart.UNDISPATCHED) {
            operations.open(operations.begin(), "A", {
                read = true
                store.load(it)
            }, editor)
        }
        val readBeforeClear = read
        finishClear.complete(Unit)
        clear.join()
        assertTrue(open.await())
        assertFalse(readBeforeClear)
        assertEquals(cleared, editor.snapshot())
        assertEquals(cleared, store.load("A")?.snapshot)
    }

    @Test
    fun failedProjectOpenPreservesCurrentState() = runBlocking {
        val store = store()
        val x = ProjectFile("X", "X", 0, snapshot("X").copy(bpm = 90.0, styleIntensity = 1.6f))
        assertTrue(store.save("A", "A", snapshot("A")))
        store.setLastProjectId("X")
        val editor = Editor(x)
        val history = UndoRedoManager<ProjectSnapshot>()
        history.push(x.snapshot)
        val operations = ProjectOperationCoordinator(store, Mutex(), history, "X")
        operations.publishInitialProject(editor)
        editor.failPreparation = true
        assertFalse(operations.open(operations.begin(), "A", store::load, editor))
        assertEquals(Triple("X", 1L, x.snapshot), editor.captureContext())
        assertTrue(editor.commands.isEmpty())
        editor.failPreparation = false
        editor.failTrackName = "A"
        assertFalse(operations.open(operations.begin(), "A", store::load, editor))
        assertEquals(listOf("tracks:A"), editor.commands)
        assertEquals(x.snapshot, editor.native)
        assertEquals(Triple("X", 1L, x.snapshot), editor.captureContext())
        editor.commands.clear()
        editor.failTrackName = null
        editor.failParameters = true
        assertFalse(operations.open(operations.begin(), "A", store::load, editor))
        assertEquals(listOf("tracks:A", "parameters:120.0"), editor.commands)
        assertEquals(x.snapshot, editor.native)
        assertEquals(Triple("X", 1L, x.snapshot), editor.captureContext())
        assertEquals(x, editor.current)
        assertEquals(1L, operations.generation)
        assertTrue(history.canUndo)
        assertEquals("X", store.lastProjectId())
    }

    @Test
    fun m5ProjectRoundTripsThroughSaveAndNewStoreWithoutPreparedData() {
        val store = store()
        val preset = authoredM5Preset()
        val state = snapshot("Vocal").copy(
            presetId = "stable-id", stylePresetName = preset.presetName, stylePreset = preset,
            m5 = preset.m5.copy(keysTailReturn = preset.m5.keysTailReturn.copy(enabled = false)),
            styleIntensity = 1.4f,
        )
        assertTrue(store.save("A", "Adaptive", state))
        val reopened = requireNotNull(store().load("A"))
        assertEquals(state, reopened.snapshot)
        val manifest = JSONObject(File(folder.root, "A/project.json").readText())
        assertEquals(1, manifest.getInt("schemaVersion"))
        assertEquals(AdaptiveAcousticsJson.keys, manifest.getJSONObject("m5").keys().asSequence().toSet())
        for (key in listOf("m5Status", "requestId", "bundle", "effectiveStreams", "effectiveLatencySamples", "cachePath")) {
            assertFalse(manifest.has(key))
            assertFalse(manifest.getJSONObject("m5").has(key))
        }
        manifest.getJSONObject("m5").getJSONObject("keysTailReturn").put("holdMs", 42)
        File(folder.root, "A/project.json").writeText(manifest.toString())
        assertNull(store().load("A"))
    }

    @Test
    fun rejectedM5ProjectHandoffDoesNotPublishOrClearHistory() = runBlocking {
        val store = store()
        val initial = ProjectFile("X", "X", 0, snapshot("X"))
        val editor = Editor(initial)
        val history = UndoRedoManager<ProjectSnapshot>().apply { push(initial.snapshot) }
        val operations = ProjectOperationCoordinator(store, Mutex(), history, "X")
        operations.publishInitialProject(editor)
        store.setLastProjectId(initial.projectId)
        val preset = authoredM5Preset()
        assertTrue(store.save("A", "Adaptive", snapshot("A").copy(m5 = preset.m5, stylePreset = preset)))
        editor.rejectHandoff = true
        assertFalse(operations.open(operations.begin(), "A", store::load, editor))
        assertEquals(initial, editor.current)
        assertEquals(initial.snapshot, editor.native)
        assertEquals(Triple("X", 1L, initial.snapshot), editor.captureContext())
        assertEquals("X", store.lastProjectId())
        assertTrue(history.canUndo)
    }

    @Test
    fun m5ReplacementPublishesWhenCancelledAfterNativeAcknowledgement() = runBlocking {
        val store = store()
        val initial = ProjectFile("X", "X", 0, snapshot("X"))
        val editor = Editor(initial)
        val history = UndoRedoManager<ProjectSnapshot>().apply { push(initial.snapshot) }
        val operations = ProjectOperationCoordinator(store, Mutex(), history, "X")
        operations.publishInitialProject(editor)
        store.setLastProjectId(initial.projectId)
        val preset = authoredM5Preset()
        assertTrue(store.save("A", "Adaptive", snapshot("A").copy(m5 = preset.m5, stylePreset = preset)))
        val acknowledged = CompletableDeferred<Unit>()
        val resume = CompletableDeferred<Unit>()
        editor.afterParameters = {
            if (editor.native.m5.adaptiveAcoustics.enabled) {
                acknowledged.complete(Unit)
                resume.await()
            }
        }
        val request = operations.begin()
        val open = launch { operations.open(request, "A", store::load, editor) }
        acknowledged.await()
        assertEquals(initial, editor.current)
        open.cancel()
        resume.complete(Unit)
        open.join()
        assertEquals("A", editor.current.projectId)
        assertEquals(editor.current.snapshot, editor.native)
        assertEquals(Triple("A", 2L, editor.native), editor.captureContext())
        assertEquals("A", store.lastProjectId())
        assertFalse(history.canUndo)
    }

    @Test
    fun supersededOpenLeavesNativeUntouchedBeforeLatestCommit() = runBlocking {
        val store = store()
        val editor = Editor(ProjectFile("X", "X", 0, snapshot("X")))
        assertTrue(store.save("A", "A", snapshot("A")))
        assertTrue(store.save("B", "B", snapshot("B")))
        val operations = ProjectOperationCoordinator(store, Mutex(), UndoRedoManager(), "X")
        val partial = CompletableDeferred<Unit>()
        val continueA = CompletableDeferred<Unit>()
        editor.afterTracks = { name ->
            if (name == "A") {
                partial.complete(Unit)
                continueA.await()
            }
        }
        val requestA = operations.begin()
        val a = async { operations.open(requestA, "A", store::load, editor) }
        partial.await()
        assertEquals("X", editor.current.projectId)
        assertEquals("X", editor.native.tracks.single().name)
        assertNull(editor.captureContext())
        val requestB = operations.begin()
        val loadedB = CompletableDeferred<Unit>()
        val b = async {
            operations.open(requestB, "B", { store.load(it).also { loadedB.complete(Unit) } }, editor)
        }
        loadedB.await()
        assertEquals(listOf("tracks:A"), editor.commands)
        continueA.complete(Unit)
        assertFalse(a.await())
        assertTrue(b.await())
        assertEquals(listOf("tracks:A", "tracks:B", "parameters:120.0"), editor.commands)
        assertEquals("B", editor.current.projectId)
        assertEquals(editor.current.snapshot, editor.native)
        assertEquals(Triple("B", 1L, editor.current.snapshot), editor.captureContext())
        assertEquals(1L, operations.generation)
        assertEquals("B", store.lastProjectId())
    }

    private inner class Lifecycle(root: File = folder.root) {
        val store = store(root)
        val wav = File.createTempFile("user-", ".wav", folder.root).apply { writeText("user audio") }
        val clip = ClipUi(id = 1, trackId = 1, name = "Voice", startFrame = 0, lengthFrames = 480,
            wavPath = wav.path)
        val styled = snapshot("Vocal").copy(
            clips = listOf(clip),
            bpm = 91.0,
            timeSignature = TimeSignatureUi(3, 4),
            masterGainDb = -8f,
            masterLimiter = MasterLimiterUi(enabled = true),
            masterReverb = MasterReverbUi(enabled = true),
            stylePresetName = "Warm",
            styleIntensity = 1.7f,
            voiceAnalysis = VoiceAnalysisUi("1", 48000, listOf(700f, 1200f), true, true, false),
            tracks = listOf(TrackUi(1, "Vocal", eq = ChannelEqUi(enabled = true), role = TrackRole.VOCAL)),
        )
        val editor = Editor(ProjectFile("A", "A", 0, styled))
        val history = UndoRedoManager<ProjectSnapshot>()
        val commitMutex = Mutex()
        val operations = ProjectOperationCoordinator(store, commitMutex, history, "A")
        val pending = mutableListOf<ProjectOperationCoordinator.SaveRequest>()
        val enqueue: (ProjectOperationCoordinator.SaveRequest) -> Unit = { pending.add(it) }

        fun save(request: ProjectOperationCoordinator.SaveRequest): Boolean {
            val saved = operations.writeSave(request)
            operations.finishSave(request, saved, editor::status)
            return saved
        }

        fun activeSave() = operations.reserveSave(editor.current.name, editor.snapshot())

        suspend fun open(id: String) = operations.open(operations.begin(), id, store::load, editor)

        suspend fun addTrack(generation: Long) = operations.edit(generation) {
            val before = editor.snapshot()
            val next = before.copy(tracks = before.tracks + TrackUi(2, "Added"))
            history.push(before)
            editor.native = editor.native.copy(tracks = next.tracks)
            editor.current = editor.current.copy(snapshot = next)
            enqueue(activeSave())
        }
    }

    @Test
    fun sameProjectOpenWaitingBehindUndoAndRedoReadsTheRestoredManifest() = runBlocking {
        withTimeout(5_000) {
            for (undo in listOf(true, false)) {
                val root = folder.newFolder()
                val flow = Lifecycle(root)
                val before = flow.styled
                val target = before.copy(bpm = 96.0)
                assertTrue(store(root).save("A", "A", before))
                if (undo) {
                    flow.history.push(target)
                } else {
                    flow.history.push(before)
                    assertSame(before, flow.history.undo(target))
                }
                val entered = CompletableDeferred<Unit>()
                val resume = CompletableDeferred<Unit>()
                val restore = launch {
                    flow.operations.edit(flow.operations.generation) {
                        restoreHistory(undo, flow.history, flow.editor::snapshot,
                            commit = { state, _, _, _ ->
                                entered.complete(Unit)
                                resume.await()
                                flow.editor.native = state
                                flow.editor.current = flow.editor.current.copy(snapshot = state)
                                true
                            },
                            onRestored = { flow.enqueue(flow.activeSave()) },
                        )
                    }
                }
                entered.await()
                val open = async(start = CoroutineStart.UNDISPATCHED) { flow.open("A") }
                assertFalse(open.isCompleted)
                resume.complete(Unit)
                restore.join()
                assertTrue(open.await())
                assertEquals(target, flow.editor.snapshot())
                assertEquals(target, flow.editor.native)
                assertEquals(target, store(root).load("A")?.snapshot)
                assertFalse(flow.history.canUndo)
                assertFalse(flow.history.canRedo)
            }
        }
    }

    @Test
    fun suspendedUndoAndRedoOwnTheCapturedEntryUntilQueuedAddTrackCanRun() = runBlocking {
        withTimeout(5_000) {
            for (undo in listOf(true, false)) {
                val root = folder.newFolder("direction-$undo")
                val flow = Lifecycle(root)
                val before = flow.styled
                val selected = before.copy(clips = listOf(flow.clip.copy(startFrame = 20)))
                val older = before.copy(bpm = 80.0)
                if (undo) {
                    flow.history.push(older)
                    flow.history.push(selected)
                } else {
                    flow.history.push(before)
                    assertSame(before, flow.history.undo(selected))
                }
                val entered = CompletableDeferred<Unit>()
                val resume = CompletableDeferred<Unit>()
                val generation = flow.operations.generation
                val restore = launch {
                    flow.operations.edit(generation) {
                        restoreHistory(
                            undo, flow.history, flow.editor::snapshot,
                            commit = { it, reload, _, canCommit ->
                                assertSame(selected, it)
                                assertTrue(reload)
                                entered.complete(Unit)
                                resume.await()
                                check(canCommit())
                                flow.editor.native = it
                                flow.editor.current = flow.editor.current.copy(snapshot = it)
                                true
                            },
                            onRestored = {
                                assertSame(selected, flow.editor.snapshot())
                                assertEquals(if (undo) 1 else 0, flow.history.redoSteps)
                                assertSame(before, flow.history.target(undo = !undo))
                                flow.enqueue(flow.activeSave())
                            },
                        )
                    }
                }
                entered.await()
                val add = launch(start = CoroutineStart.UNDISPATCHED) { flow.addTrack(generation) }
                try {
                    assertFalse(add.isCompleted)
                    assertSame(before, flow.editor.snapshot())
                    assertTrue(flow.pending.isEmpty())
                } finally {
                    resume.complete(Unit)
                }
                restore.join()
                add.join()
                assertEquals(2, flow.pending.size)
                assertSame(selected, flow.pending.first().snapshot)
                assertSame(selected, flow.history.target(undo = true))
                assertFalse(flow.history.canRedo)
                assertEquals(flow.editor.snapshot(), flow.editor.native)
                assertFalse(flow.save(flow.pending.first()))
                assertTrue(flow.save(flow.pending.last()))
                assertEquals(flow.editor.snapshot(), store(root).load("A")?.snapshot)
            }
        }
    }

    @Test
    fun lateUndoOrRedoRejectionLeavesNativeAndPersistenceUntouched() = runBlocking {
        withTimeout(5_000) {
            val cases = listOf(true to false, true to true, false to false, false to true)
            for ((undo, cancel) in cases) {
                val flow = Lifecycle(folder.newFolder("undo-$undo-cancel-$cancel"))
                val before = flow.styled
                val target = before.copy(clips = listOf(flow.clip.copy(startFrame = 20)))
                assertTrue(flow.save(flow.activeSave()))
                if (undo) flow.history.push(target)
                else {
                    flow.history.push(before)
                    assertSame(before, flow.history.undo(target))
                }
                val entered = CompletableDeferred<Unit>()
                val resume = CompletableDeferred<Unit>()
                val generation = flow.operations.generation
                var parameterCalls = 0
                val restore = launch {
                    flow.operations.edit(generation) {
                        restoreHistory(
                            undo, flow.history, flow.editor::snapshot,
                            commit = { selected, reload, _, canCommit ->
                                assertSame(target, selected)
                                assertTrue(reload)
                                entered.complete(Unit)
                                resume.await()
                                if (canCommit()) parameterCalls++
                                false
                            },
                            onRestored = { error("Rejected/cancelled restore must not autosave") },
                        )
                        assertSame(target, flow.history.target(undo))
                        assertEquals(before, flow.editor.native)
                        assertEquals(before, flow.store.load("A")?.snapshot)
                        assertTrue(flow.pending.isEmpty())
                    }
                }
                entered.await()
                val add = launch(start = CoroutineStart.UNDISPATCHED) { flow.addTrack(generation) }
                try {
                    if (cancel) restore.cancel()
                    assertFalse(add.isCompleted)
                    assertSame(target, flow.history.target(undo))
                } finally {
                    resume.complete(Unit)
                }
                restore.join()
                add.join()
                assertEquals(if (cancel) 0 else 1, parameterCalls)
                assertSame(before, flow.history.target(undo = true))
                assertFalse(flow.history.canRedo)
                assertEquals(flow.editor.snapshot(), flow.editor.native)
                assertTrue(flow.save(flow.pending.single()))
                assertEquals(flow.editor.snapshot(), flow.store.load("A")?.snapshot)
            }
        }
    }

    @Test
    fun addAndPlayWaitForOpenCommitOrRollback() = runBlocking {
        withTimeout(5_000) {
            for (outcome in listOf("success", "failed", "cancelled", "superseded")) {
                val flow = Lifecycle(folder.newFolder(outcome))
                assertTrue(flow.store.save("B", "B", snapshot("B")))
                val entered = CompletableDeferred<Unit>()
                val resume = CompletableDeferred<Unit>()
                flow.editor.afterTracks = { name ->
                    if (name == "B") {
                        entered.complete(Unit)
                        resume.await()
                    }
                }
                if (outcome == "failed") flow.editor.failTrackName = "B"
                val open = async { flow.open("B") }
                entered.await()
                val generation = flow.operations.generation
                val add = launch(start = CoroutineStart.UNDISPATCHED) { flow.addTrack(generation) }
                var played: ProjectSnapshot? = null
                val play = launch(start = CoroutineStart.UNDISPATCHED) {
                    flow.operations.edit(generation) {
                        playTimeline(false, null, stop = {}, synchronizeIfNeeded = { true }) {
                            played = flow.editor.native
                        }
                    }
                }
                val lifecycle = EngineLifecycle(create = { 42 }, destroy = {})
                lifecycle.initialize()
                val export = async(start = CoroutineStart.UNDISPATCHED) {
                    ExportPublication(lifecycle, flow.commitMutex, {
                        flow.operations.isCurrent("A", generation)
                    }, coroutineContext.job).capture {
                        assertEquals(flow.editor.snapshot(), flow.editor.native)
                        flow.editor.snapshot()
                    }
                }
                try {
                    if (outcome == "cancelled") open.cancel()
                    if (outcome == "superseded") flow.operations.begin()
                    assertFalse(add.isCompleted)
                    assertFalse(play.isCompleted)
                    assertFalse(export.isCompleted)
                    assertEquals("A", flow.editor.current.projectId)
                    assertEquals(flow.styled, flow.editor.native)
                } finally {
                    resume.complete(Unit)
                }
                if (outcome == "cancelled") open.join() else assertEquals(outcome == "success", open.await())
                add.join()
                play.join()
                val captured = export.await()
                lifecycle.release()
                assertEquals(flow.editor.snapshot(), flow.editor.native)
                if (outcome == "success") {
                    assertEquals("B", flow.editor.current.projectId)
                    assertTrue(flow.pending.isEmpty())
                    assertNull(played)
                    assertNull(captured)
                    assertTrue(flow.save(flow.activeSave()))
                } else {
                    assertEquals("A", flow.editor.current.projectId)
                    assertEquals(flow.editor.snapshot(), played)
                    assertEquals(flow.editor.snapshot(), captured)
                    assertTrue(flow.save(flow.pending.single()))
                }
                assertEquals(flow.editor.snapshot(), flow.store.load(flow.editor.current.projectId)?.snapshot)
            }
        }
    }

    @Test
    fun missingUnreadableAndMalformedLibraryEntriesPreserveEmbeddedStyleAcrossRestartAndSave() {
        for (failure in listOf("missing", "unreadable", "malformed", "deleted")) {
            val root = folder.newFolder(failure)
            val directory = File(root, "presets")
            val library = styleLibrary(directory)
            val entry = library.create("Embedded", authoredM5Preset())
            val savedM5 = entry.preset.m5.copy(keysTailReturn = PresetKeysTailReturn())
            val saved = snapshot("Vocal").copy(
                presetId = entry.id, stylePresetName = entry.preset.presetName,
                stylePreset = entry.preset, m5 = savedM5,
            )
            assertTrue(store(root).save("A", "Style", saved))
            val path = File(directory, "${entry.id}.json")
            when (failure) {
                "missing" -> assertTrue(path.delete())
                "unreadable" -> {
                    assertTrue(path.delete())
                    assertTrue(path.mkdir())
                }
                "malformed" -> path.writeText("""{"schemaVersion":5,"style":[] }""")
                "deleted" -> library.delete(entry.id)
            }
            val restarted = store(root)
            val reopened = restarted.load("A")!!.snapshot
            val resolved = styleLibrary(directory).resolveProjectStyle(reopened)
            assertEquals(if (failure == "deleted") saved.withoutStylePreset() else saved, resolved)
            assertTrue(restarted.save("A", "Style", requireNotNull(resolved)))
            assertEquals(resolved, store(root).load("A")?.snapshot)
        }
    }

    @Test
    fun appliedPresetDeletionRequiresClearAndDiskFailurePreservesTheEntryOnReopen() = runBlocking {
        val root = folder.newFolder("delete")
        val directory = File(root, "presets")
        val library = styleLibrary(directory)
        val entry = library.create("Active", authoredM5Preset())
        val applied = snapshot("Vocal").copy(
            presetId = entry.id, stylePresetName = entry.preset.presetName, stylePreset = entry.preset,
            m5 = entry.preset.m5,
        )
        assertTrue(store(root).save("A", "Style", applied))
        assertFalse(commitStyleDialogEdit(applied, applied.withoutStylePreset(), apply = { false },
            commit = { _, _ -> error("Rejected native clear must not publish") }))
        assertThrows(IllegalArgumentException::class.java) { library.delete(entry.id, applied.presetId) }
        val blockedDeletion = File(directory, "${entry.id}.deleted").apply {
            assertTrue(mkdir())
            File(this, "block").writeText("block rename")
        }
        assertThrows(IOException::class.java) { library.delete(entry.id) }
        val reopened = { styleLibrary(directory).resolveProjectStyle(store(root).load("A")!!.snapshot) }
        assertEquals(applied, reopened())
        assertEquals(entry, library.resolve(entry.id, null))
        assertTrue(File(blockedDeletion, "block").delete())
        assertTrue(blockedDeletion.delete())
        library.delete(entry.id)
        assertEquals(applied.withoutStylePreset(), reopened())
    }

    private class SimulatedProcessDeath : Error()

    @Test
    fun presetDeletionReconstructsFromBothSidesOfCommitAndRetriesEachDurablePhase() = runBlocking {
        for (point in PresetDeletion.Point.entries) {
            val root = folder.newFolder("recovery-$point")
            val library = styleLibrary(File(root, "presets"))
            val store = store(root)
            val entry = library.create("Applied", authoredM5Preset())
            val applied = snapshot("Vocal").copy(
                presetId = entry.id, stylePresetName = entry.preset.presetName,
                stylePreset = entry.preset, m5 = entry.preset.m5,
            )
            val cleared = applied.withoutStylePreset()
            assertTrue(store.save("A", "Style", applied))
            var effective = applied
            var history = applied
            val interrupted = PresetDeletion(library, store) { if (it == point) throw SimulatedProcessDeath() }
            try {
                interrupted.delete(entry.id, { store.preparePresetRemoval("A", "Style", cleared) },
                    canApply = { true }, apply = { effective = cleared; true },
                    restore = { error("A dead process cannot restore native state") }, publish = { history = cleared })
                error("Fault $point did not fire")
            } catch (_: SimulatedProcessDeath) {
                // A fresh host instance observes the rename even if the previous
                // process stopped before the directory sync was acknowledged.
                val committed = point >= PresetDeletion.Point.Renamed
                assertEquals(committed, library.deletionCommitted(entry.id))
                assertEquals(point != PresetDeletion.Point.BeforeIntent, File(library.directory, ".preset-deletion").isFile)
                assertEquals(if (point >= PresetDeletion.Point.BeforeCommit) cleared else applied, effective)
                assertEquals(if (point == PresetDeletion.Point.Finalize) cleared else applied, history)
                assertEquals(if (point >= PresetDeletion.Point.ManifestRenamed) cleared else applied,
                    store.load("A")!!.snapshot)
                if (committed) {
                    val cannotWrite = PresetDeletion(styleLibrary(library.directory), store(root)) {
                        if (it == PresetDeletion.Point.Project) throw IOException("project failure")
                    }
                    assertEquals(PresetDeletion.Result.RecoveryRequired, cannotWrite.recover())
                    assertTrue(File(library.directory, ".preset-deletion").isFile)
                }
                repeat(2) {
                    val freshLibrary = styleLibrary(library.directory)
                    val freshStore = store(root)
                    assertEquals(PresetDeletion.Result.Completed, PresetDeletion(freshLibrary, freshStore).recover())
                    assertFalse(File(library.directory, ".preset-deletion").exists())
                    assertEquals(!committed, freshLibrary.resolve(entry.id, null) != null)
                    val expected = if (committed) cleared else applied
                    assertEquals(expected, freshStore.load("A")!!.snapshot)
                    assertEquals(expected, freshLibrary.resolveProjectStyle(freshStore.load("A")!!.snapshot))
                }
            }
        }
    }

    @Test
    fun appliedPresetDeletionOrdersAutosaveAndEditorReadsAcrossCommitAndRecoveryGate() = runBlocking {
        withTimeout(5_000) {
            for (failure in listOf(null, PresetDeletion.Point.Renamed, PresetDeletion.Point.Project,
                PresetDeletion.Point.ManifestRenamed)) {
                val root = folder.newFolder("isolated-deletion-$failure")
                val flow = Lifecycle(root)
                val library = styleLibrary(File(root, "presets"))
                val entry = library.create("Applied", authoredM5Preset())
                val applied = flow.styled.copy(presetId = entry.id, stylePresetName = entry.preset.presetName,
                    stylePreset = entry.preset, m5 = entry.preset.m5)
                val cleared = applied.withoutStylePreset()
                assertTrue(flow.store.save("A", "Style", applied))
                var published = applied
                flow.history.push(applied)
                val autosave = flow.operations.reserveSave("Style", applied)
                val generation = flow.operations.generation
                val applying = CompletableDeferred<Unit>()
                val resume = CompletableDeferred<Unit>()
                val transaction = PresetDeletion(library, flow.store) {
                    if (it == failure) throw IOException("preset deletion interrupted at $failure")
                }
                val delete = async {
                    flow.operations.deletePreset(generation) { caller ->
                        transaction.delete(entry.id, { flow.store.preparePresetRemoval("A", "Style", cleared) },
                            canApply = { true }, apply = { applying.complete(Unit); resume.await(); true },
                            restore = { error("No precommit failure expected") },
                            publish = { published = cleared; flow.history.rewrite { cleared } }, caller = caller)
                    }
                }
                applying.await()
                val queued = async(start = CoroutineStart.UNDISPATCHED) { flow.operations.writeQueuedSave(autosave) }
                var observed: ProjectSnapshot? = null
                val edit = launch(start = CoroutineStart.UNDISPATCHED) {
                    flow.operations.edit(generation) { observed = published }
                }
                var admittedClips = 0
                val clipCompletions = List(2) {
                    async(start = CoroutineStart.UNDISPATCHED) {
                        flow.operations.commitClip {
                            ++admittedClips
                            true
                        }
                    }
                }
                try {
                    assertFalse(queued.isCompleted)
                    assertFalse(edit.isCompleted)
                    assertTrue(clipCompletions.none { it.isCompleted })
                } finally {
                    resume.complete(Unit)
                }
                assertEquals(if (failure == null) PresetDeletion.Result.Completed
                    else PresetDeletion.Result.RecoveryRequired, delete.await())
                assertNull(queued.await())
                edit.join()
                clipCompletions.forEach { assertEquals(failure == null, it.await()) }
                assertEquals(if (failure == null) 2 else 0, admittedClips)
                assertEquals(if (failure == null) cleared else null, observed)
                assertEquals(if (failure == null) cleared else applied, flow.history.target(undo = true))
                val fresh = store(root)
                assertEquals(PresetDeletion.Result.Completed,
                    PresetDeletion(styleLibrary(library.directory), fresh).recover())
                assertEquals(cleared, fresh.load("A")!!.snapshot)
            }
        }
    }

    @Test
    fun manifestSyncDoesNotHoldTheSaveRevisionMonitor() = runBlocking {
        withTimeout(5_000) {
            val store = store()
            val before = snapshot("Applied")
            val after = snapshot("Cleared")
            assertTrue(store.save("A", "Project", before))
            val prepared = store.preparePresetRemoval("A", "Project", after)
            val renamed = CompletableDeferred<Unit>()
            val sync = CountDownLatch(1)
            val install = async(Dispatchers.IO) {
                store.installPresetRemoval(prepared) {
                    renamed.complete(Unit)
                    check(sync.await(4, TimeUnit.SECONDS))
                }
            }
            renamed.await()
            val competing = async(Dispatchers.IO) {
                val revision = store.reserveSave("A")
                assertFalse(store.commitReservedSave("A", "Project", before, revision))
                assertFalse(store.rename("A", "Competing"))
                assertFalse(store.delete("A"))
                revision
            }
            val reserved = try {
                withTimeout(2_000) { competing.await() }
            } finally {
                sync.countDown()
            }
            install.await()
            assertFalse(store.commitReservedSave("A", "Project", before, reserved))
            assertEquals(after, store.load("A")!!.snapshot)
        }
    }

    @Test
    fun presetDeletionOrdersPlayExportOpenAndCompetingDeletionDuringRetirement() = runBlocking {
        withTimeout(5_000) {
            for (retire in listOf(false, true)) {
                val root = folder.newFolder("deletion-retirement-$retire")
                val flow = Lifecycle(root)
                val library = styleLibrary(File(root, "presets"))
                val entry = library.create("Applied", authoredM5Preset())
                val other = library.create("Other", authoredM5Preset())
                val before = flow.styled.copy(presetId = entry.id, stylePreset = entry.preset)
                val after = before.withoutStylePreset()
                assertTrue(flow.store.save("A", "A", before))
                val lifecycle = EngineLifecycle(create = { 1L }, destroy = {})
                lifecycle.initialize()
                val generation = flow.operations.generation
                val export = ExportPublication(lifecycle, flow.commitMutex, {
                    flow.operations.isCurrent("A", generation) && !flow.operations.presetRecoveryRequired
                }, coroutineContext.job)
                var effective = before
                var published = before
                val pin = export.capture { effective }
                val beforeRename = CompletableDeferred<Unit>()
                val resume = CountDownLatch(1)
                val tx = PresetDeletion(library, flow.store) {
                    if (it == PresetDeletion.Point.BeforeCommit) {
                        beforeRename.complete(Unit)
                        check(resume.await(4, TimeUnit.SECONDS))
                    }
                }
                val owner = async {
                    flow.operations.deletePreset(generation) { caller ->
                        tx.delete(entry.id, { flow.store.preparePresetRemoval("A", "A", after) },
                            canApply = { lifecycle.readyToken() != 0L },
                            apply = { effective = after; true },
                            canCommit = { lifecycle.readyToken() != 0L },
                            restore = { false }, publish = { published = after }, caller = caller)
                    }
                }
                beforeRename.await()
                val play = async(start = CoroutineStart.UNDISPATCHED) {
                    var started: ProjectSnapshot? = null
                    flow.operations.edit(generation) {
                        playTimeline(false, null, stop = {}, synchronizeIfNeeded = { true },
                            start = { started = published })
                    }
                    started
                }
                val capture = async(start = CoroutineStart.UNDISPATCHED) { export.capture { effective } }
                val competing = async(start = CoroutineStart.UNDISPATCHED) {
                    flow.operations.deletePreset(generation) { caller ->
                        tx.delete(other.id, { null }, canApply = { true }, apply = { true },
                            restore = { false }, publish = {}, caller = caller)
                    }
                }
                val open = async(start = CoroutineStart.UNDISPATCHED) { flow.open("A") }
                val fresh = store(root)
                val recover = async(start = CoroutineStart.UNDISPATCHED) {
                    PresetDeletion(styleLibrary(library.directory), fresh).recover()
                }
                try {
                    listOf(play, capture, competing, open, recover).forEach { assertFalse(it.isCompleted) }
                    if (retire) lifecycle.release()
                } finally {
                    resume.countDown()
                }
                val result = if (retire) PresetDeletion.Result.RecoveryRequired else PresetDeletion.Result.Completed
                assertEquals(result, owner.await())
                assertEquals(if (retire) null else after, play.await())
                assertEquals(if (retire) null else after, capture.await())
                assertEquals(result, competing.await())
                assertEquals(!retire, open.await())
                assertEquals(before, pin)
                assertEquals(!retire, library.deletionCommitted(entry.id))
                assertEquals(!retire, library.deletionCommitted(other.id))
                assertEquals(PresetDeletion.Result.Completed, recover.await())
                assertEquals(if (retire) before else after, fresh.load("A")!!.snapshot)
                lifecycle.release()
            }
        }
    }

    @Test
    fun presetDeletionRejectionAndPrecommitFailureKeepDurableStateAndDistinguishNativeRestoration() = runBlocking {
        for (outcome in listOf("preview-reject", "reject", "rename", "restore-failed", "factory")) {
            val root = folder.newFolder("reject-$outcome")
            val library = styleLibrary(File(root, "presets"))
            val store = store(root)
            val entry = library.create("Applied", authoredM5Preset())
            val applied = snapshot("Vocal").copy(presetId = entry.id, stylePresetName = entry.preset.presetName,
                stylePreset = entry.preset, m5 = entry.preset.m5)
            val cleared = applied.withoutStylePreset()
            assertTrue(store.save("A", "Style", applied))
            var effective = applied
            var appliedNative = false
            val tx = PresetDeletion(library, store) {
                assertFalse("A rejected preview must not write an intent", outcome == "preview-reject")
                if (it == PresetDeletion.Point.BeforeCommit) {
                    // Make the actual rename fail without leaving a tombstone.
                    File(library.directory, "${entry.id}.json").renameTo(File(library.directory, "moved"))
                }
            }
            val result = tx.delete(
                if (outcome == "factory") "intimate_vocal" else entry.id,
                { store.preparePresetRemoval("A", "Style", cleared) },
                validate = { outcome != "preview-reject" },
                canApply = { true },
                apply = {
                    appliedNative = true
                    (outcome != "reject").also { if (it) effective = cleared }
                },
                restore = {
                    (outcome != "restore-failed").also { if (it) effective = applied }
                },
                publish = { error("Uncommitted operation must not publish") },
            )
            val moved = File(library.directory, "moved")
            if (moved.exists()) assertTrue(moved.renameTo(File(library.directory, "${entry.id}.json")))
            assertEquals(outcome !in setOf("factory", "preview-reject"), appliedNative)
            assertEquals(when (outcome) {
                "rename" -> PresetDeletion.Result.Restored
                "restore-failed" -> PresetDeletion.Result.RecoveryRequired
                else -> PresetDeletion.Result.Rejected
            }, result)
            assertEquals(if (outcome == "restore-failed") cleared else applied, effective)
            assertFalse(library.deletionCommitted(entry.id))
            assertEquals(applied, store.load("A")!!.snapshot)
            val freshLibrary = styleLibrary(library.directory)
            val freshStore = store(root)
            assertEquals(PresetDeletion.Result.Completed, PresetDeletion(freshLibrary, freshStore).recover())
            assertEquals(applied, freshLibrary.resolveProjectStyle(freshStore.load("A")!!.snapshot))
            assertEquals(entry, freshLibrary.resolve(entry.id, null))
        }
    }

    @Test
    fun projectVoiceSectionsSaveReopenRejectAndDefaultWithoutPresetLeakage() {
        val projectStore = store()
        val sections = listOf(ProjectVoiceSection(0, 100, "chest"),
            ProjectVoiceSection(100, Long.MAX_VALUE, "falsetto"))
        val state = snapshot("Vocal").copy(voiceSections = sections)
        assertTrue(projectStore.save("sections", "Sections", state))
        assertEquals(state, projectStore.load("sections")!!.snapshot)
        val file = File(folder.root, "sections/project.json")
        val saved = file.readText()
        assertFalse(projectStore.save("sections", "Invalid", state.copy(voiceSections = sections.reversed())))
        assertEquals(saved, file.readText())
        val json = JSONObject(saved)
        json.remove("voiceProfileSections")
        file.writeText(json.toString())
        assertEquals(emptyList<ProjectVoiceSection>(), projectStore.load("sections")!!.snapshot.voiceSections)
        json.put("voiceProfileSections", org.json.JSONArray().put(JSONObject()
            .put("startSample", "0").put("endSample", 100).put("profile", "chest")))
        file.writeText(json.toString())
        assertNull(projectStore.load("sections"))
    }

    @Test
    fun selectedVocalRegisterCalibrationSurvivesReopenButNotASourceTrim() {
        val store = store()
        val clip = ClipUi(7, 1, "Vowels", 0L, 57600L, wavPath = "/project/vowels.wav", totalFrames = 60000L)
        val state = snapshot("Vocal").copy(
            tracks = listOf(TrackUi(1, "Vocal", role = TrackRole.VOCAL)),
            clips = listOf(clip),
            stylePreset = authoredM5Preset(),
        )
        assertTrue(store.save("calibration", "Calibration", state))
        assertTrue(store.load("calibration")!!.snapshot.voiceCalibration.isEmpty())
        val manifest = File(folder.root, "calibration/project.json")
        val json = JSONObject(manifest.readText())
        val calibration = JSONObject(
            """{"version":1,"chest":{"clipId":7,"trackId":1,"wavPath":"/project/vowels.wav",
                "trimStartFrames":0,"lengthFrames":57600,
                "statistics":[0.125,0.25,-3.0,1.5,0.25,0.25,0.25,0.30]}}""",
        )
        json.put("m5VoiceCalibration", calibration)
        manifest.writeText(json.toString())
        assertNull(store.load("calibration")!!.snapshot.voiceCalibration.getValue("chest").pcmFingerprint)
        calibration.getJSONObject("chest").put("pcmFingerprint", "fedcba9876543210")
        manifest.writeText(json.toString())
        assertFalse(store.load("calibration")!!.snapshot.voiceCalibration.getValue("chest").hasAdmissionEvidence)
        calibration.getJSONObject("chest").put("eligibleFrames", 102).put("eligibleSpanSamples", 51_712)
        manifest.writeText(json.toString())

        val reopened = store.load("calibration")!!.snapshot
        val record = reopened.voiceCalibration.getValue("chest")
        assertTrue(record.hasAdmissionEvidence)
        assertEquals(M5RegisterEligibility(102, 51_712), record.eligibility)
        val wire = reopened.voiceCalibration.toNativeVoiceCalibration("chest")
        assertEquals(1L, wire[0])
        assertEquals(1L, wire[1])
        assertEquals(0L, wire[2])
        assertEquals(record.pcmFingerprint, wire[6])
        assertEquals(102L, wire[7])
        assertEquals(51_712L, wire[8])
        assertTrue(reopened.voiceCalibration.withNativeVoiceAdmission(0).isEmpty())
        assertEquals(reopened.voiceCalibration, reopened.voiceCalibration.withNativeVoiceAdmission(1))
        assertEquals(0xfedcba9876543210UL.toLong(), reopened.voiceCalibration.getValue("chest").pcmFingerprint)
        assertEquals(listOf(0.125, 0.25, -3.0, 1.5), reopened.voiceCalibration.getValue("chest").statistics.medians)
        assertTrue(store.save("calibration", "Calibration", reopened))
        val savedJson = JSONObject(manifest.readText())
        val saved = savedJson.getJSONObject("m5VoiceCalibration").getJSONObject("chest")
        assertEquals(7, saved.getInt("clipId"))
        assertEquals("fedcba9876543210", saved.getString("pcmFingerprint"))
        assertEquals(102, saved.getInt("eligibleFrames"))
        assertEquals(51_712, saved.getInt("eligibleSpanSamples"))
        assertEquals(0.125, saved.getJSONArray("statistics").getDouble(0), 0.0)
        assertFalse(savedJson.getJSONObject("m5").has("m5VoiceCalibration"))
        assertFalse(savedJson.getJSONObject("appliedStyle").toString().contains("m5VoiceCalibration"))
        assertEquals("manual", reopened.m5.voiceProfile.mode)

        val invalid = JSONObject(saved.toString())
        invalid.getJSONArray("statistics").put(4, 0)
        savedJson.getJSONObject("m5VoiceCalibration").put("falsetto", invalid)
        manifest.writeText(savedJson.toString())
        assertEquals(setOf("chest"), store.load("calibration")!!.snapshot.voiceCalibration.keys)
        invalid.put("statistics", saved.getJSONArray("statistics")).put("pcmFingerprint", "invalid")
        manifest.writeText(savedJson.toString())
        assertEquals(setOf("chest"), store.load("calibration")!!.snapshot.voiceCalibration.keys)

        val trimmed = reopened.copy(clips = listOf(clip.copy(trimStartFrames = 120L)))
        assertTrue(store.save("calibration", "Calibration", trimmed))
        assertFalse(JSONObject(manifest.readText()).has("m5VoiceCalibration"))
        assertTrue(store.load("calibration")!!.snapshot.voiceCalibration.isEmpty())
    }

    @Test
    fun voiceModePersistsAsIntentAndLegacyOmissionNeverMeansAuto() {
        val projectStore = store()
        val profiles = PresetVoiceProfiles(profiles = listOf(VoiceProfile("chest", "Chest")), mode = "auto")
        val state = snapshot("Vocal").copy(m5 = M5StyleSettings(voiceProfile = profiles))
        assertTrue(projectStore.save("voice", "Voice", state))
        val reopened = projectStore.load("voice")!!.snapshot
        assertEquals(state, reopened)
        assertEquals(1, reopened.m5.sessionConfiguration().voiceProfiles.toNativeBands().mode)
        assertFalse(reopened.m5.sessionConfiguration().enabled)
        val file = File(folder.root, "voice/project.json")
        val json = JSONObject(file.readText())
        val voice = json.getJSONObject("m5").getJSONObject("voiceProfile")
        voice.remove("mode")
        file.writeText(json.toString())
        assertEquals("manual", projectStore.load("voice")!!.snapshot.m5.voiceProfile.mode)
        assertNull(projectStore.load("voice")!!.snapshot.m5.voiceProfile.active)
        voice.put("mode", "invalid")
        file.writeText(json.toString())
        assertNull(projectStore.load("voice"))
    }

    @Test
    fun previouslySavedGhostValuesRemainDormantWithoutChangingTheirExplicitValues() {
        val directory = File(folder.root, "presets")
        val library = styleLibrary(directory)
        for ((sustain, ji) in listOf(0 to true, 149 to false)) {
            val entry = library.create("Ghost $sustain", authoredM5Preset())
            val historical = StylePresetSerializer.serialize(entry.preset)
            historical.getJSONObject("style").getJSONObject("adaptiveAcoustics").getJSONObject("ghostHarmony")
                .put("minSustainMs", sustain).put("justIntonation", ji)
            File(directory, "${entry.id}.json").writeText(historical.toString())
            assertTrue(StylePresetParser.parse(historical).isFailure)
            val old = library.resolve(entry.id, null)!!.preset
            assertFalse(old.m5.supportsGhostActivation(old.m5.sessionConfiguration()))
            assertTrue(old.m5.supportsGhostActivation(M5SessionConfiguration()))
            assertFalse(AdaptiveAcousticsJson.validate(old.m5))
            val state = snapshot("Vocal").copy(
                presetId = entry.id, stylePresetName = old.presetName, stylePreset = old, m5 = old.m5,
            )
            val id = "ghost-$sustain"
            assertTrue(store().save(id, "Ghost", state))
            val reopened = store().load(id)!!.snapshot
            assertEquals(state, styleLibrary(directory).resolveProjectStyle(reopened))
            assertTrue(store().save(id, "Ghost", reopened))
            val ghost = store().load(id)!!.snapshot.m5.adaptiveAcoustics.ghostHarmony
            assertEquals(sustain, ghost.minSustainMs)
            assertEquals(ji, ghost.justIntonation)
        }
    }

    private fun styleLibrary(directory: File) = StylePresetStore(directory) { id ->
        listOf(File("src/main/assets"), File("app/src/main/assets"))
            .map { File(it, "presets/style/$id.json") }.first { it.isFile }.readText()
    }

    @Test
    fun gatedImportLetsControlAndProjectOpenFinishFirst() = runBlocking {
        withTimeout(5_000) {
            val flow = Lifecycle()
            assertTrue(flow.store.save("B", "B", snapshot("B")))
            val engine = EngineLifecycle(create = { 9 }, destroy = {})
            engine.initialize()
            val generation = flow.operations.generation
            val ready = CompletableDeferred<Unit>()
            val resume = CompletableDeferred<Unit>()
            val output = File(folder.root, "pending.wav")
            val import = async {
                commitPreparedWavImport(
                    isCurrent = { flow.operations.isCurrent("A", generation) && engine.readyToken() != 0L },
                    prepare = {
                        flow.wav.copyTo(output)
                        ready.complete(Unit)
                        resume.await()
                        output
                    },
                    commit = { _, _ -> error("Stale import must not commit") },
                    finish = { accepted -> if (!accepted) output.delete() },
                )
            }
            ready.await()
            assertEquals(9L, engine.runReady { it })
            assertTrue(flow.open("B"))
            assertFalse(import.isCompleted)
            resume.complete(Unit)
            assertFalse(import.await())
            assertFalse(output.exists())
            assertTrue(flow.editor.snapshot().clips.isEmpty())
            assertEquals("user audio", flow.wav.readText())
            engine.release()
        }
    }

    @Test
    fun cancelledOrReleasedImportCleansOnlyItsUnacceptedWav() = runBlocking {
        withTimeout(5_000) {
            val source = folder.newFile("original.wav").apply { writeText("source") }
            val accepted = folder.newFile("accepted.wav").apply { writeText("earlier import") }
            for (cancel in listOf(true, false)) {
                val engine = EngineLifecycle(create = { 4 }, destroy = {})
                engine.initialize()
                val ready = CompletableDeferred<Unit>()
                val resume = CompletableDeferred<Unit>()
                val output = File(folder.root, "pending.wav")
                val import = launch {
                    commitPreparedWavImport(
                        isCurrent = { engine.readyToken() != 0L },
                        prepare = {
                            withContext(NonCancellable) {
                                source.copyTo(output)
                                ready.complete(Unit)
                                resume.await()
                            }
                            output
                        },
                        commit = { _, _ -> error("Cancelled or released import must not commit") },
                        finish = { committed -> if (!committed) output.delete() },
                    )
                }
                ready.await()
                if (cancel) import.cancel() else engine.release()
                resume.complete(Unit)
                import.join()
                engine.release()
                assertFalse(output.exists())
                assertEquals("source", source.readText())
                assertEquals("earlier import", accepted.readText())
            }
        }
    }

    @Test
    fun concurrentGatedImportsKeepDistinctReservationsAndFiles() = runBlocking {
        withTimeout(5_000) {
            val flow = Lifecycle()
            val identity = ClipOperations()
            var clips = emptyList<ClipUi>()
            val generation = flow.operations.generation
            val entered = List(2) { CompletableDeferred<Unit>() }
            val resume = List(2) { CompletableDeferred<Unit>() }
            val paths = List(2) { File(folder.root, "import-$it.wav") }
            val imports = paths.mapIndexed { index, path ->
                val reservation = checkNotNull(identity.reserve())
                async {
                    commitPreparedWavImport(
                        isCurrent = { flow.operations.isCurrent("A", generation) && identity.isCurrent(reservation) },
                        prepare = {
                            flow.wav.copyTo(path)
                            entered[index].complete(Unit)
                            resume[index].await()
                            path
                        },
                        commit = { file, accept ->
                            val clip = flow.clip.copy(id = reservation.id, wavPath = file.path)
                            clips = checkNotNull(identity.commit(reservation, clip, clips) {
                                flow.history.push(flow.styled.copy(clips = clips))
                            })
                            accept()
                            flow.enqueue(flow.operations.reserveSave("A", flow.styled.copy(clips = clips)))
                        },
                        finish = { accepted -> if (!accepted) path.delete() },
                    )
                }
            }
            entered.forEach { it.await() }
            resume[1].complete(Unit)
            assertTrue(imports[1].await())
            resume[0].complete(Unit)
            assertTrue(imports[0].await())
            assertEquals(listOf(2, 1), clips.map { it.id })
            assertEquals(listOf(paths[1].path, paths[0].path), clips.map { it.wavPath })
            assertTrue(paths.all { it.readText() == "user audio" })
            assertTrue(flow.history.canUndo)
            assertTrue(flow.save(flow.pending.last()))
            assertEquals(clips.map { it.id }, flow.store.load("A")?.snapshot?.clips?.map { it.id })
        }
    }

    @Test
    fun gatedExportAllowsControlAndSuppressesPublicationAfterOpenReleaseOrCancel() = runBlocking {
        withTimeout(15_000) {
            for (invalidate in listOf("open", "release", "cancel")) {
                val flow = Lifecycle(folder.newFolder(invalidate))
                assertTrue(flow.store.save("B", "B", snapshot("B")))
                val engine = EngineLifecycle(create = { 12 }, destroy = {})
                engine.initialize()
                val generation = flow.operations.generation
                val entered = CompletableDeferred<Unit>()
                val resume = CountDownLatch(1)
                val temp = File(folder.root, "render-$invalidate.wav")
                val published = File(folder.root, "previous-$invalidate.wav").apply { writeText("previous") }
                val export = async {
                    val publication = ExportPublication(engine, flow.commitMutex, {
                        flow.operations.isCurrent("A", generation)
                    }, coroutineContext.job)
                    runProjectExport(
                        unavailable = "obsolete",
                        isCurrent = publication::isCurrent,
                        render = {
                            temp.writeText("rendered PCM")
                            entered.complete(Unit)
                            check(resume.await(5, TimeUnit.SECONDS))
                            temp
                        },
                        publish = { complete ->
                            publication.publishPending(
                                create = { complete },
                                copy = {},
                                publish = { it.copyTo(published, overwrite = true) },
                                discard = {},
                            )
                            "published"
                        },
                        cleanup = { temp.delete() },
                    )
                }
                entered.await()
                try {
                    assertEquals(12L, engine.runReady { it })
                    when (invalidate) {
                        "open" -> assertTrue(flow.open("B"))
                        "release" -> engine.release()
                        "cancel" -> export.cancel()
                    }
                    assertFalse(export.isCompleted)
                } finally {
                    resume.countDown()
                }
                if (invalidate == "cancel") {
                    export.join()
                    assertTrue(export.isCancelled)
                } else {
                    assertEquals("obsolete", export.await())
                }
                assertFalse(temp.exists())
                assertEquals("previous", published.readText())
                engine.release()
            }
        }
    }

    @Test
    fun renderedExportRevalidatesBeforeReplacingDestination() = runBlocking {
        val temp = folder.newFile("rendered.wav").apply { writeText("rendered PCM") }
        val destination = folder.newFile("published.wav").apply { writeText("previous") }
        val atPublication = CompletableDeferred<Unit>()
        val resume = CompletableDeferred<Unit>()
        val engine = EngineLifecycle(create = { 12 }, destroy = {})
        engine.initialize()
        val export = async {
            val publication = ExportPublication(engine, Mutex(), { true }, coroutineContext.job)
            runCatching {
                runProjectExport(
                    unavailable = false,
                    isCurrent = publication::isCurrent,
                    render = { temp },
                    publish = { rendered ->
                        atPublication.complete(Unit)
                        resume.await()
                        publication.publishPending(
                            create = { rendered },
                            copy = {},
                            publish = { it.copyTo(destination, overwrite = true) },
                            discard = {},
                        )
                        true
                    },
                    cleanup = { temp.delete() },
                )
            }
        }
        atPublication.await()
        engine.release()
        resume.complete(Unit)
        assertEquals("Export session is no longer active", export.await().exceptionOrNull()?.message)
        assertFalse(temp.exists())
        assertEquals("previous", destination.readText())
    }

    private class ExportGate {
        val entered = CompletableDeferred<Unit>()
        val resume = CountDownLatch(1)

        fun pause() {
            entered.complete(Unit)
            check(resume.await(5, TimeUnit.SECONDS))
        }
    }

    private inner class PendingExport {
        val flow = Lifecycle()
        val engine = EngineLifecycle(create = { 12 }, destroy = {})
        val operation = CompletableDeferred<ExportPublication>()
        val rendered = File(folder.root, "rendered.wav")
        val pending = File(folder.root, "pending.wav")
        val destination = folder.newFile("destination.wav").apply { writeText("previous") }
        var providerCalls = 0

        suspend fun publish(
            publication: ExportPublication,
            afterCopy: () -> Unit = {},
            beforeUpdate: () -> Unit = {},
        ) = publication.publishPending(
            create = { pending.apply { check(createNewFile()) } },
            copy = {
                rendered.copyTo(it, overwrite = true)
                afterCopy()
            },
            publish = {
                providerCalls++
                beforeUpdate()
                it.copyTo(destination, overwrite = true)
                check(it.delete())
            },
            discard = { check(it.delete()) },
        )

        fun start(
            scope: CoroutineScope,
            afterCopy: () -> Unit = {},
            beforeUpdate: () -> Unit = {},
            beforeReturn: () -> Unit = {},
        ) = scope.async {
            val generation = flow.operations.generation
            val publication = ExportPublication(engine, flow.commitMutex, {
                flow.operations.isCurrent("A", generation)
            }, coroutineContext.job)
            operation.complete(publication)
            runCatching {
                runProjectExport(
                    unavailable = false,
                    isCurrent = publication::isCurrent,
                    render = { rendered.apply { writeText("rendered PCM") } },
                    publish = {
                        publish(publication, afterCopy, beforeUpdate)
                        true
                    },
                    cleanup = {
                        rendered.delete()
                        beforeReturn()
                    },
                )
            }
        }

        fun assertFiles(expected: String) {
            assertFalse(rendered.exists())
            assertFalse(pending.exists())
            assertEquals(expected, destination.readText())
        }
    }

    private suspend fun assertExportAbortedBeforeAuthorization(invalidate: suspend (PendingExport, Job) -> Unit) =
        coroutineScope {
            val files = PendingExport()
            files.engine.initialize()
            val copied = ExportGate()
            val export = files.start(this, afterCopy = copied::pause)
            try {
                withTimeout(5_000) { copied.entered.await() }
                invalidate(files, export)
            } finally {
                copied.resume.countDown()
            }
            export.join()
            assertEquals(ExportPublication.State.Aborted, files.operation.await().state)
            assertEquals(0, files.providerCalls)
            files.assertFiles("previous")
            files.engine.release()
        }

    @Test
    fun cancellationBeforeAuthorizationDiscardsPendingExport() = runBlocking {
        assertExportAbortedBeforeAuthorization { _, export -> export.cancel() }
    }

    @Test
    fun sessionRetirementBeforeAuthorizationDiscardsPendingExport() = runBlocking {
        assertExportAbortedBeforeAuthorization { files, _ -> files.engine.release() }
    }

    @Test
    fun projectReplacementBeforeAuthorizationDiscardsPendingExport() = runBlocking {
        assertExportAbortedBeforeAuthorization { files, _ ->
            assertTrue(files.flow.store.save("B", "B", snapshot("B")))
            assertTrue(files.flow.open("B"))
        }
    }

    private suspend fun assertAuthorizedExportPublishes(interleave: suspend (PendingExport, Job) -> Unit) =
        coroutineScope {
            val files = PendingExport()
            files.engine.initialize()
            val updating = ExportGate()
            val export = files.start(this, beforeUpdate = updating::pause)
            try {
                withTimeout(5_000) { updating.entered.await() }
                assertEquals(ExportPublication.State.Authorized, files.operation.await().state)
                interleave(files, export)
            } finally {
                updating.resume.countDown()
            }
            export.join()
            if (!export.isCancelled) assertTrue(export.await().getOrThrow())
            assertEquals(ExportPublication.State.Published, files.operation.await().state)
            assertEquals(1, files.providerCalls)
            files.assertFiles("rendered PCM")
            files.engine.release()
        }

    @Test
    fun authorizationBeforeCancellationRecordsProviderSuccess() = runBlocking {
        assertAuthorizedExportPublishes { _, export -> export.cancel() }
    }

    @Test
    fun authorizationBeforeRetirementPublishesWithoutSessionOwnership() = runBlocking {
        assertAuthorizedExportPublishes { files, _ ->
            files.engine.release()
            assertEquals(0L, files.engine.readyToken())
        }
    }

    @Test
    fun providerFailureAfterAuthorizationIsRecordedAndDiscardsPendingExport() = runBlocking {
        val files = PendingExport()
        files.engine.initialize()
        val failure = IOException("Provider rejected publication")
        val export = files.start(this, beforeUpdate = { throw failure })
        val delivered = export.await().exceptionOrNull()
        assertEquals(IOException::class.java, delivered?.javaClass)
        assertEquals(failure.message, delivered?.message)
        // Stack-trace recovery can copy the exception at the dispatcher boundary.
        assertSame(failure, delivered?.cause ?: delivered)
        assertEquals(ExportPublication.State.Failed(failure), files.operation.await().state)
        assertEquals(1, files.providerCalls)
        files.assertFiles("previous")
        files.engine.release()
    }

    @Test
    fun cancellationBeforeDispatcherReturnDoesNotErasePublishedOutcome() = runBlocking {
        val files = PendingExport()
        files.engine.initialize()
        val returning = ExportGate()
        val export = files.start(this, beforeReturn = returning::pause)
        try {
            withTimeout(5_000) { returning.entered.await() }
            assertEquals(ExportPublication.State.Published, files.operation.await().state)
            export.cancel()
        } finally {
            returning.resume.countDown()
        }
        export.join()
        assertTrue(export.isCancelled)
        assertEquals(ExportPublication.State.Published, files.operation.await().state)
        assertEquals(1, files.providerCalls)
        files.assertFiles("rendered PCM")
        files.engine.release()
    }

    @Test
    fun duplicateAuthorizationAttemptDoesNotPublishOrDiscardOriginalEntry() = runBlocking {
        assertAuthorizedExportPublishes { files, _ ->
            val duplicate = runCatching { files.publish(files.operation.await()) }
            assertEquals("Export publication has already started", duplicate.exceptionOrNull()?.message)
            assertTrue(files.pending.exists())
        }
    }

    @Test
    fun styledOpenThenNewSaveAndReopenUsesFreshDefaults() = runBlocking {
        val flow = Lifecycle()
        val prefs = mutableMapOf<String, String>()
        val calibrationStore = LatencyCalibrationStore(prefs::get) { key, value -> prefs[key] = value }
        val route = CalibrationKey(4, 8, 1, 48000, "USB in", "USB out")
        val calibration = LatencyCalibration(15f, false, 75)
        calibrationStore.save(route, calibration)

        assertTrue(flow.save(flow.activeSave()))
        assertTrue(flow.open("A"))
        assertTrue(flow.operations.newProject(flow.operations.begin(), flow.editor, flow.enqueue))
        val b = flow.editor.current.projectId
        assertTrue(b != "A")
        val defaults = snapshot("Track 1").copy(tracks = listOf(TrackUi(1, "Track 1", armed = true)))
        assertEquals(defaults, flow.editor.snapshot())
        assertEquals(defaults, flow.editor.native)
        assertTrue(flow.save(flow.pending.single()))
        assertTrue(flow.open("A"))
        assertTrue(flow.open(b))
        assertEquals(defaults, flow.editor.snapshot())
        assertEquals(defaults, flow.editor.native)
        assertEquals(calibration, calibrationStore.load(route))
        assertEquals("user audio", flow.wav.readText())
        assertEquals(b, flow.store.lastProjectId())
    }

    @Test
    fun deleteActiveReplacesEditorAndInvalidatesPendingSaveWithoutDeletingAudio() = runBlocking {
        val flow = Lifecycle()
        val wav = File(folder.root, "A/local.wav")
        assertTrue(flow.save(flow.activeSave()))
        wav.writeText("audio beside manifest")
        val old = flow.activeSave()
        assertTrue(flow.operations.delete(flow.operations.begin(), "A", flow.editor, flow.store::delete,
            flow.enqueue))
        assertFalse(flow.save(old))
        assertNull(flow.store.load("A"))
        assertEquals("audio beside manifest", wav.readText())
        assertEquals("user audio", flow.wav.readText())
        assertEquals(emptyList<ClipUi>(), flow.editor.native.clips)
        assertNull(flow.editor.snapshot().stylePresetName)
        assertTrue(flow.save(flow.pending.single()))
        assertEquals(flow.editor.current.projectId, flow.store.lastProjectId())
    }

    @Test
    fun saveAsKeepsPendingAutosaveBoundToOriginalIdentity() = runBlocking {
        val flow = Lifecycle()
        assertTrue(flow.save(flow.activeSave()))
        val pendingA = flow.activeSave()
        flow.history.push(flow.styled)
        assertTrue(flow.operations.saveAs(flow.operations.begin(), "Copy", flow.editor, flow.enqueue))
        val copy = flow.editor.current
        val context = Triple(copy.projectId, 1L, flow.styled)
        assertEquals(context, flow.editor.captureContext())
        assertTrue(flow.pending.isEmpty())
        assertEquals("A", pendingA.projectId)
        assertTrue(copy.projectId != "A")
        assertTrue(flow.history.canUndo)
        assertTrue(flow.editor.commands.isEmpty())
        assertTrue(flow.save(flow.activeSave()))
        assertTrue(flow.save(pendingA))
        assertEquals(context, flow.editor.captureContext())
        assertEquals("A", flow.store.load("A")!!.name)
        assertEquals("Copy", flow.store.load(copy.projectId)!!.name)
        assertEquals(flow.store.load("A")!!.snapshot, flow.store.load(copy.projectId)!!.snapshot)
        assertEquals(copy.projectId, flow.store.lastProjectId())
        assertTrue(flow.wav.isFile)
    }

    @Test
    fun failedSaveAsKeepsCommittedIdentityAndContext() = runBlocking {
        val directory = folder.newFolder()
        val flow = Lifecycle(directory)
        flow.operations.publishInitialProject(flow.editor)
        val before = flow.editor.captureContext()
        assertNotNull(before)
        assertTrue(directory.delete())
        assertTrue(directory.createNewFile()) // Cannot create the copy's project directory.
        assertFalse(flow.operations.saveAs(flow.operations.begin(), "Copy", flow.editor, flow.enqueue))
        assertEquals("A", flow.operations.activeProjectId)
        assertEquals(1L, flow.operations.generation)
        assertEquals(before, flow.editor.captureContext())
        assertEquals(listOf("Project could not be saved as a copy"), flow.editor.messages)
    }

    @Test
    fun newAndReopenPublishDistinctCommittedContexts() = runBlocking {
        val flow = Lifecycle()
        assertTrue(flow.operations.newProject(flow.operations.begin(), flow.editor, flow.enqueue))
        val created = flow.editor.current
        assertEquals(Triple(created.projectId, 1L, created.snapshot), flow.editor.captureContext())
        assertTrue(flow.save(flow.pending.single()))
        assertTrue(flow.open(created.projectId))
        assertEquals(Triple(created.projectId, 2L, created.snapshot), flow.editor.captureContext())
    }

    @Test
    fun rejectedNativeHandoffKeepsSavedCopyAndDisablesCapture() = runBlocking {
        val flow = Lifecycle()
        flow.operations.publishInitialProject(flow.editor)
        flow.editor.rejectHandoff = true
        assertTrue(flow.operations.saveAs(flow.operations.begin(), "Copy", flow.editor, flow.enqueue))
        val copy = flow.editor.current
        assertEquals(copy.projectId, flow.operations.activeProjectId)
        assertEquals(copy.snapshot, flow.store.load(copy.projectId)?.snapshot)
        assertNull(flow.editor.captureContext())
        assertEquals(listOf("Audio preparation context could not be published"), flow.editor.messages)
        flow.editor.rejectHandoff = false
        assertTrue(flow.open(copy.projectId))
        assertEquals(Triple(copy.projectId, 3L, copy.snapshot), flow.editor.captureContext())
    }

    @Test
    fun oldSaveCompletionAfterOpenCannotChangeLastProjectId() = runBlocking {
        val flow = Lifecycle()
        assertTrue(flow.store.save("B", "B", snapshot("B")))
        val written = CompletableDeferred<Unit>()
        val complete = CompletableDeferred<Unit>()
        val old = flow.activeSave()
        val writer = async {
            val saved = flow.operations.writeSave(old)
            written.complete(Unit)
            complete.await()
            flow.operations.finishSave(old, saved, flow.editor::status)
            saved
        }
        written.await()
        assertTrue(flow.open("B"))
        complete.complete(Unit)
        assertTrue(writer.await())
        assertEquals("B", flow.store.lastProjectId())
        assertEquals("B", flow.editor.current.projectId)
        assertEquals("A", flow.store.load("A")!!.name)
    }

    @Test
    fun failedCurrentSaveReportsFailureWithoutChangingLastProjectId() {
        val blocked = folder.newFile("blocked").apply { writeText("sentinel") }
        val flow = Lifecycle(blocked)
        flow.store.setLastProjectId("last-good")
        assertFalse(flow.save(flow.activeSave()))
        assertEquals("last-good", flow.store.lastProjectId())
        assertEquals("A", flow.editor.current.projectId)
        assertEquals("sentinel", blocked.readText())
        assertEquals(listOf("Project could not be saved; retry to save your changes"), flow.editor.messages)
    }

    private suspend fun Lifecycle.gatedAnalysis(
        scope: CoroutineScope,
        expected: Boolean = false,
        whileWorking: suspend (ProjectVoiceAnalysis) -> Unit,
    ) {
        val started = CompletableDeferred<Unit>()
        val finish = CompletableDeferred<Unit>()
        val result = styled.voiceAnalysis!!.copy(clipId = "must be replaced")
        val analysis = ProjectVoiceAnalysis(operations) { request ->
            assertEquals(clip.id.toString(), request.clipId)
            assertEquals(clip.wavPath, request.wavPath)
            started.complete(Unit)
            finish.await()
            result
        }
        val run = analysis.start(clip)!!
        var publications = 0
        val worker = scope.launch {
            analysis.analyze(run, { editor.snapshot().clips }, { accepted ->
                publications++
                editor.current = editor.current.copy(snapshot = editor.snapshot().copy(voiceAnalysis = accepted))
            }, { enqueue(activeSave()) })
        }
        started.await()
        assertTrue(analysis.isRunning(editor.snapshot().clips))
        whileWorking(analysis)
        val current = editor.current
        val before = store.load(current.projectId)
        finish.complete(Unit)
        worker.join()
        assertFalse(analysis.isRunning(editor.snapshot().clips))
        if (expected) {
            assertEquals(1, publications)
            val accepted = result.copy(clipId = clip.id.toString())
            assertEquals(accepted, editor.snapshot().voiceAnalysis)
            assertTrue(save(pending.single()))
            assertEquals(accepted, store.load(current.projectId)?.snapshot?.voiceAnalysis)
        } else {
            assertEquals(0, publications)
            assertEquals(current, editor.current)
            assertTrue(pending.isEmpty())
            assertEquals(before, store.load(current.projectId))
            assertNull(store.load(current.projectId)?.snapshot?.voiceAnalysis)
        }
    }

    private fun Lifecycle.clearAnalysisAndSave() {
        editor.current = editor.current.copy(snapshot = styled.copy(voiceAnalysis = null))
        assertTrue(save(activeSave()))
    }

    @Test
    fun voiceResultCannotCrossProjectSwitch() = runBlocking {
        val flow = Lifecycle()
        flow.clearAnalysisAndSave()
        assertTrue(flow.store.save("B", "B", snapshot("B")))
        flow.gatedAnalysis(this) { assertTrue(flow.open("B")) }
        assertNull(flow.store.load("A")?.snapshot?.voiceAnalysis)
    }

    @Test
    fun voiceResultCannotCrossProjectSwitchEvenWithIdenticalClipIdentity() = runBlocking {
        val flow = Lifecycle()
        flow.clearAnalysisAndSave()
        assertTrue(flow.store.save("B", "B", flow.editor.snapshot()))
        flow.gatedAnalysis(this) {
            assertTrue(flow.open("B"))
            assertEquals(flow.clip, flow.editor.snapshot().clips.single())
        }
    }

    @Test
    fun voiceResultCannotCrossReopenOfSameProjectAndClip() = runBlocking {
        val flow = Lifecycle()
        flow.clearAnalysisAndSave()
        flow.gatedAnalysis(this) { assertTrue(flow.open("A")) }
    }

    @Test
    fun voiceResultCannotSurviveSourceReplacementOrDeletion() = runBlocking {
        val flow = Lifecycle()
        flow.clearAnalysisAndSave()
        val replacement = flow.clip.copy(wavPath = folder.newFile("replacement.wav").path)
        for (clips in listOf(listOf(replacement), emptyList())) {
            assertTrue(flow.open("A"))
            flow.gatedAnalysis(this) {
                flow.editor.current = flow.editor.current.copy(snapshot = flow.editor.snapshot().copy(clips = clips))
            }
        }
    }

    @Test
    fun voiceResultCannotPublishAfterRelease() = runBlocking {
        val flow = Lifecycle()
        flow.clearAnalysisAndSave()
        flow.gatedAnalysis(this) {
            it.release()
            assertNull(it.start(flow.clip))
        }
    }

    @Test
    fun currentVoiceResultPublishesAndAutosavesExactlyOnce() = runBlocking {
        val flow = Lifecycle()
        flow.clearAnalysisAndSave()
        flow.gatedAnalysis(this, expected = true) {}
    }

    @Test
    fun queuedSaveCannotRecreateProjectAfterDelete() {
        val store = store()
        val id = "deleted"
        val revision = store.reserveSave(id)

        store.delete(id)
        assertFalse(store.commitReservedSave(id, "Old", snapshot("old"), revision))
        assertFalse(File(folder.root, "$id/project.json").exists())
    }

    @Test
    fun olderAutosaveCannotOverwriteNewerReservedSnapshot() {
        val store = store()
        val old = store.reserveSave("ordered")
        val newest = store.reserveSave("ordered")

        assertFalse(store.commitReservedSave("ordered", "Old", snapshot("old"), old))
        assertTrue(store.commitReservedSave("ordered", "Newest", snapshot("new"), newest))
        assertNotNull(store.load("ordered"))
        assertTrue(File(folder.root, "ordered/project.json").readText().contains("Newest"))
    }

    @Test
    fun failedFilesystemSaveLeavesExistingProjectFileUntouched() {
        val parentIsFile = File(folder.root, "not-a-directory").apply { writeText("sentinel") }
        val store = store(parentIsFile)
        val revision = store.reserveSave("project")

        assertFalse(store.commitReservedSave("project", "New", snapshot("new"), revision))
        assertTrue(parentIsFile.readText() == "sentinel")
    }

    @Test
    fun delayedSaveIsInvalidatedByRenameAndRenamePreservesSnapshot() {
        val store = store()
        assertTrue(store.save("rename", "Before", snapshot("track")))
        val delayed = store.reserveSave("rename")

        assertTrue(store.rename("rename", "After"))
        assertFalse(store.commitReservedSave("rename", "Stale", snapshot("stale"), delayed))
        assertTrue(File(folder.root, "rename/project.json").readText().contains("After"))
        assertTrue(File(folder.root, "rename/project.json").readText().contains("track"))
    }

    @Test
    fun styledProjectThenFreshProjectRoundTripsWithoutProjectOwnedState() {
        val store = store()
        val styled = snapshot("styled").copy(
            stylePresetName = "Warm",
            styleIntensity = 1.7f,
            masterReverb = MasterReverbUi(enabled = true, returnGain = 0.6f),
            voiceAnalysis = VoiceAnalysisUi(
                clipId = "1",
                sampleRate = 48000,
                formants = listOf(700f, 1200f),
                boom = true,
                resonance = true,
                sibilance = false,
            ),
            tracks = listOf(
                TrackUi(
                    id = 1,
                    name = "styled",
                    eq = ChannelEqUi(enabled = true, lowGainDb = 5f),
                    role = TrackRole.VOCAL,
                ),
            ),
        )
        assertTrue(store.save("project-a", "A", styled))
        assertEquals("Warm", store.load("project-a")?.snapshot?.stylePresetName)

        val fresh = snapshot("Track 1")
        assertTrue(store.save("project-b", "B", fresh))
        val reopened = store.load("project-b")!!.snapshot

        assertNull(reopened.stylePresetName)
        assertEquals(1f, reopened.styleIntensity)
        assertEquals(MasterReverbUi(), reopened.masterReverb)
        assertNull(reopened.voiceAnalysis)
        assertEquals(ChannelEqUi(), reopened.tracks.single().eq)
        assertEquals(TrackRole.OTHER, reopened.tracks.single().role)
        assertEquals(M5KeysRole.RIFF, reopened.tracks.single().m5KeysRole)
    }

    @Test
    fun authoredKeysTrackRoleRoundTripsAndLegacyProjectsDefaultToRiff() {
        val store = store()
        val authored = snapshot("Keys").copy(
            tracks = listOf(
                TrackUi(
                    id = 1,
                    name = "Keys",
                    role = TrackRole.KEYS,
                    m5KeysRole = M5KeysRole.BASS,
                ),
            ),
        )
        assertTrue(store.save("keys-role", "Keys", authored))
        assertEquals(M5KeysRole.BASS, store.load("keys-role")?.snapshot?.tracks?.single()?.m5KeysRole)

        val manifest = File(folder.root, "keys-role/project.json")
        val legacy = JSONObject(manifest.readText())
        legacy.getJSONArray("tracks").getJSONObject(0).remove("m5KeysRole")
        manifest.writeText(legacy.toString())
        assertEquals(M5KeysRole.RIFF, store.load("keys-role")?.snapshot?.tracks?.single()?.m5KeysRole)
    }

    @Test
    fun saveAsUsesSeparateProjectAndActiveDeleteRemovesOnlyItsFile() {
        val store = store()
        assertTrue(store.save("original", "Original", snapshot("original")))
        assertTrue(store.save("save-as", "Copy", snapshot("copy")))

        store.delete("original")

        assertNull(store.load("original"))
        assertEquals("copy", store.load("save-as")?.snapshot?.tracks?.single()?.name)
    }

    @Test
    fun delayedSaveForOldProjectCannotReplaceNewProjectFile() {
        val store = store()
        assertTrue(store.save("project-a", "A", snapshot("A")))
        val delayedA = store.reserveSave("project-a")
        assertTrue(store.save("project-b", "B", snapshot("B")))

        assertTrue(store.commitReservedSave("project-a", "A stale", snapshot("stale"), delayedA))

        assertEquals("B", store.load("project-b")?.snapshot?.tracks?.single()?.name)
        assertEquals("stale", store.load("project-a")?.snapshot?.tracks?.single()?.name)
    }

}
