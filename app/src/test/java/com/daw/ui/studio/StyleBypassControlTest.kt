package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StyleBypassControlTest {
    @Test
    fun StylePresetActivatesWithoutAdditionalToggle() {
        val commands = mutableListOf<String>()
        val control = StyleBypassControl { commands += "bypass=$it" }
        control.toggle()
        control.applyPreset { commands += "apply preset" }

        assertEquals(listOf("bypass=true", "apply preset", "bypass=false"), commands)
        assertFalse(control.bypassed)
    }

    @Test
    fun StyleBypassToggleMatchesUiState() {
        val commands = mutableListOf<Boolean>()
        val control = StyleBypassControl { commands += it }
        assertFalse(control.bypassed)

        control.applyPreset {}
        assertFalse(control.bypassed)
        control.toggle()
        assertTrue(control.bypassed)
        control.toggle()
        assertFalse(control.bypassed)

        assertEquals(listOf(false, true, false), commands)
    }
}
