package com.daw.ui.studio

/** Portable bands and explicit mode intent; no calibration inference or renderer activation. */
internal data class VoiceProfileNativeBands(
    val presentMask: Int,
    val active: Int,
    val mode: Int,
    val chestVocal: FloatArray,
    val chestKeys: FloatArray,
    val falsettoVocal: FloatArray,
    val falsettoKeys: FloatArray,
)

internal fun PresetVoiceProfiles.toNativeBands(): VoiceProfileNativeBands {
    require(profiles.size <= 2 && profiles.map { it.id }.distinct().size == profiles.size)
    require(profiles.all { it.id == "chest" || it.id == "falsetto" })
    require(profiles.all { it.vocalBands.size <= 8 && it.keysBands.size <= 6 })
    require(active == null || profiles.any { it.id == active })
    require(mode == "manual" || mode == "auto")
    fun vocal(id: String) = profiles.find { it.id == id }?.vocalBands.orEmpty().flatMap {
        listOf(it.frequencyHz, it.q, it.thresholdDb, it.ratio, it.attackMs, it.releaseMs,
            it.depthDb, if (it.isActive) 1f else 0f)
    }.toFloatArray()
    fun keys(id: String) = profiles.find { it.id == id }?.keysBands.orEmpty().flatMap {
        listOf(it.frequencyHz, it.q, it.thresholdDb, it.ratio, it.attackMs, it.releaseMs,
            it.maxReductionDb, if (it.isActive) 1f else 0f)
    }.toFloatArray()
    return VoiceProfileNativeBands(
        profiles.fold(0) { mask, profile -> mask or (if (profile.id == "chest") 1 else 2) },
        when (active) { "chest" -> 1; "falsetto" -> 2; else -> 0 },
        if (mode == "auto") 1 else 0,
        vocal("chest"), keys("chest"), vocal("falsetto"), keys("falsetto"),
    )
}
