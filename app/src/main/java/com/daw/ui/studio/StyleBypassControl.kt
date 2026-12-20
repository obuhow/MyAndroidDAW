package com.daw.ui.studio

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

/** Shared A/B state for all channels, with commands sent to the session's engine. */
internal class StyleBypassControl(
    private val publish: (() -> Unit) -> Unit = { it() },
    private val sendBypass: (Boolean) -> Boolean,
) {
    var bypassed by mutableStateOf(false)
        private set

    fun setBypass(bypass: Boolean): Boolean {
        if (!sendBypass(bypass)) return false
        observeBypass(bypass)
        return true
    }

    fun observeBypass(bypass: Boolean) {
        publish { bypassed = bypass }
    }

    fun toggle() = setBypass(!bypassed)
}
