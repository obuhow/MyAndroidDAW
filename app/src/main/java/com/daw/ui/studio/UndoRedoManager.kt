package com.daw.ui.studio

/**
 * Bounded undo / redo history (Spec 006).
 *
 * The manager stores immutable snapshots of the project. It is deliberately free of any
 * Compose or Android dependency: the studio shell pushes a snapshot before an action and
 * asks the manager for the previous state when the user hits Undo.
 *
 * A continuous gesture (Move, Trim, fader drag) pushes **one** snapshot - when the
 * gesture ends - so a single drag cannot fill the whole history.
 */
class UndoRedoManager<T>(val maxSteps: Int = DEFAULT_MAX_STEPS) {

    private val past = ArrayDeque<T>()
    private val future = ArrayDeque<T>()

    /** True while a previous state can be restored. */
    val canUndo: Boolean get() = past.isNotEmpty()

    /** True while a state that was undone can be restored. */
    val canRedo: Boolean get() = future.isNotEmpty()

    /** Number of steps that can be undone. */
    val undoSteps: Int get() = past.size

    /** Number of steps that can be redone. */
    val redoSteps: Int get() = future.size

    /**
     * Records [state] as the state **before** a new action.
     *
     * The redo stack is cleared: after a new action the undone states are not reachable
     * any more. The oldest snapshot is dropped when the history grows beyond [maxSteps].
     */
    fun push(state: T) {
        past.addLast(state)
        while (past.size > maxSteps) {
            past.removeFirst()
        }
        future.clear()
    }

    /**
     * Returns the state before the last action, or `null` when the history is empty.
     *
     * [current] is the state that is being replaced; it is pushed onto the redo stack.
     */
    fun undo(current: T, restore: (T) -> Boolean = { true }): T? {
        val previous = past.lastOrNull() ?: return null
        if (!restore(previous)) return null
        past.removeLast()
        future.addLast(current)
        while (future.size > maxSteps) {
            future.removeFirst()
        }
        return previous
    }

    /**
     * Returns the state that was undone last, or `null` when the redo stack is empty.
     *
     * [current] is the state that is being replaced; it is pushed onto the undo stack.
     */
    fun redo(current: T, restore: (T) -> Boolean = { true }): T? {
        val next = future.lastOrNull() ?: return null
        if (!restore(next)) return null
        future.removeLast()
        past.addLast(current)
        while (past.size > maxSteps) {
            past.removeFirst()
        }
        return next
    }

    internal fun target(undo: Boolean): T? = (if (undo) past else future).lastOrNull()

    internal suspend fun restore(current: T, undo: Boolean, apply: suspend (T) -> Boolean): T? {
        // Production callers serialize mutations across apply's suspension.
        val source = if (undo) past else future
        val destination = if (undo) future else past
        val target = source.lastOrNull() ?: return null
        if (!apply(target)) return null
        check(source.lastOrNull() === target) { "History changed during restore" }
        source.removeLast()
        destination.addLast(current)
        if (destination.size > maxSteps) destination.removeFirst()
        return target
    }

    internal fun rewrite(transform: (T) -> T) {
        for (index in past.indices) past[index] = transform(past[index])
        for (index in future.indices) future[index] = transform(future[index])
    }

    /** Drops the whole history (used when a different project is opened). */
    fun clear() {
        past.clear()
        future.clear()
    }

    companion object {
        /** Spec 006: the history keeps at most ten steps. */
        const val DEFAULT_MAX_STEPS = 10
    }
}
