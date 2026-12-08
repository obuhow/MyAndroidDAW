package com.daw.ui.studio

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
