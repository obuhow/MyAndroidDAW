package com.daw.ui.components

import com.daw.ui.studio.ChannelEqUi
import java.util.Locale
import kotlin.math.ln
import kotlin.math.log10
import kotlin.math.roundToInt

/**
 * Geometry and formatting shared by the EQ graph (Spec 014).
 *
 * The graph is a dBFS view of the selected track: the level axis is fixed to
 * -60..+12 dB so a spectrum, a dynamic reduction and the channel EQ response can
 * share the same scale. Keeping the pure math here makes it unit-testable without
 * an Android/Compose runtime.
 */

const val EqGraphMinFreqHz = 20.0
const val EqGraphMaxFreqHz = 20000.0
const val EqGraphMinDb = -60f
const val EqGraphMaxDb = 12f

/** Silence threshold of the dynamic processing, in dBFS (Spec 014). */
const val EqSilenceThresholdDb = -50f

/** Boosting a track above this peak leaves no headroom before full scale. */
const val EqSafePeakDb = -1f

/** Frequency grid of the graph, in Hz. */
val EqFrequencyGridHz = listOf(50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0)

/** Level grid of the graph, in dB relative to full scale. */
val EqLevelGridDb = listOf(12f, 0f, -12f, -24f, -36f, -48f, -60f)

fun eqGraphXForFreq(freqHz: Double, width: Float, left: Float = 0f, right: Float = 0f): Float {
    val plotWidth = (width - left - right).coerceAtLeast(1f)
    val lo = ln(EqGraphMinFreqHz)
    val hi = ln(EqGraphMaxFreqHz)
    val clamped = freqHz.coerceIn(EqGraphMinFreqHz, EqGraphMaxFreqHz)
    val t = ((ln(clamped) - lo) / (hi - lo)).toFloat()
    return left + t * plotWidth
}

fun eqGraphFreqAtX(x: Float, width: Float, left: Float = 0f, right: Float = 0f): Double {
    val plotWidth = (width - left - right).coerceAtLeast(1f)
    val t = ((x - left) / plotWidth).coerceIn(0f, 1f).toDouble()
    val lo = ln(EqGraphMinFreqHz)
    val hi = ln(EqGraphMaxFreqHz)
    return kotlin.math.exp(lo + t * (hi - lo))
}

fun eqGraphYForDb(db: Float, height: Float, top: Float = 0f, bottom: Float = 0f): Float {
    val plotHeight = (height - top - bottom).coerceAtLeast(1f)
    val clamped = db.coerceIn(EqGraphMinDb, EqGraphMaxDb)
    val t = (clamped - EqGraphMinDb) / (EqGraphMaxDb - EqGraphMinDb)
    return top + (1f - t) * plotHeight
}

fun eqGraphDbAtY(y: Float, height: Float, top: Float = 0f, bottom: Float = 0f): Float {
    val plotHeight = (height - top - bottom).coerceAtLeast(1f)
    val t = (1f - ((y - top) / plotHeight)).coerceIn(0f, 1f)
    return EqGraphMinDb + t * (EqGraphMaxDb - EqGraphMinDb)
}

fun formatEqFrequency(freqHz: Double): String {
    if (!freqHz.isFinite() || freqHz <= 0.0) return "0"
    return if (freqHz >= 1000.0) {
        val k = freqHz / 1000.0
        if (k % 1.0 == 0.0) "${k.roundToInt()}k" else String.format(Locale.US, "%.1fk", k)
    } else {
        freqHz.roundToInt().toString()
    }
}

fun formatEqLevel(db: Float): String {
    if (!db.isFinite()) return "0"
    val rounded = db.roundToInt()
    return if (rounded > 0) "+$rounded" else rounded.toString()
}

fun formatEqGainDb(db: Float): String =
    if (db.isFinite()) String.format(Locale.US, "%+.1f дБ", db) else "0.0 дБ"

fun linearPeakToDb(peak: Float): Float? =
    if (peak.isFinite() && peak > 0f) 20f * log10(peak) else null

/** One measured text label, in canvas pixels. */
data class EqGraphLabel(
    val id: String,
    val text: String,
    val x: Float,
    val y: Float,
    val width: Float,
    val height: Float,
)

/**
 * Greedy label placement: keeps the first label of each collision group and drops
 * the later ones. Labels outside [left]..[right] / [top]..[bottom] are dropped too,
 * so nothing is ever drawn over the axis margins.
 */
fun placeEqGraphLabels(
    candidates: List<EqGraphLabel>,
    left: Float,
    top: Float,
    right: Float,
    bottom: Float,
    gap: Float = 2f,
): List<EqGraphLabel> {
    val placed = mutableListOf<EqGraphLabel>()
    for (candidate in candidates) {
        if (candidate.x < left || candidate.y < top ||
            candidate.x + candidate.width > right || candidate.y + candidate.height > bottom
        ) {
            continue
        }
        val collides = placed.any { other ->
            candidate.x < other.x + other.width + gap &&
                candidate.x + candidate.width + gap > other.x &&
                candidate.y < other.y + other.height + gap &&
                candidate.y + candidate.height + gap > other.y
        }
        if (!collides) placed += candidate
    }
    return placed
}

/** Largest positive channel-EQ gain, in dB. */
fun maxEqBoostDb(eq: ChannelEqUi): Float =
    maxOf(0f, eq.lowGainDb, eq.midGainDb, eq.highGainDb)

data class EqBandWarning(val label: String, val frequencyHz: Float, val gainDb: Float)

/**
 * Bands whose boost pushes the measured track peak above [safePeakDb]. An unknown
 * track level (transport stopped) never warns: there is nothing to compare yet.
 */
fun unsafeEqBands(
    eq: ChannelEqUi,
    trackPeakDb: Float?,
    safePeakDb: Float = EqSafePeakDb,
): List<EqBandWarning> {
    if (trackPeakDb == null || !trackPeakDb.isFinite()) return emptyList()
    return buildList {
        if (eq.lowGainDb > 0f && trackPeakDb + eq.lowGainDb > safePeakDb) {
            add(EqBandWarning("Low", 120f, eq.lowGainDb))
        }
        if (eq.midGainDb > 0f && trackPeakDb + eq.midGainDb > safePeakDb) {
            add(EqBandWarning("Mid", eq.midFreqHz, eq.midGainDb))
        }
        if (eq.highGainDb > 0f && trackPeakDb + eq.highGainDb > safePeakDb) {
            add(EqBandWarning("High", 8000f, eq.highGainDb))
        }
    }
}

fun isSilentTrack(trackPeakDb: Float?, thresholdDb: Float = EqSilenceThresholdDb): Boolean =
    trackPeakDb != null && trackPeakDb.isFinite() && trackPeakDb < thresholdDb
