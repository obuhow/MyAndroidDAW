package com.daw.ui.studio

import java.io.File
import java.lang.ref.WeakReference
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.NoSuchFileException
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.nio.file.StandardOpenOption
import kotlin.coroutines.CoroutineContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.isActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.json.JSONObject

internal fun writePresetDeletionFile(target: File, text: String, onRenamed: () -> Unit = {}) {
    val parent = requireNotNull(target.parentFile).toPath()
    // Only one deletion can own this target. Reuse the same staging name if
    // the previous process stopped partway through writing it.
    val temporary = presetDeletionTemporary(target)
    try {
        temporary.toFile().outputStream().use {
            it.write(text.toByteArray(Charsets.UTF_8))
            it.fd.sync()
        }
        Files.move(temporary, target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        onRenamed()
        syncPresetDeletionDirectory(parent)
    } finally {
        // An error cleaning an unpublished temp file must not change the commit result.
        runCatching { Files.deleteIfExists(temporary) }
    }
}

private fun presetDeletionTemporary(target: File): Path =
    target.toPath().resolveSibling("${target.name}.preset-delete.tmp")

internal fun syncPresetDeletionDirectory(directory: Path) {
    FileChannel.open(directory, StandardOpenOption.READ).use { it.force(true) }
}

/** ADR-M5-13. Called under the active editor's commit mutex. */
internal class PresetDeletion(
    private val presets: StylePresetStore,
    private val projects: ProjectStore,
    private val checkpoint: (Point) -> Unit = {},
) {
    enum class Point { BeforeIntent, IntentWritten, BeforeCommit, Renamed, Committed, Project, ManifestRenamed, History, Finalize }
    enum class Result { Completed, Rejected, Restored, RecoveryRequired }

    private val intent = File(presets.directory, ".preset-deletion")
    private val recoveryMutex = lockFor(presets.directory.toPath().toAbsolutePath().normalize())

    suspend fun delete(
        presetId: String,
        prepareProject: () -> JSONObject?,
        validate: suspend () -> Boolean = { true },
        canApply: () -> Boolean,
        apply: suspend () -> Boolean,
        canCommit: () -> Boolean = { true },
        restore: suspend () -> Boolean,
        publish: () -> Unit,
        caller: CoroutineContext? = null,
    ): Result {
        val owner = caller ?: currentCoroutineContext()
        // An outgoing Activity can still be finishing a non-cancellable commit
        // when the incoming Activity starts recovery of the same library.
        return recoveryMutex.withLock {
            withContext(NonCancellable) {
                var nativeAcknowledged = false
                var ownIntent = false
                var nativeInFlight = false
                try {
                    val hasIntent = try {
                        withContext(Dispatchers.IO) { readIntent() != null }
                    } catch (_: Exception) {
                        true
                    }
                    if (hasIntent) {
                        return@withContext Result.RecoveryRequired
                    }
                    if (!owner.isActive || !canApply() || !validate()) return@withContext Result.Rejected
                    val clear = withContext(Dispatchers.IO) {
                        presets.validateDeletion(presetId)
                        val record = JSONObject().put("version", 1).put("presetId", presetId)
                        prepareProject()?.let { record.put("project", it) }
                        val text = record.toString()
                        require(text.toByteArray(Charsets.UTF_8).size <= MAX_INTENT_BYTES)
                        checkpoint(Point.BeforeIntent)
                        ownIntent = true
                        writePresetDeletionFile(intent, text)
                        checkpoint(Point.IntentWritten)
                        record
                    }

                    if (!owner.isActive || !canApply()) {
                        return@withContext abandon(Result.Rejected)
                    }
                    nativeInFlight = true
                    nativeAcknowledged = apply()
                    nativeInFlight = false
                    if (!nativeAcknowledged) return@withContext abandon(Result.Rejected)
                    if (!owner.isActive || !canCommit()) {
                        return@withContext if (restore()) abandon(Result.Restored) else Result.RecoveryRequired
                    }
                    withContext(Dispatchers.IO) {
                        checkpoint(Point.BeforeCommit)
                        if (!owner.isActive || !canCommit()) throw CancellationException()
                        presets.commitDeletion(presetId)
                        checkpoint(Point.Renamed)
                        syncPresetDeletionDirectory(presets.directory.toPath())
                        checkpoint(Point.Committed)
                        completeProject(clear)
                    }
                    checkpoint(Point.History)
                    publish()
                    abandon(Result.Completed)
                } catch (_: Exception) {
                    if (!ownIntent) return@withContext Result.Rejected
                    val committed = withContext(Dispatchers.IO) {
                        runCatching { presets.deletionCommitted(presetId) }.getOrNull()
                    }
                    if (committed != false || nativeInFlight) return@withContext Result.RecoveryRequired
                    if (nativeAcknowledged && !runCatching { restore() }.getOrDefault(false)) {
                        return@withContext Result.RecoveryRequired
                    }
                    abandon(if (nativeAcknowledged) Result.Restored else Result.Rejected)
                }
            }
        }
    }

    /** Run before opening any project. A fresh process reconstructs native state by opening it normally. */
    suspend fun recover(): Result = recoveryMutex.withLock {
        withContext(Dispatchers.IO) {
            try {
                Files.deleteIfExists(presetDeletionTemporary(intent))
                val record = readIntent() ?: return@withContext Result.Completed
                if (presets.deletionCommitted(record.getString("presetId"))) {
                    syncPresetDeletionDirectory(presets.directory.toPath())
                    completeProject(record)
                }
                abandon(Result.Completed)
            } catch (_: Exception) {
                Result.RecoveryRequired
            }
        }
    }

    private fun readIntent(): JSONObject? {
        val size = try {
            Files.size(intent.toPath())
        } catch (_: NoSuchFileException) {
            return null
        }
        check(size in 1..MAX_INTENT_BYTES.toLong())
        return JSONObject(intent.readText()).also { check(it.getInt("version") == 1) }
    }

    private fun completeProject(record: JSONObject) {
        if (!record.has("project")) return
        checkpoint(Point.Project)
        projects.installPresetRemoval(record.getJSONObject("project")) { checkpoint(Point.ManifestRenamed) }
    }

    private suspend fun abandon(result: Result): Result = withContext(Dispatchers.IO) {
        try {
            checkpoint(Point.Finalize)
            if (Files.deleteIfExists(intent.toPath())) syncPresetDeletionDirectory(presets.directory.toPath())
            result
        } catch (_: Exception) {
            Result.RecoveryRequired
        }
    }

    private companion object {
        val libraryLocks = mutableMapOf<Path, WeakReference<Mutex>>()

        // Outgoing and incoming Activities share the lock for the same library.
        fun lockFor(directory: Path): Mutex = synchronized(libraryLocks) {
            libraryLocks.values.removeAll { it.get() == null }
            libraryLocks[directory]?.get() ?: Mutex().also { libraryLocks[directory] = WeakReference(it) }
        }

        const val MAX_INTENT_BYTES = 16 * 1024 * 1024
    }
}
