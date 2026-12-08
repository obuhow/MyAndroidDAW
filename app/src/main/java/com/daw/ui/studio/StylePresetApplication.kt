package com.daw.ui.studio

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
