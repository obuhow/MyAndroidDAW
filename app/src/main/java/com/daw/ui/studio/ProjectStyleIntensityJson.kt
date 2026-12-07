package com.daw.ui.studio

import org.json.JSONObject

/** Reads the project-owned style intensity; old project files default to authored 100%. */
fun JSONObject.readStyleIntensity(): Float =
    optDouble("styleIntensity", 1.0).toFloat().coerceIn(0f, 2f)

/** Writes style intensity as part of the persisted project snapshot. */
fun JSONObject.writeStyleIntensity(intensity: Float) {
    put("styleIntensity", intensity.toDouble())
}
