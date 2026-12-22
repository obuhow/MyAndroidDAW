package com.daw.ui.studio

import org.json.JSONArray
import org.json.JSONObject

/** Project timeline positions at the engine's 48 kHz project sample rate; never preset data. */
data class ProjectVoiceSection(val startSample: Long, val endSample: Long, val profile: String)

/** Internal admission bound, not a product limit or an Auto-event memory budget. */
internal const val MAX_VOICE_SECTIONS = 128

internal fun List<ProjectVoiceSection>.toNativeVoiceSections(): LongArray {
    require(size <= MAX_VOICE_SECTIONS)
    forEachIndexed { index, section ->
        require(section.startSample >= 0 && section.endSample > section.startSample)
        require(index == 0 || this[index - 1].endSample <= section.startSample)
        require(section.profile == "chest" || section.profile == "falsetto")
    }
    return flatMap { listOf(it.startSample, it.endSample, if (it.profile == "chest") 1L else 2L) }
        .toLongArray()
}

internal fun JSONObject.readVoiceSections(): List<ProjectVoiceSection> {
    if (!has("voiceProfileSections")) return emptyList()
    val array = getJSONArray("voiceProfileSections")
    require(array.length() <= MAX_VOICE_SECTIONS)
    // Do not coerce fractional, floating-point, string or overflowing sample positions.
    fun JSONObject.sample(key: String): Long = when (val value = get(key)) {
        is Int -> value.toLong()
        is Long -> value
        else -> throw IllegalArgumentException("voiceProfileSections.$key: expected int64")
    }
    return List(array.length()) { index ->
        val section = array.getJSONObject(index)
        ProjectVoiceSection(section.sample("startSample"), section.sample("endSample"),
            section.get("profile") as? String ?: throw IllegalArgumentException("Invalid section profile"))
    }.also { it.toNativeVoiceSections() }
}

internal fun JSONObject.writeVoiceSections(sections: List<ProjectVoiceSection>) {
    sections.toNativeVoiceSections()
    put("voiceProfileSections", JSONArray().also { array ->
        sections.forEach { section -> array.put(JSONObject()
            .put("startSample", section.startSample).put("endSample", section.endSample)
            .put("profile", section.profile)) }
    })
}
