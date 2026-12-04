package com.daw.ui.components

import kotlin.math.max

/**
 * Pure mapping between pitch frames and canvas pixels.
 *
 * Kept outside the composable so the fit-to-width and first/last-frame guarantees can be
 * covered by plain JVM unit tests. A native pitch frame index is already a sample offset
 * inside the trimmed clip, so no `hopSize` multiplication belongs here.
 */
object PitchGeometry {
    /** Horizontal content position (before scroll) of a pitch frame. */
    fun frameX(frameIndex: Long, pxPerSample: Float): Float =
        frameIndex.coerceAtLeast(0L) * pxPerSample

    /** Vertical position of a fractional MIDI note inside the note rows. */
    fun midiY(midiFloat: Float, maxNote: Int, rowHeightPx: Float): Float =
        (maxNote - midiFloat + 0.5f) * rowHeightPx

    /**
     * Pixels per second of the initial fit zoom.
     *
     * The visible window is never shorter than [minVisibleSeconds], so a very short take
     * does not stretch past the canvas; longer takes fill the whole viewport width.
     */
    fun fitPxPerSecond(
        viewportWidthPx: Float,
        durationSeconds: Double,
        minVisibleSeconds: Float = 1f,
    ): Float {
        if (viewportWidthPx <= 0f) return 1f
        val visible = max(minVisibleSeconds.toDouble(), durationSeconds)
        return (viewportWidthPx / visible.coerceAtLeast(1e-6)).toFloat()
    }

    /** Frame range currently visible in the canvas, in native sample offsets. */
    fun visibleFrameRange(
        scrollX: Float,
        viewportWidthPx: Float,
        pxPerSample: Float,
    ): LongRange {
        val safePx = pxPerSample.coerceAtLeast(1e-9f)
        val first = (scrollX / safePx).toLong().coerceAtLeast(0L)
        val last = ((scrollX + viewportWidthPx) / safePx).toLong().coerceAtLeast(first)
        return first..last
    }
}
