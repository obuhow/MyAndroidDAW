package com.daw.ui.studio

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

/** Keeps cleanup on the worker even if withContext discards the prepared result. */
internal suspend fun <T> commitPreparedWavImport(
    isCurrent: () -> Boolean,
    prepare: suspend () -> T,
    commit: suspend (T, accept: () -> Unit) -> Unit,
    finish: (accepted: Boolean) -> Unit,
): Boolean {
    var accepted = false
    try {
        if (!isCurrent()) return false
        val prepared = withContext(Dispatchers.IO) { prepare() }
        currentCoroutineContext().ensureActive()
        if (!isCurrent()) return false
        // The commit rechecks identity under the timeline lock. Once a native slot is
        // published, cancellation must allow the editor to accept it or roll it back.
        withContext(NonCancellable) { commit(prepared) { accepted = true } }
        return accepted
    } finally {
        withContext(NonCancellable + Dispatchers.IO) { finish(accepted) }
    }
}
