package com.daw.ui.studio

import kotlin.math.exp
import kotlin.math.ln

/** Accepts a track-slot read only when its owner generation stayed stable. */
internal fun stableTrackReductionFrame(
    generationBefore: Long,
    values: List<Float>?,
    generationAfter: Long,
): List<Float>? {
    if (generationBefore <= 0L || generationBefore != generationAfter) return null
    return values
}

/** Native payload layout is [all L bands, all R bands]. */
internal fun reductionChannels(values: List<Float>, bandCount: Int, bandIndex: Int): Pair<Float, Float> {
    val left = values.getOrElse(bandIndex) { 0f }
    return left to values.getOrElse(bandIndex + bandCount) { left }
}

internal fun appliedStyleBandAtFrequency(frequencyHz: Double, centerHz: Double, reductionDb: Float): Float {
    val distance = ln(frequencyHz) - ln(centerHz)
    return (reductionDb * exp(-(distance * distance) / (2.0 * 0.5 * 0.5))).toFloat()
}
