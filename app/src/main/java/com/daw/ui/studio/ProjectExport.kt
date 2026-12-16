package com.daw.ui.studio

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

/** A native render may finish after cancellation. Only a current render can be published. */
internal suspend fun <Rendered, Result> runProjectExport(
    unavailable: Result,
    isCurrent: () -> Boolean,
    render: suspend () -> Rendered,
    publish: suspend (Rendered, validate: () -> Unit) -> Result,
    cleanup: () -> Unit,
): Result = withContext(Dispatchers.IO) {
    try {
        if (!isCurrent()) return@withContext unavailable
        val rendered = render()
        ensureActive()
        if (!isCurrent()) return@withContext unavailable
        publish(rendered) {
            ensureActive()
            check(isCurrent()) { "Export project is no longer active" }
        }
    } finally {
        cleanup()
    }
}
