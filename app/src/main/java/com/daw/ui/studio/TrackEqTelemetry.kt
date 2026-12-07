package com.daw.ui.studio

import java.util.Locale
import kotlin.math.exp
import kotlin.math.ln

/** Accepts a track-slot read only when its owner generation stayed stable. */
internal fun <T> stableTrackReductionFrame(
    generationBefore: Long,
    values: T?,
    generationAfter: Long,
): T? {
    if (generationBefore <= 0L || generationBefore != generationAfter) return null
    return values
}

internal class EqTelemetrySample(val trackKey: String, val values: FloatArray)

internal fun currentEqTelemetry(
    sample: EqTelemetrySample?,
    trackKey: String,
    transportActive: Boolean,
    stale: Boolean,
): FloatArray? = sample?.takeIf { transportActive && !stale && it.trackKey == trackKey }?.values

internal data class EqDetectorReading(val detectorDbfs: Float?, val appliedGainDb: Float?) {
    fun label(channel: String, detectorLabel: String?): String = buildString {
        append(channel)
        if (detectorLabel != null) append("$detectorLabel ${formatDetectorDb(detectorDbfs)} · ")
        append("Gain ${appliedGainDb?.let { String.format(Locale.ROOT, "%.2f dB", it) } ?: "—"}")
    }
}

internal data class EqDetectorBand(
    val frequencyHz: Float,
    val thresholdDbfs: Float?,
    val left: EqDetectorReading,
    val right: EqDetectorReading?,
) {
    val channels: List<Pair<String, EqDetectorReading>>
        get() = if (right != null && right != left) {
            listOf("L " to left, "R " to right)
        } else {
            listOf("" to left)
        }

    val title: String
        get() = String.format(Locale.ROOT, "%.0f Гц", frequencyHz) +
            (thresholdDbfs?.let { " · Порог ${formatDetectorDb(it)}" } ?: "")
}

internal fun eqDetectorBand(
    frame: FloatArray?,
    index: Int,
    frequencyHz: Float,
    thresholdDbfs: Float?,
    stereo: Boolean,
    bypass: Boolean = false,
    staticCarve: Boolean = false,
): EqDetectorBand {
    val values = frame?.takeIf { it.size % (if (stereo) 4 else 2) == 0 }
    val threshold = thresholdDbfs?.takeIf { !staticCarve && it.isFinite() }
    fun reading(offset: Int) = EqDetectorReading(
        detectorDbfs = if (staticCarve) null
            else values?.getOrNull(offset)?.takeIf { it.isFinite() },
        appliedGainDb = if (bypass) null
            else values?.getOrNull(offset + 1)?.takeIf { it.isFinite() },
    )

    // Native R starts after the fixed-capacity L segment, not after the configured bands.
    val nativeBandCount = (values?.size ?: 0) / (if (stereo) 4 else 2)
    val hasBand = index in 0 until nativeBandCount
    val left = if (hasBand) reading(index * 2) else EqDetectorReading(null, null)
    val right = if (stereo && hasBand) reading(index * 2 + nativeBandCount * 2) else null
    return EqDetectorBand(frequencyHz, threshold, left, right)
}

private fun formatDetectorDb(value: Float?): String =
    value?.let { String.format(Locale.ROOT, "%.2f dBFS", it) } ?: "—"

internal fun eqDetectorMeterFraction(value: Float?): Float? =
    value?.takeIf { it.isFinite() }?.let { (it.coerceIn(-120f, 0f) + 120f) / 120f }

internal fun appliedStyleBandAtFrequency(frequencyHz: Double, centerHz: Double, reductionDb: Float): Float {
    val distance = ln(frequencyHz) - ln(centerHz)
    return (reductionDb * exp(-(distance * distance) / (2.0 * 0.5 * 0.5))).toFloat()
}
