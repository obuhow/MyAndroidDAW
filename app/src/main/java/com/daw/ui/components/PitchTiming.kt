package com.daw.ui.components

import kotlin.math.floor

/**
 * Maps a packed pitch frame onto the project timeline.
 *
 * A pitch frame is stored relative to the *trimmed* start of the clip, so its absolute
 * position is `clipStartFrame + trimStartFrame + frameIndex * hopSize`. Forgetting the
 * trim offset shifts the ruler and the inspector by the whole trimmed pre-roll.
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
    private val safeHop: Int = hopSize.coerceAtLeast(1)
    private val safeBeatsPerBar: Int = beatsPerBar.coerceAtLeast(1)
    private val safeBpm: Double = if (bpm > 1.0) bpm else 120.0

    val framesPerBeat: Double = safeSr * 60.0 / safeBpm
    val framesPerBar: Double = framesPerBeat * safeBeatsPerBar

    /** Frames elapsed inside the audible (trimmed) clip. */
    fun clipFrameOf(frameIndex: Long): Long = trimStartFrame + frameIndex.coerceAtLeast(0L) * safeHop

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
