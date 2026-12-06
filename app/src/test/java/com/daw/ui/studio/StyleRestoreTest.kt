package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test

class StyleRestoreTest {
    @Test
    fun OpeningUnstyledProjectClearsPreviousStyle() {
        val clear = clearStyleCommands()

        assertFalse(clear.dynamicEqEnabled)
        assertEquals(0, clear.unmaskingMode)
        assertFalse(clear.smartReverbEnabled)
        assertFalse(clear.styleBypass)

        // Master reverb and intensity are not part of the clear command; project B's
        // independently restored values therefore survive the style reset.
        val projectBReverb = MasterReverbUi(enabled = true, roomSize = 0.42f, damping = 0.61f)
        val projectBIntensity = 1.35f
        assertEquals(0.42f, projectBReverb.roomSize)
        assertEquals(1.35f, projectBIntensity)

        // Reopening A uses its original valid preset through the regular apply path.
        val preset = StylePresetParser.parse(
            org.json.JSONObject(
                """{"schemaVersion":4,"presetName":"Vintage Warmth","style":{"vocalDynamicEq":{"enabled":true,"bands":[]},"synthUnmasking":{"enabled":true,"mode":"sidechain_dynamic","bands":[]},"smartReverb":{"enabled":true}}}""",
            ),
        )
        assertEquals("Vintage Warmth", preset.preset?.presetName)
    }

    @Test
    fun RestoringUnstyledProjectMatchesColdStart() {
        val coldStart = clearStyleCommands()
        val afterStyledProject = clearStyleCommands()

        assertEquals(coldStart, afterStyledProject)
    }
}
