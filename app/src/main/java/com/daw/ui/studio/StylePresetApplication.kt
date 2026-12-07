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
