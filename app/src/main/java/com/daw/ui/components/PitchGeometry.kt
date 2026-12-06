package com.daw.ui.components

import kotlin.math.floor
import kotlin.math.max
import kotlin.math.ceil
import kotlin.math.pow
import kotlin.math.log10

/**
 * Pure mapping between pitch frames, bar/beat grid and canvas pixels.
 *
 * Kept outside the composable so the fit-to-width and first/last-frame guarantees can be
 * covered by plain JVM unit tests. A native pitch frame index is already a sample offset
 * inside the trimmed clip, so no `hopSize` multiplication belongs here.
 *
 * ## Single source of scale (I1)
 *
 * [pxPerSecond] is computed once in `PitchRollSheet` and passed to the ruler, grid,
 * curve and playhead. All x-coordinates (bar lines, labels, frames, playhead) are derived
 * from it through the functions below, guaranteeing 1 px agreement.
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

    // ── Bar / beat grid helpers (I1, I2, I4) ──────────────────────────────────────

    /**
     * Content-x position of a beat, given the clip origin and pixels-per-second.
     *
     * This is the single formula used by the ruler labels, the grid lines and the
     * unit tests: `x = (beat * secPerBeat - originSec) * pxPerSecond`.
     */
    fun beatX(
        beatIndex: Long,
        secPerBeat: Double,
        originSec: Double,
        pxPerSecond: Float,
    ): Float = ((beatIndex * secPerBeat - originSec) * pxPerSecond).toFloat()

    /**
     * Beat index range that can touch the visible viewport, with a small margin.
     *
     * For normal scales the range is tight (at most a few extra beats at the edges).
     * When the window would produce more than [maxBeats] beats (pathological zoom or
     * extremely long clip), the range is clamped and the caller should reduce density
     * instead of dropping beats at the end (I4).
     *
     * @return Pair of (firstBeat, lastBeat) inclusive.
     */
    fun visibleBeatRange(
        scrollX: Float,
        viewportWidthPx: Float,
        pxPerSecond: Float,
        secPerBeat: Double,
        originSec: Double,
        marginPx: Float = 4f,
        maxBeats: Long = 2048L,
    ): LongRange {
        val safePps = pxPerSecond.coerceAtLeast(1e-9f)
        val safeSpb = if (secPerBeat.isFinite() && secPerBeat > 0.0) secPerBeat else 1.0
        val first = floor((originSec + (scrollX - marginPx) / safePps) / safeSpb).toLong()
        val last = ceil((originSec + (scrollX + viewportWidthPx + marginPx) / safePps) / safeSpb).toLong()
        val count = (last - first).coerceIn(0L, maxBeats)
        return first..(first + count)
    }

    /**
     * Choose a bar-label stride so that labels are at least [minLabelPx] apart.
     *
     * Returns 1 (every bar), 2, 5, 10, 20, … — always a value that keeps the visual
     * density readable on a 1280 px-wide tablet (I2).
     */
    fun barLabelStride(pxPerBar: Float, minLabelPx: Float = 50f): Int {
        if (pxPerBar <= 0f) return 1
        val approx = (minLabelPx / pxPerBar).coerceAtLeast(1f).toInt()
        // Round up to a "nice" number: 1, 2, 5, 10, 20, 50, …
        return when {
            approx <= 1 -> 1
            approx <= 2 -> 2
            approx <= 5 -> 5
            else -> {
                val mag = 10.0.pow(floor(log10(approx.toDouble()))).toInt()
                val norm = approx / mag
                when {
                    norm <= 1 -> mag
                    norm <= 2 -> 2 * mag
                    norm <= 5 -> 5 * mag
                    else -> 10 * mag
                }
            }
        }
    }

    /**
     * Screen-x position of a beat, i.e. content-x minus scroll.
     */
    fun screenX(contentX: Float, scrollX: Float): Float = contentX - scrollX

    // ── Playhead (J3) ────────────────────────────────────────────────────────────

    /**
     * Project frame where the clip's x = 0 sits: the timeline position of the clip.
     *
     * `trimStartFrames` is already consumed by the native analyser (the slice starts at
     * the trim), so it must not be added a second time; the engine's playback mapping
     * `source = trim + (playhead - clipStart)` puts the first audible sample of the
     * clip at `clipStartFrame`.
     */
    fun clipOriginFrame(clipStartFrame: Long, trimStartFrames: Long): Long =
        clipStartFrame.coerceAtLeast(0L)

    /**
     * Scroll offset that keeps the playhead visible while the transport runs or when
     * the sheet opens. Returns the current [scrollX] unchanged when the playhead is
     * already inside the "follow" band, so a stopped transport never moves the view.
     */
    fun followScrollX(
        playheadContentX: Float,
        scrollX: Float,
        viewportWidthPx: Float,
        maxScrollX: Float,
        bandFraction: Float = 0.2f,
    ): Float {
        if (viewportWidthPx <= 0f) return scrollX
        val band = (viewportWidthPx * bandFraction.coerceIn(0.05f, 0.5f)).coerceAtLeast(1f)
        val limit = maxScrollX.coerceAtLeast(0f)
        return when {
            playheadContentX < scrollX + band -> (playheadContentX - band).coerceIn(0f, limit)
            playheadContentX > scrollX + viewportWidthPx - band -> (playheadContentX - band).coerceIn(0f, limit)
            else -> scrollX
        }
    }

    /**
     * Content-x of the playhead inside the clip.
     * Returns a value even when the transport is before or after the clip (J3).
     */
    fun playheadContentX(
        playheadFrames: Long,
        originFrame: Long,
        sampleRate: Int,
        pxPerSecond: Float,
    ): Float {
        val value = ((playheadFrames - originFrame) / sampleRate.toFloat()) * pxPerSecond
        return if (value < 0f) 0f else value
    }

    /**
     * Reverse map a content-x position back to a transport frame (relative to project
     * origin, not clip-trim). Used for seek-by-tap/drag on the canvas or ruler.
     *
     * @param contentX Horizontal content position (before scroll).
     * @param originFrame Project frame at x = 0 (clip start).
     * @param sampleRate Samples per second.
     * @param pxPerSecond Current horizontal scale.
     * @return The nearest transport frame for this pixel position.
     */
    fun contentXToFrame(
        contentX: Float,
        originFrame: Long,
        sampleRate: Int,
        pxPerSecond: Float,
    ): Long {
        val safePps = pxPerSecond.coerceAtLeast(1e-9f)
        val sec = contentX / safePps
        return originFrame + (sec * sampleRate).toLong()
    }
}
