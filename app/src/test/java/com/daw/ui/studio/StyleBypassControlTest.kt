package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StyleBypassControlTest {
    @Test
    fun StylePresetActivatesWithoutAdditionalToggle() {
        val commands = mutableListOf<String>()
        val control = StyleBypassControl { commands.add("bypass=$it") }
        control.toggle()
        control.observeBypass(false)

        assertEquals(listOf("bypass=true"), commands)
        assertFalse(control.bypassed)
    }

    @Test
    fun StyleBypassToggleMatchesUiState() {
        val commands = mutableListOf<Boolean>()
        var accept = false
        val control = StyleBypassControl { commands.add(it); accept }
        assertFalse(control.bypassed)

        assertFalse(control.toggle())
        assertFalse(control.bypassed)
        accept = true
        control.toggle()
        assertTrue(control.bypassed)
        control.toggle()
        assertFalse(control.bypassed)

        assertEquals(listOf(true, true, false), commands)
    }
}
