package com.daw.ui.studio

/**
 * Groups continuous control updates into one committed edit.
 *
 * The UI calls [begin] before a drag and [finish] on completion (including cancellation
 * of the pointer gesture). A reset uses the same pair, so unchanged resets are no-ops.
 */
class ProjectEditController<T> {
    private var before: T? = null

    fun begin(snapshot: T) {
        if (before == null) before = snapshot
    }

    /** Returns the previous snapshot exactly once when the edit changed state. */
    fun finish(snapshot: T): T? {
        val previous = before ?: return null
        before = null
        return previous.takeIf { it != snapshot }
    }

    fun rewrite(transform: (T) -> T) {
        before = before?.let(transform)
    }

    fun cancel() {
        before = null
    }
}
