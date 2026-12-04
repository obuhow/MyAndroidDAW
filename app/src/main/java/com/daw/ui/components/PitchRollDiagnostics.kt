package com.daw.ui.components

import java.util.Locale

/**
 * Debug-only snapshot of the pitch-roll data and scale (package F1).
 *
 * The formatter is pure so it can be checked from a JVM test if needed; the sheet logs it
 * through [android.util.Log.d] only in debug builds.
 */
data class PitchRollLogData(
    val wavPath: String?,
    val algo: String,
    val frameCount: Int,
    val voicedCount: Int,
    val sampleRate: Int,
    val hopSize: Long,
    val trimStartFrames: Long,
    val lengthFrames: Long,
    val voicedMinMidi: Int?,
    val voicedMaxMidi: Int?,
    val clipSeconds: Double,
    val startBar: BarBeat,
    val endBar: BarBeat,
    val visibleFirstFrame: Long,
    val visibleLastFrame: Long,
    val firstVoicedX: Float?,
    val lastVoicedX: Float?,
    val pathPointCount: Int,
    val pathMinX: Float,
    val pathMaxX: Float,
    val canvasWidth: Int,
    val canvasHeight: Int,
)

fun formatPitchRollLog(data: PitchRollLogData): String = buildString {
    append("wav=").append(data.wavPath.orEmpty().substringAfterLast('/'))
    append(" algo=").append(data.algo)
    append(" frames=").append(data.frameCount).append('/').append(data.voicedCount)
    append(" sr=").append(data.sampleRate).append(" hop=").append(data.hopSize)
    append(" trim=").append(data.trimStartFrames).append(" len=").append(data.lengthFrames)
    append(" midi=").append(data.voicedMinMidi ?: "—").append("..").append(data.voicedMaxMidi ?: "—")
    append(" clip=").append(format("s", data.clipSeconds))
    append(" bars=").append(data.startBar.bar).append('.').append(data.startBar.beat)
        .append('-').append(data.endBar.bar).append('.').append(data.endBar.beat)
    append(" visible=").append(data.visibleFirstFrame).append("..").append(data.visibleLastFrame)
    append(" x=").append(data.firstVoicedX?.let { format("px", it) } ?: "—")
        .append("..").append(data.lastVoicedX?.let { format("px", it) } ?: "—")
    append(" path(").append(data.pathPointCount).append(")=")
        .append(format("px", data.pathMinX)).append("..").append(format("px", data.pathMaxX))
    append(" canvas=").append(data.canvasWidth).append('x').append(data.canvasHeight)
}

private fun format(unit: String, value: Double): String =
    String.format(Locale.US, "%.2f%s", value, unit)

private fun format(unit: String, value: Float): String =
    String.format(Locale.US, "%.1f%s", value, unit)
