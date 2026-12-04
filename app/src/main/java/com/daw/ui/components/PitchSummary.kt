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
    /** Signed mean deviation in cents: positive = sung sharp, negative = sung flat. */
    val meanCents: Float = 0f,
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

/**
 * Robust vertical range for the pitch roll (Spec 013, package N1).
 *
 * The center is the median MIDI of the voiced frames; only frames within
 * 14 semitones of that median take part, then the 2 %/98 % percentiles of the
 * surviving notes are padded by ±3 semitones. A handful of high detection
 * outliers can no longer stretch the roll over several octaves.
 *
 * Returns null for an empty frame list (caller falls back to a default range).
 */
fun robustPitchRange(frames: List<PitchFrame>): IntRange? {
    if (frames.isEmpty()) return null
    val notes = frames.map { it.midiNote }
    val median = midiPercentile(notes.sorted(), 0.5)
    val windowed = notes
        .filter { abs(it - median) <= 14 }
        .sorted()
    val min = (midiPercentile(windowed, 0.02) - 3).coerceIn(0, 127)
    val max = (midiPercentile(windowed, 0.98) + 3).coerceIn(0, 127)
    return min..max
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
    val meanSigned = frames.sumOf { it.cents.toDouble() } / frames.size
    return PitchSummary(
        voicedCount = frames.size,
        minNote = midiPercentile(notes, 0.02),
        maxNote = midiPercentile(notes, 0.98),
        inTunePct = inTune * 100 / frames.size,
        meanAbsCents = meanAbs.toFloat(),
        meanCents = meanSigned.toFloat(),
    )
}

/**
 * Mean absolute deviation in cents (P3), the single figure shown for both algorithms.
 *
 * Only voiced frames inside `0..127` with a confidence at or above the algorithm's gate
 * take part. The absolute value is averaged, so a frame at +20¢ and a frame at −20¢ give
 * 20¢ — the signed mean would cancel them to 0¢ and hide the drift. Returns 0 for no
 * confident frames.
 */
fun meanAbsDeviationCents(frames: List<PitchFrame>, isMpm: Boolean): Float {
    val confident = confidentPitchFrames(frames, isMpm)
    if (confident.isEmpty()) return 0f
    return (confident.sumOf { abs(it.cents).toDouble() } / confident.size).toFloat()
}
