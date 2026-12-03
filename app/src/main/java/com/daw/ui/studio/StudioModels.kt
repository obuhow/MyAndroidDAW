package com.daw.ui.studio

import kotlin.math.pow

/** Mirrors `dsp::kMaxTracks`; the native engine has exactly this many mixer slots. */
const val MAX_TRACKS = 16

/** The two studio screens of the Top Transport Bar segment switch. */
enum class StudioTab(val label: String) {
    TIMELINE("Timeline"),
    MIXER("Mixer"),
}

/** Capture routing of a track: the Focusrite Solo pair (docs/ARCHITECTURE.md, section 4). */
enum class TrackInput(val label: String) {
    IN_1("In 1"),
    IN_2("In 2"),
    STEREO("St"),
}

data class TimeSignatureUi(val numerator: Int, val denominator: Int) {
    val label: String get() = "$numerator/$denominator"
}

data class TrackUi(
    val id: Int,
    val name: String,
    val input: TrackInput = TrackInput.IN_1,
    val armed: Boolean = false,
    val muted: Boolean = false,
    val solo: Boolean = false,
    val gainDb: Float = 0f,
    val pan: Float = 0f,
    val level: Float = 0f,
)

data class ClipUi(
    val id: Int,
    val trackId: Int,
    val name: String,
    val startFrame: Long,
    val lengthFrames: Long,
    /**
     * Peak envelope of the clip in the `0f..1f` range.
     *
     * The values are prepared outside the UI thread (live envelope while recording, exact
     * bins read from the recorded WAV afterwards), the canvas only draws them.
     */
    val waveformPeaks: List<Float> = emptyList(),
    /** WAV file of the clip; exported and loaded by the native mixer. */
    val wavPath: String? = null,
    /** Offset into [wavPath] where this clip starts (used by Split). */
    val trimStartFrames: Long = 0,
)

/** Recording take produced by the native capture worker and placed on a timeline track. */
data class RecordingTake(
    val trackId: Int,
    val wavPath: String,
    val startFrame: Long,
    val lengthFrames: Long,
)

/** Result of the offline WAV export, ready for the export dialog. */
data class WavExportResult(
    val ok: Boolean,
    val fileName: String = "",
    val location: String = "",
    val durationSeconds: Double = 0.0,
    val peakLinear: Float = 0.0f,
    val error: String = "",
)

/**
 * Cuts a part out of a peak envelope, keeping the envelope of the given frame range.
 *
 * Used by Split: the left and the right half of a clip keep the peaks of their own part
 * of the take instead of showing the envelope of the whole take.
 */
fun List<Float>.slicePeaks(fromFraction: Float, toFraction: Float): List<Float> {
    if (isEmpty()) return emptyList()
    val from = (fromFraction.coerceIn(0f, 1f) * size).toInt().coerceIn(0, size)
    val to = (toFraction.coerceIn(0f, 1f) * size).toInt().coerceIn(from, size)
    if (to <= from) return listOf(this[from.coerceAtMost(size - 1)])
    return subList(from, to).toList()
}

/** Bar.Beat.Tick position of the transport (bar and beat are 1-based, tick is 0..959). */
data class BarBeatTickUi(val bar: Int = 1, val beat: Int = 1, val tick: Int = 0) {
    fun format(): String = "%03d.%d.%03d".format(bar, beat, tick)
}

/** Immutable snapshot of the native engine, polled at 30-60 Hz outside the audio callback. */
data class EngineSnapshot(
    val rawPeakLeft: Float = 0f,
    val rawPeakRight: Float = 0f,
    val routedPeak: Float = 0f,
    val channelDifference: Float = 0f,
    val channelDuplicationDetected: Boolean = false,
    val streamDiagnostics: String = "Input stream not opened",
    val recordingError: String = "",
    val latencyMs: Double = 0.0,
    val captureOverruns: Long = 0,
    val playbackUnderruns: Long = 0,
    val recordingActive: Boolean = false,
    val playbackActive: Boolean = false,
    val transportActive: Boolean = false,
    val outputStreamError: Boolean = false,
    val playheadFrames: Long = 0,
    val recordedFrames: Long = 0,
    val barBeatTick: BarBeatTickUi = BarBeatTickUi(),
    val masterPeakLeft: Float = 0f,
    val masterPeakRight: Float = 0f,
    val trackPeaks: List<Float> = emptyList(),
    val bpm: Double = 120.0,
    val metronomeEnabled: Boolean = false,
) {
    val hasOpenStream: Boolean
        get() = streamDiagnostics.isNotBlank() && streamDiagnostics != "Input stream not opened"
}

/** Connection state shown in the USB status pill of the Top Transport Bar. */
data class UsbStatusUi(
    val connected: Boolean = false,
    val deviceName: String = "No input",
    val sampleRate: Int = 0,
    val latencyMs: Float = 0f,
)

/**
 * Shortens the Android product name for the transport pill.
 *
 * HyperOS reports USB inputs as `USB-Audio - Scarlett Solo USB`; the transport bar only
 * has room for the meaningful part of the name.
 */
fun compactDeviceName(name: String): String {
    val trimmed = name.trim()
    val usbAudioPrefix = "USB-Audio - "
    return if (trimmed.startsWith(usbAudioPrefix)) {
        trimmed.removePrefix(usbAudioPrefix).trim().ifEmpty { trimmed }
    } else {
        trimmed
    }
}

/** Parses the flat Oboe diagnostics string into labelled telemetry rows. */
fun parseStreamTelemetry(raw: String): Map<String, String> {
    if (raw.isBlank()) return emptyMap()
    return raw.split("·")
        .mapNotNull { chunk ->
            val parts = chunk.split("=", limit = 2)
            if (parts.size == 2) parts[0].trim() to parts[1].trim() else null
        }
        .toMap()
}

fun amplitudeToDb(amplitude: Float): Float {
    if (amplitude <= 0.00001f) return -60f
    return (20f * kotlin.math.log10(amplitude)).coerceIn(-60f, 6f)
}

fun faderPositionToDb(position: Float): Float = ((position - 1f) * 60f).coerceIn(-60f, 0f)

fun dbToFaderPosition(db: Float): Float = (1f + db / 60f).coerceIn(0f, 1f)

/** Linear gain of a fader value; matches `dsp::dbToLinear` with silence at <= -96 dB. */
fun dbToLinearGain(db: Float): Float =
    if (db <= -96f) 0f else 10f.pow(db / 20f)
