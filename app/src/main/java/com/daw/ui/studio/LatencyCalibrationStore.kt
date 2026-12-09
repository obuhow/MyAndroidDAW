package com.daw.ui.studio

import android.content.Context
import org.json.JSONObject

internal data class CalibrationKey(
    val inputId: Int,
    val outputId: Int,
    val captureProfile: Int,
    val sampleRate: Int,
    val inputRoute: String = "",
    val outputRoute: String = "",
) {
    val preferenceKey: String
        get() = "device_${inputId}_route_${outputId}_${captureProfile}_rate_${sampleRate}" +
            "_${inputRoute.length}:${inputRoute}$outputRoute"
}

internal data class LatencyCalibration(
    val manualOffsetMs: Float = 0f,
    val autoEnabled: Boolean = true,
    val autoOffsetFrames: Long = 0L,
)

internal class LatencyCalibrationStore(
    private val read: (String) -> String?,
    private val write: (String, String) -> Unit,
) {
    constructor(context: Context) : this(
        context.applicationContext.getSharedPreferences("daw_latency_calibration", Context.MODE_PRIVATE),
    )

    private constructor(preferences: android.content.SharedPreferences) : this(
        { preferences.getString(it, null) },
        { key, value -> preferences.edit().putString(key, value).apply() },
    )

    fun load(key: CalibrationKey): LatencyCalibration? = runCatching {
        val json = JSONObject(read(key.preferenceKey) ?: return null)
        val manual = json.getDouble("manualOffsetMs").toFloat()
        require(json.getInt("deviceId") == key.inputId && manual.isFinite())
        LatencyCalibration(
            manualOffsetMs = manual.coerceIn(-50f, 100f),
            autoEnabled = json.getBoolean("autoEnabled"),
            autoOffsetFrames = json.getLong("autoOffsetFrames"),
        )
    }.getOrNull()

    fun save(key: CalibrationKey, calibration: LatencyCalibration) {
        val json = JSONObject()
            .put("deviceId", key.inputId)
            .put("manualOffsetMs", calibration.manualOffsetMs.toDouble())
            .put("autoEnabled", calibration.autoEnabled)
            .put("autoOffsetFrames", calibration.autoOffsetFrames)
        write(key.preferenceKey, json.toString())
    }
}

/** Stored values have no bearing on whether the native stream clocks are valid. */
internal class LatencyCalibrationSelection(private val store: LatencyCalibrationStore) {
    private var key: CalibrationKey? = null
    private var editedWithoutRoute = false
    var value = LatencyCalibration()
        private set
    val hasRoute: Boolean get() = key != null

    fun reset() {
        key = null
        editedWithoutRoute = false
        value = LatencyCalibration()
    }

    fun open(route: CalibrationKey) {
        if (route == key) return
        val stored = store.load(route) ?: LatencyCalibration()
        value = if (editedWithoutRoute) value.copy(autoOffsetFrames = stored.autoOffsetFrames) else stored
        key = route
        if (editedWithoutRoute) store.save(route, value)
        editedWithoutRoute = false
    }

    fun edit(calibration: LatencyCalibration) {
        if (calibration == value) return
        value = calibration
        val route = key
        if (route == null) editedWithoutRoute = true else store.save(route, value)
    }
}
