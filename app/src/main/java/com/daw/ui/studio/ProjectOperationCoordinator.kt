package com.daw.ui.studio

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.setValue
import java.util.concurrent.atomic.AtomicLong
import kotlin.coroutines.CoroutineContext
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.isActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

/** Called on the editor dispatcher. Only disk and native preparation suspend. */
internal class ProjectOperationCoordinator(
    private val store: ProjectStore,
    private val commitMutex: Mutex,
    private val history: UndoRedoManager<ProjectSnapshot>,
    initialProjectId: String,
) {
    private val requestId = AtomicLong()
    var activeProjectId = initialProjectId
        private set
    private val deletedProjects = mutableSetOf<String>()
    var generation by mutableLongStateOf(0L)
        private set
    var presetRecoveryRequired = false
        private set
    private var pendingSave: SaveRequest? = null
    interface Editor {
        fun beginResourceUpdate(): Boolean
        fun finishResourceUpdate(coherent: Boolean, replacedProject: Boolean)
        fun publishProjectContext(projectId: String, generation: Long): Boolean
        fun snapshot(): ProjectSnapshot
        suspend fun prepare(file: ProjectFile): ProjectFile?
        /** Stage off-engine, recheck canCommit at admission, then return the admitted snapshot. */
        suspend fun commitReplacement(file: ProjectFile, generation: Long, canCommit: () -> Boolean): ProjectSnapshot?
        fun publish(file: ProjectFile, replacing: Boolean)
        fun status(message: String)
    }

    /** Queued editor callbacks belong to the project visible when the user acted. */
    suspend fun edit(expectedGeneration: Long, operation: suspend () -> Unit) = commitMutex.withLock {
        if (!presetRecoveryRequired && expectedGeneration == generation) operation()
    }

    /** Import and recording completion share the same admission as preset deletion. */
    suspend fun commitClip(operation: suspend () -> Boolean): Boolean = commitMutex.withLock {
        if (presetRecoveryRequired) false else operation()
    }

    /** The same editor boundary also serializes Play, open/replace and export capture. */
    suspend fun deletePreset(
        expectedGeneration: Long,
        transaction: suspend (CoroutineContext) -> PresetDeletion.Result,
    ): PresetDeletion.Result = commitMutex.withLock {
        if (presetRecoveryRequired) return@withLock PresetDeletion.Result.RecoveryRequired
        if (expectedGeneration != generation) return@withLock PresetDeletion.Result.Rejected
        // Publish a recovery gate even if the initiating UI coroutine is cancelled.
        val caller = currentCoroutineContext()
        withContext(NonCancellable) {
            transaction(caller).also { presetRecoveryRequired = it == PresetDeletion.Result.RecoveryRequired }
        }
    }

    fun begin(): Long = requestId.incrementAndGet()

    fun isCurrent(projectId: String, generation: Long): Boolean =
        activeProjectId == projectId && this.generation == generation

    private fun publish(candidate: ProjectFile, editor: Editor, replacing: Boolean) {
        activeProjectId = candidate.projectId
        generation++
        if (replacing) {
            pendingSave = null
            history.clear()
        }
        editor.publish(candidate, replacing)
    }

    suspend fun publishInitialProject(editor: Editor) = commitMutex.withLock {
        if (presetRecoveryRequired || generation != 0L || !editor.beginResourceUpdate()) return@withLock
        var handedOff = false
        try {
            generation++
            handedOff = editor.publishProjectContext(activeProjectId, generation)
        } finally {
            editor.finishResourceUpdate(handedOff, replacedProject = false)
        }
        if (!handedOff) editor.status("Audio preparation context could not be published")
    }

    suspend fun requirePresetRecovery() = commitMutex.withLock {
        presetRecoveryRequired = true
    }

    suspend fun open(
        request: Long,
        id: String,
        load: suspend (String) -> ProjectFile?,
        editor: Editor,
    ): Boolean {
        if (request != requestId.get()) return false
        // Reloading the current manifest must observe an admitted editor write.
        // Keep other projects' reads outside the editor's commit boundary.
        val opensActiveProject = id == activeProjectId
        val stagedFile = if (opensActiveProject) null else load(id)
        return commitMutex.withLock {
            if (presetRecoveryRequired || request != requestId.get() || id in deletedProjects) return@withLock false
            val file = if (id == activeProjectId) {
                val pending = pendingSave?.takeIf {
                    isCurrent(it.projectId, it.generation) && store.isCurrentSave(it.projectId, it.revision)
                }
                if (pending != null) {
                    val saved = withContext(Dispatchers.IO) { writeSave(pending) }
                    finishSave(pending, saved, editor::status)
                    if (!saved) return@withLock false
                }
                load(id)
            } else if (opensActiveProject) load(id) else stagedFile
            if (request != requestId.get()) return@withLock false
            if (file == null) {
                editor.status("The project file could not be read")
                return@withLock false
            }
            val candidate = editor.prepare(file) ?: return@withLock false
            replace(request, candidate, editor) {
                store.setLastProjectId(candidate.projectId)
                editor.status("Project opened: ${candidate.name}")
            }
        }
    }

    suspend fun newProject(request: Long, editor: Editor, enqueue: (SaveRequest) -> Unit): Boolean =
        commitMutex.withLock { fresh(request, editor, enqueue) }

    private suspend fun fresh(
        request: Long,
        editor: Editor,
        enqueue: (SaveRequest) -> Unit,
    ): Boolean {
        val file = ProjectFile(store.newProjectId(), "Untitled", 0, ProjectSnapshot(
            tracks = listOf(defaultTrack()),
            clips = emptyList(),
            bpm = 120.0,
            timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
        ))
        return replace(request, file, editor) { enqueue(reserveSave(file.name, editor.snapshot())) }
    }

    suspend fun saveAs(
        request: Long,
        name: String,
        editor: Editor,
        enqueue: (SaveRequest) -> Unit,
    ): Boolean = commitMutex.withLock {
        if (presetRecoveryRequired || request != requestId.get()) return@withLock false
        // Once admitted, finish the write and its identity commit in this transaction.
        // An ordinary queued save stays bound to the project ID it was reserved for.
        withContext(NonCancellable) {
            val file = ProjectFile(store.newProjectId(), name, 0, editor.snapshot())
            val save = SaveRequest(
                file.projectId, name, file.snapshot, generation + 1, store.reserveSave(file.projectId),
            )
            if (!withContext(Dispatchers.IO) { writeSave(save) }) {
                editor.status("Project could not be saved as a copy")
                return@withContext false
            }
            val began = editor.beginResourceUpdate()
            var handedOff = false
            try {
                val current = editor.snapshot()
                publish(file.copy(snapshot = current), editor, replacing = false)
                handedOff = began && editor.publishProjectContext(activeProjectId, generation)
                finishSave(save, true, editor::status)
                if (current != file.snapshot) enqueue(reserveSave(name, current))
            } finally {
                if (began) editor.finishResourceUpdate(handedOff, replacedProject = false)
            }
            if (!handedOff) editor.status("Audio preparation context could not be published")
            true
        }
    }

    suspend fun delete(
        request: Long,
        id: String,
        editor: Editor,
        deleteFile: suspend (String) -> Boolean,
        enqueue: (SaveRequest) -> Unit,
    ): Boolean = commitMutex.withLock {
        if (presetRecoveryRequired || request != requestId.get()) return@withLock false
        if (id == activeProjectId && !fresh(request, editor, enqueue)) return@withLock false
        val deleted = deleteFile(id)
        if (deleted) deletedProjects += id
        editor.status(if (deleted) "Project deleted" else "Project could not be deleted")
        deleted
    }

    data class SaveRequest(
        val projectId: String,
        val name: String,
        val snapshot: ProjectSnapshot,
        val generation: Long,
        val revision: Long,
    )

    fun reserveSave(name: String, snapshot: ProjectSnapshot) = SaveRequest(
        activeProjectId, name, snapshot, generation, store.reserveSave(activeProjectId),
    ).also { pendingSave = it }

    fun writeSave(request: SaveRequest): Boolean =
        store.commitReservedSave(request.projectId, request.name, request.snapshot, request.revision)

    suspend fun writeQueuedSave(request: SaveRequest): Boolean? = commitMutex.withLock {
        if (presetRecoveryRequired || !store.isCurrentSave(request.projectId, request.revision)) return@withLock null
        withContext(Dispatchers.IO) { writeSave(request) }
    }

    /** Finish an admitted style edit before a same-project Open can reload its manifest. */
    suspend fun saveStyleEdit(name: String, snapshot: ProjectSnapshot, status: (String) -> Unit): Boolean {
        val request = reserveSave(name, snapshot)
        val saved = withContext(Dispatchers.IO) { writeSave(request) }
        finishSave(request, saved, status)
        return saved
    }

    fun finishSave(request: SaveRequest, saved: Boolean, status: (String) -> Unit) {
        if (!isCurrent(request.projectId, request.generation) ||
            !store.isCurrentSave(request.projectId, request.revision)
        ) return
        if (saved) {
            if (pendingSave == request) pendingSave = null
            store.setLastProjectId(request.projectId)
        } else {
            status("Project could not be saved; retry to save your changes")
        }
    }

    private suspend fun replace(
        request: Long,
        candidate: ProjectFile,
        editor: Editor,
        accepted: () -> Unit,
    ): Boolean {
        val caller = currentCoroutineContext()
        val canCommit = { !presetRecoveryRequired && caller.isActive && request == requestId.get() }
        if (!canCommit()) return false
        return withContext(NonCancellable) {
            val committed = editor.commitReplacement(candidate, generation + 1, canCommit)
            if (committed == null) {
                if (canCommit()) editor.status("The project could not be applied")
                return@withContext false
            }
            publish(candidate.copy(snapshot = committed), editor, replacing = true)
            accepted()
            true
        }
    }

    companion object {
        fun defaultTrack() = TrackUi(id = 1, name = "Track 1", armed = true)
    }
}
