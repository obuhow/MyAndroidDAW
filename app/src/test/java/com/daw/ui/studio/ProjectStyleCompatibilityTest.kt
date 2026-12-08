package com.daw.ui.studio

import android.content.SharedPreferences
import java.io.File
import java.lang.reflect.Proxy
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class ProjectStyleCompatibilityTest {
    @get:Rule val folder = TemporaryFolder()

    private val presets by lazy {
        File("src/main/assets/presets/style").listFiles()!!.associate { asset ->
            val preset = requireNotNull(StylePresetParser.parse(asset.readText()).preset)
            preset.presetName to preset
        }
    }

    private fun store(): ProjectStore {
        val preferences = Proxy.newProxyInstance(
            SharedPreferences::class.java.classLoader, arrayOf(SharedPreferences::class.java),
        ) { _, method, _ -> error("Unexpected preference access: ${method.name}") }
        return ProjectStore(folder.root, preferences as SharedPreferences)
    }

    // Spec 006 schema v1, with Spec 008/009 additive FX objects in the M3 variant.
    private fun legacy(id: String, m3: Boolean): File {
        val fx = if (m3) ""","eq":{"enabled":true,"midGainDb":-4},"reverbSend":0.35""" else ""
        val reverb = if (m3) ""","masterReverb":{"enabled":true,"width":0.75}""" else ""
        return File(folder.newFolder(id), "project.json").apply {
            writeText(
                """{"schemaVersion":1,"projectId":"$id","name":"Legacy","tracks":[
                    {"id":1,"name":"Vocal","gain":-6,"pan":-0.25,"clips":[]$fx}
                    ]$reverb}""",
            )
        }
    }

    private inner class Restore {
        var native = stylePresetPayload(null)
        var intensity = 1f
        var current: ProjectSnapshot? = null
        var reject = false
        var calls = 0

        fun apply(state: ProjectSnapshot): Boolean = restoreProjectStyle(
            state.stylePresetName, state.styleIntensity, presets::get,
            { preset ->
                calls++
                if (reject) false else {
                    native = stylePresetPayload(preset)
                    true
                }
            },
            { intensity = it },
            { current = state },
        )
    }

    @Test
    fun legacyM2AndM3ClearStyleAndRestoreOrdinaryFx() {
        val store = store()
        val restore = Restore()
        for ((id, m3) in listOf("m2" to false, "m3" to true)) {
            legacy(id, m3)
            val snapshot = requireNotNull(store.load(id)).snapshot
            assertTrue(restore.apply(snapshot.copy(stylePresetName = "Wide Ambient", styleIntensity = 1.75f)))
            assertTrue(restore.native.reverbEnabled)
            val before = restore.calls
            assertTrue(restore.apply(snapshot))
            assertEquals(before + 1, restore.calls)
            assertNull(restore.current?.stylePresetName)
            assertEquals(1f, restore.intensity)
            assertFalse(restore.native.dynamicEnabled)
            assertFalse(restore.native.unmaskEnabled)
            assertFalse(restore.native.reverbEnabled)
            assertEquals(0, restore.native.dynamicBands.size + restore.native.unmaskBands.size)
            val track = snapshot.tracks.single()
            assertEquals(-6f, track.gainDb)
            assertEquals(-0.25f, track.pan)
            assertEquals(TrackRole.OTHER, track.role)
            assertEquals(m3, track.eq.enabled)
            assertEquals(if (m3) -4f else 0f, track.eq.midGainDb)
            assertEquals(if (m3) 0.35f else 0f, track.reverbSend)
            assertEquals(m3, snapshot.masterReverb.enabled)
            assertEquals(if (m3) 0.75f else 1f, snapshot.masterReverb.width)
        }
    }

    @Test
    fun roundTripAndStyleHistoryKeepIntensityAndOrdinaryFx() {
        val store = store()
        legacy("m3", true)
        val legacy = requireNotNull(store.load("m3")).snapshot
        val styled = legacy.copy(
            tracks = listOf(legacy.tracks.single().copy(role = TrackRole.VOCAL),
                legacy.tracks.single().copy(id = 2, role = TrackRole.KEYS, reverbSend = 0.6f)),
            stylePresetName = "Wide Ambient", styleIntensity = 1.75f,
        )
        assertTrue(store.save("styled", "Styled", styled))
        val loaded = requireNotNull(store.load("styled")).snapshot
        assertEquals(styled, loaded)
        val restore = Restore()
        assertTrue(restore.apply(loaded))
        val history = UndoRedoManager<ProjectSnapshot>()
        history.push(loaded)
        val changed = loaded.copy(stylePresetName = "Dry Punchy")
        assertTrue(restore.apply(changed))
        assertEquals(loaded, history.undo(changed, restore::apply))
        assertEquals(1.75f, restore.intensity)
        assertEquals(changed, history.redo(loaded, restore::apply))
        assertEquals(1.75f, restore.intensity)
        val cleared = changed.copy(stylePresetName = null)
        assertTrue(restore.apply(cleared))
        assertEquals(1.75f, restore.intensity)
        assertTrue(store.save("styled", "Styled", requireNotNull(restore.current)))
        assertEquals(cleared, requireNotNull(store.load("styled")).snapshot)
    }

    @Test
    fun missingAndRejectedPresetsLeaveActiveStateAndProjectFileIntact() {
        val store = store()
        legacy("active", true)
        val active = requireNotNull(store.load("active")).snapshot.copy(stylePresetName = "Dry Punchy")
        val restore = Restore()
        assertTrue(restore.apply(active))
        val originalNative = restore.native
        val originalCalls = restore.calls
        for (name in listOf("Missing preset", "Wide Ambient")) {
            val candidate = active.copy(stylePresetName = name, styleIntensity = 1.75f, tracks = emptyList())
            assertTrue(store.save("candidate", "Candidate", candidate))
            val file = File(folder.root, "candidate/project.json")
            val original = file.readBytes()
            restore.reject = true
            val loaded = requireNotNull(store.load("candidate")).snapshot
            assertFalse(restore.apply(loaded))
            assertEquals(active, restore.current)
            assertSame(originalNative, restore.native)
            assertEquals(1f, restore.intensity)
            assertArrayEquals(original, file.readBytes())
            if (name == "Missing preset") assertEquals(originalCalls, restore.calls)
        }
        assertEquals(originalCalls + 1, restore.calls)
    }
}
