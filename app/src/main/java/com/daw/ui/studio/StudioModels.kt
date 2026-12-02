package com.daw.ui.studio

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
)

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
