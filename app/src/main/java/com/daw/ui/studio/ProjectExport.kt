package com.daw.ui.studio

import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

/** One export's provider outcome, independent of coroutine result delivery. */
internal class ExportPublication(
    private val lifecycle: EngineLifecycle,
    private val projectMutex: Mutex,
    private val isCurrentProject: () -> Boolean,
    private val owner: Job,
) {
    sealed interface State {
        data object NotStarted : State
        data object Preparing : State
        data object Aborted : State
        data object Authorized : State
        data object Published : State
        data class Failed(val cause: Throwable) : State
    }

    private val publicationState = AtomicReference<State>(State.NotStarted)
    val state: State get() = publicationState.get()

    fun isCurrent(): Boolean = lifecycle.readyToken() != 0L && isCurrentProject()

    /** Capture the editor and native inputs at the same committed project boundary. */
    suspend fun <Input> capture(input: () -> Input): Input? = projectMutex.withLock {
        owner.ensureActive()
        if (isCurrent()) input() else null
    }

    /** The pending provider entry is owned by this attempt until it is published or discarded. */
    suspend fun <Pending> publishPending(
        create: () -> Pending,
        copy: (Pending) -> Unit,
        publish: (Pending) -> Unit,
        discard: (Pending) -> Unit,
    ) {
        check(publicationState.compareAndSet(State.NotStarted, State.Preparing)) {
            "Export publication has already started"
        }
        val pending = try {
            owner.ensureActive()
            create()
        } catch (failure: Throwable) {
            publicationState.set(State.Aborted)
            throw failure
        }
        try {
            copy(pending)
            authorize()
            // No suspension between authorization, the synchronous update and its outcome.
            publish(pending)
            publicationState.set(State.Published)
        } catch (failure: Throwable) {
            publicationState.set(if (state == State.Authorized) State.Failed(failure) else State.Aborted)
            runCatching { discard(pending) }.exceptionOrNull()?.let { cleanupFailure ->
                if (cleanupFailure !== failure) failure.addSuppressed(cleanupFailure)
            }
            throw failure
        }
    }

    private suspend fun authorize() {
        projectMutex.withLock {
            check(isCurrentProject()) { "Export project is no longer active" }
            check(lifecycle.publish {
                // The original caller Job's state read is the linearization point.
                // Both ownership guards are held and the one-shot claim excludes duplicates.
                owner.ensureActive()
                publicationState.set(State.Authorized)
            }) { "Export session is no longer active" }
        }
    }
}

/** A native render may finish after cancellation. Only a current render can be published. */
internal suspend fun <Rendered, Result> runProjectExport(
    unavailable: Result,
    isCurrent: () -> Boolean,
    render: suspend () -> Rendered,
    publish: suspend (Rendered) -> Result,
    cleanup: () -> Unit,
): Result = withContext(Dispatchers.IO) {
    try {
        if (!isCurrent()) return@withContext unavailable
        val rendered = render()
        ensureActive()
        if (!isCurrent()) return@withContext unavailable
        publish(rendered)
    } finally {
        cleanup()
    }
}
