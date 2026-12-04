package com.daw.ui.components

import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.roundToInt

/** Confidence gates used by the header/inspector summary (Spec 013, package G). */
const val MPM_SUMMARY_CONFIDENCE = 0.8f
const val YIN_SUMMARY_CONFIDENCE = 0.6f

/**
 * Aggregate pitch statistics over the frames that are trustworthy enough to show.
 *
 * `minNote`/`maxNote` come from the 2 %/98 % MIDI percentiles so a single detection
 * outlier cannot stretch the roll over several octaves.
 */
data class PitchSummary(
    val voicedCount: Int,
    val minNote: Int,
    val maxNote: Int,
    val inTunePct: Int,
    val meanAbsCents: Float,
) {
    val hasData: Boolean get() = voicedCount > 0
}

fun confidenceThresholdFor(isMpm: Boolean): Float =
    if (isMpm) MPM_SUMMARY_CONFIDENCE else YIN_SUMMARY_CONFIDENCE

/** Voiced frames that survive the algorithm-specific confidence gate. */
fun confidentPitchFrames(frames: List<PitchFrame>, isMpm: Boolean): List<PitchFrame> {
    val threshold = confidenceThresholdFor(isMpm)
    return frames.filter {
        it.voiced && it.midiNote in 0..127 && it.confidence >= threshold
    }
}

/** Linear-interpolated percentile of an already filtered note list. */
fun midiPercentile(sortedNotes: List<Int>, percentile: Double): Int {
    if (sortedNotes.isEmpty()) return 0
    val p = percentile.coerceIn(0.0, 1.0)
    val position = p * (sortedNotes.size - 1).toDouble()
    val lower = floor(position).toInt()
    val upper = ceil(position).toInt()
    if (lower == upper) return sortedNotes[lower]
    val fraction = (position - lower).toFloat()
    return (sortedNotes[lower] + (sortedNotes[upper] - sortedNotes[lower]) * fraction)
        .roundToInt()
}

fun summarizePitch(frames: List<PitchFrame>): PitchSummary {
    if (frames.isEmpty()) {
        return PitchSummary(
            voicedCount = 0,
            minNote = 60,
            maxNote = 72,
            inTunePct = 0,
            meanAbsCents = 0f,
        )
    }
    val notes = frames.map { it.midiNote }.sorted()
    val inTune = frames.count { abs(it.cents) <= 15f }
    val meanAbs = frames.sumOf { abs(it.cents).toDouble() } / frames.size
    return PitchSummary(
        voicedCount = frames.size,
        minNote = midiPercentile(notes, 0.02),
        maxNote = midiPercentile(notes, 0.98),
        inTunePct = inTune * 100 / frames.size,
        meanAbsCents = meanAbs.toFloat(),
    )
}
