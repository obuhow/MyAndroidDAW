package com.daw.ui.components

import kotlin.math.floor

/**
 * Maps a packed pitch frame onto the project timeline.
 *
 * The native analyser already stores `frameIndex` as a **sample offset** inside the
 * trimmed slice (`i * hopSize`), not as an ordinal frame number. The slice already starts
 * at `trimStartFrame` (the analyser reads `mono + trim`), so the absolute position is
 * `clipStartFrame + frameIndex`: the trim must not be added a second time or the curve
 * and the playhead would disagree by the whole pre-roll. Multiplying by `hopSize` would
 * shift the curve and the bar labels by a factor of 512.
 *
 * [hopSize] is kept for callers that need the frame spacing (for example the gap limit of
 * the drawn curve), but it is not part of the position calculation.
 */
data class PitchTimeline(
    val clipStartFrame: Long,
    val trimStartFrame: Long,
    val hopSize: Int,
    val sampleRate: Int,
    val bpm: Double,
    val beatsPerBar: Int,
) {
    private val safeSr: Int = sampleRate.coerceAtLeast(1)
    private val safeBeatsPerBar: Int = beatsPerBar.coerceAtLeast(1)
    private val safeBpm: Double = if (bpm > 1.0) bpm else 120.0

    val framesPerBeat: Double = safeSr * 60.0 / safeBpm
    val framesPerBar: Double = framesPerBeat * safeBeatsPerBar

    /** Frames elapsed since the first audible sample of the clip (the trim is excluded). */
    fun clipFrameOf(frameIndex: Long): Long = frameIndex.coerceAtLeast(0L)

    /** Absolute project frame of a pitch frame. */
    fun absoluteFrameOf(frameIndex: Long): Long = clipStartFrame + clipFrameOf(frameIndex)

    /** Absolute project time of a pitch frame, in seconds. */
    fun secondsOf(frameIndex: Long): Double = absoluteFrameOf(frameIndex) / safeSr.toDouble()

    /** Bar (1-based) and beat (1-based) of a pitch frame. */
    fun barBeatOf(frameIndex: Long): BarBeat {
        val frame = absoluteFrameOf(frameIndex)
        val barIndex = floor(frame / framesPerBar).toInt()
        val frameInBar = frame - barIndex * framesPerBar
        val beatIndex = floor(frameInBar / framesPerBeat).toInt()
        return BarBeat(bar = barIndex + 1, beat = beatIndex + 1)
    }
}

data class BarBeat(val bar: Int, val beat: Int)
