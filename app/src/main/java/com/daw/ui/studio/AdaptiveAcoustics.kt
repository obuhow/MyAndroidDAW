package com.daw.ui.studio

data class AdaptiveAcoustics(
    val enabled: Boolean = false,
    val microTuner: PresetMicroTuner = PresetMicroTuner(),
    val timbralMirror: PresetTimbralMirror = PresetTimbralMirror(),
    val sympatheticResonator: PresetResonator = PresetResonator(),
    val breathGroove: PresetBreathGroove = PresetBreathGroove(),
    val glue: PresetGlue = PresetGlue(),
    val ghostHarmony: PresetGhostHarmony = PresetGhostHarmony(),
)

data class PresetMicroTuner(
    val enabled: Boolean = true,
    val followAmount01: Float = 1f,
    val fusionFrictionCents: Float = 0f,
    val maxShiftCents: Float = 50f,
    val slewCentsPerSec: Float = 40f,
    val justIntonation: Boolean = false,
    val jiScope: String = "track_global",
)

data class PresetTimbralMirror(
    val enabled: Boolean = true,
    val deepLowMaxDb: Float = 3f,
    val airMaxDb: Float = 2.5f,
    val lowerMidMaxCutDb: Float = 3.5f,
    val articulationMaxDb: Float = 2f,
    val smoothingMs: Float = 15f,
)

data class PresetResonator(
    val enabled: Boolean = true,
    val maxVoices: Int = 8,
    val mode: String = "modal_biquad",
    val q: Float = 160f,
    val wetGainDb: Float = -18f,
)

data class PresetBreathGroove(
    val enabled: Boolean = true,
    val maxDuckDb: Float = 1.5f,
    val bellowsPolarity: Boolean = false,
    val tremoloDepth: Float = 0.35f,
    val tremoloDivision: Int = 2,
    val stereoPhaseDeg: Int = 90,
    val microDetuneMs: Float = 0.10f,
)

data class PresetGlue(
    val enabled: Boolean = true,
    val driveDb: Float = 6f,
    val bias: Float = 0.08f,
    val mix: Float = 1f,
    val oversample2x: Boolean = true,
)

internal const val MIN_GHOST_SUSTAIN_MS = 150
internal val GHOST_INTERVALS = setOf(3, 4, 8, 9)

data class PresetGhostHarmony(
    val enabled: Boolean = true,
    val levelDb: Float = -27f,
    val lpfHz: Float = 3000f,
    val minSustainMs: Int = MIN_GHOST_SUSTAIN_MS,
    val justIntonation: Boolean = false,
    val allowSixths: Boolean = true,
    val allowedIntervals: List<Int>? = null,
) {
    internal val intervalMask: Int
        get() = (allowedIntervals ?: GHOST_INTERVALS).fold(0) { mask, semitones ->
            mask or (1 shl semitones)
        }
}

data class VoiceProfile(
    val id: String,
    val name: String,
    val formantsHz: List<Float> = emptyList(),
    val boom: Boolean = false,
    val resonance: Boolean = false,
    val sibilance: Boolean = false,
    val vocalBands: List<StyleBand> = emptyList(),
    val keysBands: List<StyleUnmaskBand> = emptyList(),
    val measuredFromClipId: String = "",
)

data class PresetVoiceProfiles(
    val active: String? = null,
    val profiles: List<VoiceProfile> = emptyList(),
    /** Authored intent only; Auto requires valid project calibration before activation. */
    val mode: String = "manual",
)

data class PresetKeysRoles(
    val enabled: Boolean = true,
    val bassProtect01: Float = 1f,
    val riffMaxCutDb: Float = 6f,
    val riffDuckDb: Float = 2f,
    val defaultRole: String = "riff",
)

data class PresetKeysTailReturn(
    val enabled: Boolean = false,
    val followAmount01: Float = 0.8f,
    val maxShiftCents: Float = 30f,
    val holdMs: Int = 400,
    val returnLevelDb: Float = -6f,
)

data class M5StyleSettings(
    val adaptiveAcoustics: AdaptiveAcoustics = AdaptiveAcoustics(),
    val voiceProfile: PresetVoiceProfiles = PresetVoiceProfiles(),
    val keysRoles: PresetKeysRoles = PresetKeysRoles(),
    val keysTailReturn: PresetKeysTailReturn = PresetKeysTailReturn(),
) {
    internal fun supportsGhostActivation(configuration: M5SessionConfiguration): Boolean =
        !configuration.enabled || adaptiveAcoustics.ghostHarmony.minSustainMs >= MIN_GHOST_SUSTAIN_MS

    internal fun supportsTunerActivation(configuration: M5SessionConfiguration): Boolean {
        val tuner = configuration.tuner
        return !configuration.enabled || !tuner.enabled ||
            (tuner.slewCentsPerSec > 0f && (!tuner.justIntonation || tuner.jiScope == "track_global"))
    }

    /** Engine projection; the rest of the authored settings remain in the project and preset. */
    internal fun sessionConfiguration() = if (adaptiveAcoustics.enabled) {
        M5SessionConfiguration(
            enabled = true,
            keysTail = keysTailReturn.takeIf { it.enabled } ?: PresetKeysTailReturn(),
            timbralMirror = adaptiveAcoustics.timbralMirror,
            sympatheticResonator = adaptiveAcoustics.sympatheticResonator,
            glue = adaptiveAcoustics.glue.takeIf { it.enabled } ?: PresetGlue(enabled = false),
            breathGroove = adaptiveAcoustics.breathGroove.takeIf { it.enabled }
                ?: PresetBreathGroove(enabled = false),
            ghost = adaptiveAcoustics.ghostHarmony.takeIf { it.enabled } ?: PresetGhostHarmony(enabled = false),
            tuner = adaptiveAcoustics.microTuner.let { tuner ->
                if (tuner.enabled && tuner.followAmount01 != 0f && tuner.maxShiftCents != 0f) {
                    tuner.copy(jiScope = if (tuner.justIntonation) tuner.jiScope else "track_global")
                } else PresetMicroTuner(enabled = false, followAmount01 = 0f)
            },
            keysRoles = keysRoles,
            voiceProfiles = voiceProfile,
        )
    } else M5SessionConfiguration(voiceProfiles = voiceProfile)
}
