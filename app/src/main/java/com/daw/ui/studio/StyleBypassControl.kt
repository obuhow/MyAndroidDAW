package com.daw.ui.studio

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

/** Shared A/B state for all channels, with commands sent to the session's engine. */
internal class StyleBypassControl(
    private val publish: (() -> Unit) -> Unit = { it() },
    private val sendBypass: (Boolean) -> Unit,
) {
    var bypassed by mutableStateOf(false)
        private set

    fun applyPreset(apply: () -> Unit) {
        apply()
        setBypass(false)
    }

    fun setBypass(bypass: Boolean) {
        sendBypass(bypass)
        publish { bypassed = bypass }
    }

    fun toggle() = setBypass(!bypassed)
}
