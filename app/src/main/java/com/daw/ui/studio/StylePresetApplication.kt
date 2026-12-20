package com.daw.ui.studio

internal fun StylePreset?.hasSameM4Settings(other: StylePreset?): Boolean {
    if (this == null || other == null) return this == other
    return vocalDynamicEqEnabled == other.vocalDynamicEqEnabled &&
        vocalDynamicEqBands == other.vocalDynamicEqBands &&
        unmaskingEnabled == other.unmaskingEnabled &&
        unmaskingMode == other.unmaskingMode &&
        vocalFormants == other.vocalFormants &&
        unmaskingBands == other.unmaskingBands &&
        smartReverb == other.smartReverb
}

internal fun ProjectSnapshot.withoutStylePreset() = copy(
    presetId = null,
    stylePresetName = null,
    stylePreset = null,
    m5 = M5StyleSettings(),
)

internal fun ProjectSnapshot.styleForSave(): StylePreset {
    val base = stylePreset ?: StylePreset(
        vocalDynamicEqEnabled = false, unmaskingEnabled = false,
        smartReverb = StyleSmartReverb(enabled = false),
    )
    return base.copy(m5 = m5, presetOrigin = if (m5 != base.m5) "user" else base.presetOrigin)
}

internal fun StylePreset.withMeasuredVoice(analysis: VoiceAnalysisUi): StylePreset {
    val id = m5.voiceProfile.active ?: "chest"
    val profile = VoiceProfile(
        id = id,
        name = if (id == "chest") "Грудной" else "Фальцет",
        formantsHz = analysis.formants.filter { it in 200f..4000f }.take(3),
        boom = analysis.boom,
        resonance = analysis.resonance,
        sibilance = analysis.sibilance,
        vocalBands = analysis.vocalBands.take(3),
        keysBands = analysis.keysBands.take(3),
        measuredFromClipId = analysis.clipId,
    )
    return copy(
        vocalDynamicEqEnabled = true,
        vocalDynamicEqBands = profile.vocalBands,
        unmaskingEnabled = true,
        unmaskingMode = "sidechain_dynamic",
        vocalFormants = profile.formantsHz.map { it.toInt() },
        unmaskingBands = profile.keysBands,
        m5 = m5.copy(voiceProfile = PresetVoiceProfiles(id, m5.voiceProfile.profiles.filter { it.id != id } + profile)),
        presetOrigin = "measured",
    )
}

/** v1 has two independent commits. Admit at most one before changing native state. */
internal fun applyM5AndStyle(
    configuration: M5SessionConfiguration,
    previous: M5SessionConfiguration,
    publish: (M5SessionConfiguration) -> Boolean,
    applyStyle: (() -> Boolean)?,
): Boolean {
    val changed = configuration != previous
    if (changed) return applyStyle == null && publish(configuration)
    return applyStyle?.invoke() ?: true
}

internal fun styleApplicationCommand(
    changeM4: Boolean,
    explicitReapply: Boolean,
    bypassed: Boolean,
    applyPreset: () -> Boolean,
    clearBypass: () -> Boolean,
): (() -> Boolean)? = when {
    changeM4 -> applyPreset
    explicitReapply && bypassed -> clearBypass
    else -> null
}

/** The Style dialog treats explicit Apply as a command even if the saved snapshot is unchanged. */
internal suspend fun commitStyleDialogEdit(
    previous: ProjectSnapshot,
    next: ProjectSnapshot,
    apply: suspend (ProjectSnapshot) -> Boolean,
    commit: (ProjectSnapshot, ProjectSnapshot) -> Unit,
): Boolean {
    if (!apply(next)) return false
    if (previous != next) commit(previous, next)
    return true
}

/** Resolve and atomically apply the saved style before committing any project state. */
internal fun restoreProjectStyle(
    name: String?,
    intensity: Float,
    resolve: (String) -> StylePreset?,
    apply: (StylePreset?) -> Boolean,
    setIntensity: (Float) -> Unit,
    onRestored: (StylePreset?) -> Unit,
): Boolean {
    val preset = name?.let { resolve(it) ?: return false }
    return applyStylePresetIfNativeAccepted({ apply(preset) }) {
        setIntensity(intensity)
        onRestored(preset)
    }
}

internal fun stylePresetPayload(preset: StylePreset?): StylePresetNativePayload =
    preset?.toNativePayload() ?: StylePresetNativePayload(
        dynamicBands = floatArrayOf(), unmaskBands = floatArrayOf(),
        reverb = floatArrayOf(500f, 6000f, 25f, -20f, 3f, 5f, 150f, 1.8f, 0.3f, -12f, 0f),
        dynamicEnabled = false, unmaskEnabled = false, unmaskMode = 2, reverbEnabled = false,
    )

/**
 * Applies preset commands without changing the project-owned intensity.
 *
 * Reasserting the value after applying a preset also keeps the native engine in
 * sync if a preset application implementation changes its intensity behavior.
 */
fun applyStylePresetPreservingIntensity(
    intensity: Float,
    applyPreset: () -> Unit,
    restoreIntensity: (Float) -> Unit,
) {
    applyPreset()
    restoreIntensity(intensity)
}

/**
 * Runs the project/UI commit only after native has accepted the preset transaction.
 * Keeping the success effects behind this gate prevents a rejected native apply from
 * touching preset selection, history, project state, or autosave.
 */
fun applyStylePresetIfNativeAccepted(
    applyNative: () -> Boolean,
    commitAcceptedPreset: () -> Unit,
): Boolean {
    if (!applyNative()) return false
    commitAcceptedPreset()
    return true
}
