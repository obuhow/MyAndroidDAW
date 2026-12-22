package com.daw.ui.studio

import org.json.JSONArray
import org.json.JSONObject

/** Spec 017 measurement tied to a project clip's source interval, independent of preset bands. */
data class ProjectVoiceCalibration internal constructor(
    val clipId: Int,
    val trackId: Int,
    val wavPath: String,
    val trimStartFrames: Long,
    val lengthFrames: Long,
    val statistics: M5RegisterStatistics,
    /** Missing in projects saved before PCM verification. Those measurements require recalibration. */
    val pcmFingerprint: Long? = null,
) {
    internal fun matches(clip: ClipUi): Boolean =
        clipId == clip.id && trackId == clip.trackId && wavPath == clip.wavPath &&
            trimStartFrames == clip.trimStartFrames && lengthFrames == clip.lengthFrames
}

private const val CALIBRATION_KEY = "m5VoiceCalibration"
private const val CALIBRATION_VERSION = 1
private val registers = listOf("chest", "falsetto")

internal fun Map<String, ProjectVoiceCalibration>.forVocalClips(
    tracks: List<TrackUi>,
    clips: List<ClipUi>,
): Map<String, ProjectVoiceCalibration> = filter { (register, measurement) ->
    register in registers && tracks.any { it.id == measurement.trackId && it.role == TrackRole.VOCAL } &&
        clips.any(measurement::matches)
}

internal fun JSONObject.readVoiceCalibration(
    tracks: List<TrackUi>,
    clips: List<ClipUi>,
): Map<String, ProjectVoiceCalibration> {
    val calibration = optJSONObject(CALIBRATION_KEY) ?: return emptyMap()
    if (calibration.opt("version") != CALIBRATION_VERSION) return emptyMap()
    return buildMap {
        for (register in registers) {
            val measurement = calibration.optJSONObject(register)?.readMeasurement() ?: continue
            put(register, measurement)
        }
    }.forVocalClips(tracks, clips)
}

private fun JSONObject.readMeasurement(): ProjectVoiceCalibration? {
    fun frameCount(key: String): Long? = when (val value = opt(key)) {
        is Int -> value.toLong()
        is Long -> value
        else -> null
    }

    val clipId = opt("clipId") as? Int ?: return null
    val trackId = opt("trackId") as? Int ?: return null
    val path = (opt("wavPath") as? String)?.takeIf { it.isNotBlank() } ?: return null
    val trim = frameCount("trimStartFrames")?.takeIf { it >= 0 } ?: return null
    val length = frameCount("lengthFrames")?.takeIf { it > 0 } ?: return null
    val packed = optJSONArray("statistics") ?: return null
    if (packed.length() != M5RegisterStatistics.PACKED_SIZE) return null
    val values = DoubleArray(packed.length()) { index ->
        (packed.opt(index) as? Number)?.toDouble() ?: Double.NaN
    }
    val statistics = M5RegisterStatistics.decode(values) ?: return null
    val fingerprint = if (has("pcmFingerprint")) {
        val encoded = (opt("pcmFingerprint") as? String)?.takeIf {
            it.length == 16 && it.all { digit -> digit in '0'..'9' || digit in 'a'..'f' }
        } ?: return null
        encoded.toULongOrNull(16)?.toLong() ?: return null
    } else null
    return ProjectVoiceCalibration(clipId, trackId, path, trim, length, statistics, fingerprint)
}

internal fun JSONObject.writeVoiceCalibration(calibration: Map<String, ProjectVoiceCalibration>) {
    if (calibration.isEmpty()) return
    val json = JSONObject().put("version", CALIBRATION_VERSION)
    calibration.forEach { (register, measurement) ->
        val record = JSONObject()
            .put("clipId", measurement.clipId)
            .put("trackId", measurement.trackId)
            .put("wavPath", measurement.wavPath)
            .put("trimStartFrames", measurement.trimStartFrames)
            .put("lengthFrames", measurement.lengthFrames)
            .put("statistics", JSONArray(measurement.statistics.medians + measurement.statistics.scales))
        measurement.pcmFingerprint?.let {
            record.put("pcmFingerprint", it.toULong().toString(16).padStart(16, '0'))
        }
        json.put(register, record)
    }
    put(CALIBRATION_KEY, json)
}
