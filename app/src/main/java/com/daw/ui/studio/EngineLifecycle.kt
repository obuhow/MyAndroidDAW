package com.daw.ui.studio

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withContext
import kotlin.coroutines.EmptyCoroutineContext

sealed interface EngineState {
    data object Initializing : EngineState
    data object Ready : EngineState
    data class Error(val message: String) : EngineState
    data object Closed : EngineState
}

internal class EngineLifecycle(
    private val create: () -> Long,
    private val destroy: (Long) -> Unit,
    private val dispatcher: CoroutineDispatcher = Dispatchers.IO,
) {
    private val lock = Any()
    private val mutableState = MutableStateFlow<EngineState>(EngineState.Initializing)
    val state = mutableState.asStateFlow()
    private var creationStarted = false
    private var token = 0L

    suspend fun initialize() {
        synchronized(lock) {
            if (creationStarted || mutableState.value != EngineState.Initializing) {
                return
            }
            creationStarted = true
        }
        try {
            withContext(dispatcher) { createOnWorker() }
        } catch (cancelled: CancellationException) {
            release()
            throw cancelled
        }
    }

    private suspend fun createOnWorker() {
        if (state.value != EngineState.Initializing) return
        val context = currentCoroutineContext()
        var unclaimed = 0L
        try {
            context.ensureActive()
            unclaimed = create()
            // Transfer on this dispatcher, before withContext can discard a result
            // on cancellation. Until transfer succeeds, this worker owns the token.
            synchronized(lock) {
                context.ensureActive()
                if (mutableState.value != EngineState.Initializing) return@synchronized
                if (unclaimed == 0L) {
                    mutableState.value = EngineState.Error("Could not create the audio engine")
                } else {
                    token = unclaimed
                    unclaimed = 0L
                    mutableState.value = EngineState.Ready
                }
            }
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (failure: Exception) {
            fail(failure)
        } catch (failure: LinkageError) {
            fail(failure)
        } finally {
            if (unclaimed != 0L) destroy(unclaimed)
        }
    }

    private fun fail(failure: Throwable) = synchronized(lock) {
        if (mutableState.value == EngineState.Initializing) {
            mutableState.value = EngineState.Error(failure.message ?: "Could not create the audio engine")
        }
    }

    fun readyToken(): Long = synchronized(lock) { token }

    // Only short state updates are allowed here. JNI and file I/O stay outside lock.
    fun publish(update: () -> Unit): Boolean = synchronized(lock) {
        if (token == 0L) return false
        update()
        true
    }

    fun <T> runReady(operation: (Long) -> T): T? {
        val handle = readyToken()
        if (handle == 0L) return null
        val result = operation(handle)
        return if (readyToken() == handle) result else null
    }

    fun release() {
        val retired = synchronized(lock) {
            val handle = token
            token = 0L
            mutableState.value = EngineState.Closed
            handle
        }
        if (retired != 0L) {
            dispatcher.dispatch(EmptyCoroutineContext) { destroy(retired) }
        }
    }
}
