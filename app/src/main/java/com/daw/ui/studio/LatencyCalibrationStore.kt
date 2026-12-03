package com.daw.ui.studio

import android.content.Context
import org.json.JSONObject

/**
 * Per-device round-trip latency calibration (Spec 010).
 *
 * Stores the manual offset and the auto-latency toggle for each input device id, so a
 * reconnecting USB interface keeps its calibration. The persistence uses SharedPreferences
 * (one JSON object per device id) and is intentionally tiny and allocation-light on the
 * control thread.
 */
data class LatencyCalibration(
    val deviceId: Int,
    val manualOffsetMs: Float = 0f,
    val autoEnabled: Boolean = true,
    val autoOffsetFrames: Long = 0L,
)

class LatencyCalibrationStore(context: Context) {
    private val preferences =
        context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    fun load(deviceId: Int): LatencyCalibration? {
        val raw = preferences.getString(key(deviceId), null) ?: return null
        return runCatching {
            val json = JSONObject(raw)
            LatencyCalibration(
                deviceId = json.optInt("deviceId", deviceId),
                manualOffsetMs = json.optDouble("manualOffsetMs", 0.0).toFloat(),
                autoEnabled = json.optBoolean("autoEnabled", true),
                autoOffsetFrames = json.optLong("autoOffsetFrames", 0L),
            )
        }.getOrNull()
    }

    fun save(deviceId: Int, calibration: LatencyCalibration) {
        val json = JSONObject()
            .put("deviceId", deviceId)
            .put("manualOffsetMs", calibration.manualOffsetMs.toDouble())
            .put("autoEnabled", calibration.autoEnabled)
            .put("autoOffsetFrames", calibration.autoOffsetFrames)
        preferences.edit().putString(key(deviceId), json.toString()).apply()
    }

    // Convenience aliases for callers that prefer primitive arguments.
    fun save(deviceId: Int, manualOffsetMs: Float, autoEnabled: Boolean = true) {
        save(deviceId, LatencyCalibration(deviceId, manualOffsetMs, autoEnabled))
    }

    fun get(deviceId: Int): LatencyCalibration? = load(deviceId)

    fun getCalibration(deviceId: Int): LatencyCalibration? = load(deviceId)

    fun loadCalibration(deviceId: Int): LatencyCalibration? = load(deviceId)

    fun put(deviceId: Int, calibration: LatencyCalibration) = save(deviceId, calibration)

    fun set(deviceId: Int, calibration: LatencyCalibration) = save(deviceId, calibration)

    fun setManualOffsetMs(deviceId: Int, offsetMs: Float) {
        val existing = load(deviceId)
        save(deviceId, LatencyCalibration(deviceId, offsetMs, existing?.autoEnabled ?: true, existing?.autoOffsetFrames ?: 0L))
    }

    fun manualOffsetMs(deviceId: Int): Float = load(deviceId)?.manualOffsetMs ?: 0f

    fun delete(deviceId: Int) {
        preferences.edit().remove(key(deviceId)).apply()
    }

    fun clear() {
        preferences.edit().clear().apply()
    }

    private fun key(deviceId: Int): String = "device_$deviceId"

    private companion object {
        const val PREFS_NAME = "daw_latency_calibration"
    }
}