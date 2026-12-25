package com.daw.ui.studio

import kotlin.math.pow
import kotlin.math.roundToLong

/** Mirrors `dsp::kMaxTracks`; the native engine has exactly this many mixer slots. */
const val MAX_TRACKS = 16

/** Maximum number of clips on one track: recording refuses to start beyond this. */
const val MAX_CLIPS_PER_TRACK = 16

/**
 * Fixed project sample rate of the engine (docs/ARCHITECTURE.md): every imported
 * WAV is normalized to this rate by `dsp::WavImporter`.
 */
const val PROJECT_SAMPLE_RATE = 48_000

/**
 * Per-channel EQ state (Spec 008), mirrored 1:1 from `dsp::ChannelEqParams`.
 *
 * The defaults describe a complete bypass, exactly like the native `dsp::ChannelEqParams`:
 * legacy M2 projects that carry no `eq` object load with these values and sound unchanged.
 */
data class ChannelEqUi(
    val enabled: Boolean = false,
    val hpfEnabled: Boolean = false,
    val hpfFreqHz: Float = 80f,
    val lowGainDb: Float = 0f,
    val midGainDb: Float = 0f,
    val midFreqHz: Float = 1000f,
    val highGainDb: Float = 0f,
)

/**
 * Optional portable M3 values for one track role.
 *
 * A null field is intentionally different from a zero value: null leaves the
 * destination value unchanged, while zero is an authored value to apply.
 * Track IDs never enter this record; mapping is resolved by the caller.
 */
data class PortableRoleMixEntry(
    val role: TrackRole,
    val eq: ChannelEqUi? = null,
    val reverbSend: Float? = null,
)

data class PortableRoleMixCaptureResult(
    val mix: List<PortableRoleMixEntry> = emptyList(),
    val error: String? = null,
) {
    val isSuccess: Boolean get() = error == null
}

data class PortableRoleMixApplyResult(
    val snapshot: ProjectSnapshot? = null,
    val error: String? = null,
) {
    val isSuccess: Boolean get() = snapshot != null && error == null
}

/** Capture one value per role, using only an explicitly selected source track. */
internal fun capturePortableRoleMix(
    snapshot: ProjectSnapshot,
    sourceTrackIds: Map<TrackRole, Int>,
): PortableRoleMixCaptureResult {
    val selected = mutableListOf<PortableRoleMixEntry>()
    for ((role, trackId) in sourceTrackIds) {
        val track = snapshot.tracks.firstOrNull { it.id == trackId }
            ?: return PortableRoleMixCaptureResult(error = "Источник для роли ${role.name} не найден")
        if (track.role != role) {
            return PortableRoleMixCaptureResult(error = "Источник $trackId не имеет роли ${role.name}")
        }
        selected += PortableRoleMixEntry(role, track.eq, track.reverbSend)
    }
    return PortableRoleMixCaptureResult(selected)
}

/**
 * Applies role-scoped values as one immutable snapshot operation. A role with
 * several destination tracks is ambiguous unless its destination is explicit.
 */
internal fun applyPortableRoleMix(
    snapshot: ProjectSnapshot,
    mix: List<PortableRoleMixEntry>?,
    destinationTrackIds: Map<TrackRole, Int> = emptyMap(),
): PortableRoleMixApplyResult {
    if (mix == null) return PortableRoleMixApplyResult(snapshot)
    if (mix.map { it.role }.toSet().size != mix.size) {
        return PortableRoleMixApplyResult(error = "В portable role mix повторяется роль")
    }
    val tracks = snapshot.tracks.toMutableList()
    for (entry in mix) {
        val candidates = tracks.filter { it.role == entry.role }
        val targetId = destinationTrackIds[entry.role]
        val target = when {
            targetId != null -> candidates.firstOrNull { it.id == targetId }
            candidates.size == 1 -> candidates.single()
            candidates.isEmpty() -> return PortableRoleMixApplyResult(
                error = "Для роли ${entry.role.name} нет дорожки назначения",
            )
            else -> return PortableRoleMixApplyResult(
                error = "Для роли ${entry.role.name} требуется явная дорожка назначения",
            )
        } ?: return PortableRoleMixApplyResult(
            error = "Дорожка назначения $targetId не соответствует роли ${entry.role.name}",
        )
        val replacement = target.copy(
            eq = entry.eq ?: target.eq,
            reverbSend = entry.reverbSend ?: target.reverbSend,
        )
        tracks[tracks.indexOf(target)] = replacement
    }
    return PortableRoleMixApplyResult(snapshot.copy(tracks = tracks))
}

/** Master limiter state (Spec 008), mirrored 1:1 from `dsp::MasterLimiterParams`. */
data class MasterLimiterUi(
    val enabled: Boolean = false,
    val ceilingDb: Float = -0.3f,
    val releaseMs: Float = 80f,
) {
    companion object {
        /** Factory defaults of the limiter (used by the Reset button). */
        val Default = MasterLimiterUi()
    }
}

/** Defaults of a channel EQ (used by the Reset button and legacy project loading). */
val DefaultChannelEq = ChannelEqUi()

/**
 * Master reverb state (Spec 009), mirrored 1:1 from `dsp::ReverbParams`.
 *
 * The defaults describe a disabled reverb, so legacy projects that carry no
 * `masterReverb` object load with these values and sound unchanged.
 */
data class MasterReverbUi(
    val enabled: Boolean = false,
    val roomSize: Float = 0.55f,
    val damping: Float = 0.45f,
    val width: Float = 1.0f,
    val returnGain: Float = 0.50f,
) {
    companion object {
        /** Factory defaults of the reverb (used by the Reset button). */
        val Default = MasterReverbUi()
    }
}

/**
 * Log-spaced frequency grid of the EQ response curve: 64 points from 20 Hz to exactly
 * 20 kHz (`20 Hz * 1000^(i/63)`), sampled through the native `dsp::ChannelEq`.
 */
val EQ_CURVE_FREQS_HZ: DoubleArray = DoubleArray(64) { index ->
    val t = index.toDouble() / 63.0
    20.0 * 1000.0.pow(t)
}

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

/** Role of a track in the mix (Spec 014). Drives the role-based buses and unmasking. */
enum class TrackRole(val label: String, val nativeValue: Int) {
    VOCAL("Vocal", 0),
    BASS("Bass", 2),
    KEYS("Keys", 5),
    OTHER("Other", 6),
}

/** Authored routing of a Keys track into the M5 Riff or Bass bus. */
enum class M5KeysRole(val label: String, val nativeValue: Int) {
    RIFF("Riff", 0),
    BASS("Bass", 1),
}

/** Native M5 request. The project stores authored settings, not stream or cache state. */
data class M5SessionConfiguration(
    val enabled: Boolean = false,
    val keysTail: PresetKeysTailReturn = PresetKeysTailReturn(),
    val glue: PresetGlue = PresetGlue(enabled = false),
    val breathGroove: PresetBreathGroove = PresetBreathGroove(enabled = false),
    val ghost: PresetGhostHarmony = PresetGhostHarmony(enabled = false),
    val tuner: PresetMicroTuner = PresetMicroTuner(enabled = false, followAmount01 = 0f),
    val keysRoles: PresetKeysRoles = PresetKeysRoles(enabled = false),
    val voiceProfiles: PresetVoiceProfiles = PresetVoiceProfiles(),
    val voiceSections: List<ProjectVoiceSection> = emptyList(),
) {
    val requiredStreams: Int
        get() = if (!enabled) 0 else M5_PCM_STREAM or M5_MODULATION_STREAM or M5_HARMONIC_STREAM or
            (if (keysTail.enabled) M5_KEYS_WET_STREAM else 0)
}

internal const val M5_CONFIGURATION_WIRE_VERSION = 11
internal const val M5_PREPARATION_ALGORITHM_VERSION = 1
internal const val M5_CACHE_COMPATIBILITY_VERSION = 1
internal const val M5_PCM_STREAM = 1
internal const val M5_MODULATION_STREAM = 2
internal const val M5_HARMONIC_STREAM = 4
internal const val M5_KEYS_WET_STREAM = 8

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
    val eq: ChannelEqUi = ChannelEqUi(),
    /** Post-fader reverb send (Spec 009), `0f..1f`. */
    val reverbSend: Float = 0f,
    /** Role of the track in the mix (Spec 014). */
    val role: TrackRole = TrackRole.OTHER,
    /** M5 role for a Keys track; ignored for every other track role. */
    val m5KeysRole: M5KeysRole = M5KeysRole.RIFF,
)

data class ClipUi(
    val id: Int,
    val trackId: Int,
    val name: String,
    val startFrame: Long,
    val lengthFrames: Long,
    /**
     * Peak envelope of the **source file** of the clip in the `0f..1f` range.
     *
     * The values are prepared outside the UI thread (live envelope while recording, exact
     * bins read from the recorded WAV afterwards), the canvas only draws them. The
     * envelope covers the whole file, so a trim or a split only changes the drawn range
     * (see [peakBinRange]) and never stretches the waveform.
     */
    val waveformPeaks: List<Float> = emptyList(),
    /** WAV file of the clip; exported and loaded by the native mixer. */
    val wavPath: String? = null,
    /** Offset into [wavPath] where this clip starts (used by Split and by Trim). */
    val trimStartFrames: Long = 0,
    /** Frames of [wavPath]. The right trim handle cannot go past this limit. */
    val totalFrames: Long = 0,
)

/**
 * Result of a clip track move validation (Spec 013.1, D1–D3). The move itself only
 * rewrites `trackId`; the geometry (start/trim/length), the WAV path and the pitch
 * analysis data of the clip never change.
 */
enum class ClipTrackMoveStatus {
    OK,
    SAME_TRACK,
    NOT_FOUND,
    TARGET_FULL,
    RECORDING_TARGET,
}

/**
 * Validates a clip move onto [targetTrackId] without touching any state: a full
 * target lane (16 clips) and the track that is currently recording refuse the move,
 * a drop onto the source lane is a no-op.
 */
fun evaluateClipTrackMove(
    clips: List<ClipUi>,
    clipId: Int,
    targetTrackId: Int,
    recordingTrackId: Int? = null,
): ClipTrackMoveStatus {
    val clip = clips.firstOrNull { it.id == clipId } ?: return ClipTrackMoveStatus.NOT_FOUND
    if (clip.trackId == targetTrackId) return ClipTrackMoveStatus.SAME_TRACK
    if (recordingTrackId != null && targetTrackId == recordingTrackId) {
        return ClipTrackMoveStatus.RECORDING_TARGET
    }
    if (clips.count { it.trackId == targetTrackId } >= MAX_CLIPS_PER_TRACK) {
        return ClipTrackMoveStatus.TARGET_FULL
    }
    return ClipTrackMoveStatus.OK
}

/** Result of the offline WAV export, ready for the export dialog. */
enum class ExportProcessing { None, M4, M5 }

data class ExportProcessingStatus(
    val requested: ExportProcessing,
    val effective: ExportProcessing,
    val fallbackReason: M5PathStatus?,
    val requestId: ULong,
    val generation: ULong,
    val effectiveConfigurationIdentity: ULong? = null,
    val canSelectM4: Boolean = false,
) {
    companion object {
        internal const val WIRE_FIELDS = 7

        internal fun decode(fields: List<String>): ExportProcessingStatus? {
            if (fields.size != WIRE_FIELDS) return null
            val requested = ExportProcessing.entries.getOrNull(fields[0].toIntOrNull() ?: -1) ?: return null
            val effective = ExportProcessing.entries.getOrNull(fields[1].toIntOrNull() ?: -1) ?: return null
            val reason = M5PathStatus.entries.getOrNull(fields[2].toIntOrNull() ?: -1) ?: return null
            val identity = fields[5].toULongOrNull() ?: return null
            val selectedM4 = requested == ExportProcessing.M5 && effective == ExportProcessing.M4
            val canSelectM4 = when (fields[6]) {
                "0" -> false
                "1" -> true
                else -> return null
            }
            val hasM5Failure = reason != M5PathStatus.Disabled && reason != M5PathStatus.Ready
            if ((identity != 0uL) != (effective == ExportProcessing.M5 || selectedM4)) return null
            if (selectedM4 && !hasM5Failure) return null
            if (canSelectM4 && (requested != ExportProcessing.M5 || effective != ExportProcessing.None || !hasM5Failure)) return null
            return ExportProcessingStatus(
                requested, effective, reason.takeUnless { it == M5PathStatus.Disabled },
                fields[3].toULongOrNull() ?: return null, fields[4].toULongOrNull() ?: return null,
                identity.takeIf { it != 0uL },
                canSelectM4,
            )
        }
    }
}

data class WavExportResult(
    val ok: Boolean,
    val fileName: String = "",
    val location: String = "",
    val durationSeconds: Double = 0.0,
    val peakLinear: Float = 0.0f,
    val error: String = "",
    val processing: ExportProcessingStatus? = null,
)

/**
 * Spec 013.1: export range selection of the export dialog. Bars are 1-based;
 * `auto = true` renders the audible clips, `false` renders the bar window.
 */
data class ExportRangeUi(
    val auto: Boolean = true,
    val startBar: Int = 1,
    val endBar: Int = 2,
) {
    val isValid: Boolean get() = auto || endBar > startBar
}

/**
 * Converts a 1-based bar range into project frames for the offline export
 * (Spec 013.1). The grid matches the timeline: one beat lasts
 * `sampleRate * 60 / bpm * (4 / denominator)` frames, one bar holds [TimeSignatureUi.numerator]
 * of them. `endFrame <= 0` is only produced for an open-ended auto range.
 */
fun exportRangeFrames(
    range: ExportRangeUi,
    bpm: Double,
    timeSignature: TimeSignatureUi,
    sampleRate: Int = PROJECT_SAMPLE_RATE,
): Pair<Long, Long> {
    if (range.auto) {
        return 0L to 0L
    }
    val safeBpm = bpm.coerceAtLeast(1.0)
    val framesPerBeat = sampleRate * 60.0 / safeBpm * (4.0 / timeSignature.denominator.coerceAtLeast(1))
    val framesPerBar = framesPerBeat * timeSignature.numerator.coerceAtLeast(1)
    val startFrame = ((range.startBar - 1).coerceAtLeast(0) * framesPerBar).roundToLong()
    val endFrame = (range.endBar * framesPerBar).roundToLong()
    return startFrame to endFrame
}

/**
 * Error codes of the WAV import (Spec 013.1), mirrored 1:1 from
 * `dsp::WavImportError`. The JNI bridge returns the raw int, the UI renders
 * [message] directly in the status line.
 */
enum class WavImportError(val code: Int, val message: String) {
    OK(0, "OK"),
    FILE_NOT_FOUND(1, "Файл не найден"),
    BAD_HEADER(2, "Повреждённый заголовок WAV"),
    NO_FRAMES(3, "Файл не содержит фреймов"),
    TOO_MANY_CHANNELS(4, "Более двух каналов не поддерживается"),
    UNSUPPORTED_FORMAT(5, "Формат не поддерживается"),
    WRITE_ERROR(6, "Ошибка записи файла"),
    NOT_ENOUGH_SPACE(7, "Недостаточно места на диске"),
    TOO_LONG(8, "Файл слишком длинный"),
    ;

    companion object {
        fun fromCode(code: Int): WavImportError =
            entries.firstOrNull { it.code == code } ?: BAD_HEADER
    }
}

/** Successful WAV import: metadata of the normalized WAV in the session folder. */
data class WavImportSuccess(
    val dstPath: String,
    val channels: Int,
    val sampleRate: Int,
    val frames: Long,
    /** Exact peak envelope of the imported WAV, computed on Dispatchers.IO. */
    val waveformPeaks: List<Float> = emptyList(),
)

/**
 * Bins of the peak envelope that belong to the played fragment of a clip.
 *
 * The envelope covers the whole source file, so the trim of a clip is drawn by cutting
 * the bin range: the waveform is never stretched to the width of the clip.
 */
fun peakBinRange(
    peaks: List<Float>,
    trimStartFrames: Long,
    lengthFrames: Long,
    totalFrames: Long,
): IntRange {
    if (peaks.isEmpty() || lengthFrames <= 0L) return 0 until 0
    val size = peaks.size
    if (totalFrames <= 0L) return 0 until size
    val from = ((trimStartFrames.toDouble() / totalFrames) * size).toInt().coerceIn(0, size - 1)
    val to = (((trimStartFrames + lengthFrames).toDouble() / totalFrames) * size)
        .toInt()
        .coerceIn(from + 1, size)
    return from until to
}

/**
 * Immutable snapshot of the project state.
 *
 * The undo history and the JSON project files share this model: a snapshot carries
 * everything that has to survive an Undo / Redo or a restart of the app.
 */
data class ProjectSnapshot(
    val tracks: List<TrackUi>,
    val clips: List<ClipUi>,
    val bpm: Double,
    val timeSignature: TimeSignatureUi,
    val masterGainDb: Float,
    val masterLimiter: MasterLimiterUi = MasterLimiterUi(),
    val masterReverb: MasterReverbUi = MasterReverbUi(),
    /** Spec 014: display name of the applied style preset, if any. */
    val stylePresetName: String? = null,
    /** Spec 014: style intensity 0..2 (1 = preset as authored, 0 = bypass). */
    val styleIntensity: Float = 1.0f,
    /** Spec 014: the measured vocal analysis (formants + problem zones) of the project. */
    val voiceAnalysis: VoiceAnalysisUi? = null,
    val presetId: String? = null,
    /** Independent of the library: project open and history replay the applied M4 values. */
    val stylePreset: StylePreset? = null,
    val m5: M5StyleSettings = M5StyleSettings(),
    /** Absolute project intervals, independent of portable preset ownership. */
    val voiceSections: List<ProjectVoiceSection> = emptyList(),
    /** Register measurements for project media; never written into a style preset. */
    val voiceCalibration: Map<String, ProjectVoiceCalibration> = emptyMap(),
)

/** Bar.Beat.Tick position of the transport (bar and beat are 1-based, tick is 0..959). */
data class BarBeatTickUi(val bar: Int = 1, val beat: Int = 1, val tick: Int = 0) {
    fun format(): String = "%03d.%d.%03d".format(bar, beat, tick)
}

/**
 * One-shot request to bring a transport frame into the visible area of the timeline
 * (Spec 006 manual position input).
 *
 * [requestId] separates consecutive requests with the same frame: jumping to the
 * same Bar.Beat.Tick twice must scroll/verify every time, not just on the first.
 */
data class BringFrameIntoViewRequest(val frame: Long, val requestId: Int)

/** Immutable snapshot of the native engine, polled at 30-60 Hz outside the audio callback. */
data class EngineSnapshot(
    val rawPeakLeft: Float = 0f,
    val rawPeakRight: Float = 0f,
    val routedPeak: Float = 0f,
    val channelDifference: Float = 0f,
    val channelDuplicationDetected: Boolean = false,
    val streamDiagnostics: String = "Input stream not opened",
    val outputStreamDiagnostics: String = "Output stream not opened",
    val recordingError: String = "",
    val latencyMs: Double = 0.0,
    val autoLatencyEnabled: Boolean = true,
    val autoLatencyAvailable: Boolean = false,
    val autoLatencyOffsetFrames: Long = 0L,
    val totalLatencyOffsetFrames: Long = 0L,
    val captureOverruns: Long = 0,
    val outputXRuns: Int = -1,
    val recordingActive: Boolean = false,
    val playbackActive: Boolean = false,
    val transportActive: Boolean = false,
    val outputLive: Boolean = false,
    val outputStreamError: Boolean = false,
    val playheadFrames: Long = 0,
    val recordedFrames: Long = 0,
    val barBeatTick: BarBeatTickUi = BarBeatTickUi(),
    val masterPeakLeft: Float = 0f,
    val masterPeakRight: Float = 0f,
    val trackPeaks: List<Float> = emptyList(),
    val bpm: Double = 120.0,
    val metronomeEnabled: Boolean = false,
    val masterGainReductionDb: Float = 0f,
    val spectrumPublishedBlocks: Long = 0L,
    val spectrumComputedBlocks: Long = 0L,
    val reductionUpdateBlocks: Long = 0L,
    val spectrumDroppedBlocks: Long = 0L,
) {
    val hasOpenStream: Boolean
        get() = streamDiagnostics.isNotBlank() && streamDiagnostics != "Input stream not opened"
}

/** Connection state shown in the USB status pill of the Top Transport Bar. */
data class UsbStatusUi(
    val connected: Boolean = false,
    val live: Boolean = false,
    val error: Boolean = false,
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
