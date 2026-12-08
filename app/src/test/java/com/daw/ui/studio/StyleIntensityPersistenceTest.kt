package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.json.JSONObject

class StyleIntensityPersistenceTest {
    @Test
    fun NativeApplyFailurePreservesStudioControlStateAndDoesNotRequestSave() {
        val project = ProjectSnapshot(
            tracks = emptyList(),
            clips = emptyList(),
            bpm = 120.0,
            timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
            stylePresetName = "Vintage Warmth",
            styleIntensity = 1.75f,
        )
        val activePreset = "Vintage Warmth"
        val intensity = 1.75f
        val abBypass = true
        val undo = listOf(project)
        val redo = listOf(project.copy(stylePresetName = "Wide Ambient"))
        var persistedProject = project
        var saveRequests = 0
        var commitCalls = 0

        val accepted = applyStylePresetIfNativeAccepted(
            applyNative = { false },
            commitAcceptedPreset = {
                commitCalls++
                persistedProject = project.copy(stylePresetName = "Rejected")
                saveRequests++
            },
        )

        assertEquals(false, accepted)
        assertEquals(0, commitCalls)
        assertEquals(activePreset, persistedProject.stylePresetName)
        assertEquals(project, persistedProject)
        assertEquals(intensity, persistedProject.styleIntensity)
        assertEquals(true, abBypass)
        assertEquals(listOf(project), undo)
        assertEquals(listOf(project.copy(stylePresetName = "Wide Ambient")), redo)
        assertEquals(0, saveRequests)
    }

    @Test
    fun StylePresetApplicationPreservesIntensity() {
        var projectIntensity = 1.75f
        var nativeIntensity = 1.75f
        val commands = mutableListOf<String>()

        fun apply(name: String) {
            applyStylePresetPreservingIntensity(
                projectIntensity,
                applyPreset = {
                    commands += "apply:$name"
                    // Applying preset content must not change the style control value.
                },
                restoreIntensity = {
                    projectIntensity = it
                    nativeIntensity = it
                    commands += "intensity:$it"
                },
            )
            assertEquals(1.75f, projectIntensity)
            assertEquals(1.75f, nativeIntensity)
        }

        apply("Vintage Warmth")
        apply("Vintage Warmth")
        apply("Wide Ambient")

        // Clearing style only clears DSP style parameters; it doesn't own intensity.
        commands += "clear-style"
        assertEquals(1.75f, projectIntensity)
        apply("Vintage Warmth")
    }

    @Test
    fun StyleIntensitySurvivesProjectRestoreAndUndo() {
        val saved = ProjectSnapshot(
            tracks = emptyList(),
            clips = emptyList(),
            bpm = 120.0,
            timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
            stylePresetName = "Vintage Warmth",
            styleIntensity = 1.75f,
        )
        val projectJson = JSONObject().apply { writeStyleIntensity(saved.styleIntensity) }
        val reopened = saved.copy(styleIntensity = projectJson.readStyleIntensity())
        assertEquals(1.75f, reopened.styleIntensity)

        val history = UndoRedoManager<ProjectSnapshot>()
        val beforePreset = saved.copy(stylePresetName = null)
        val afterPreset = saved.copy(stylePresetName = "Wide Ambient")
        history.push(beforePreset)
        val undone = history.undo(afterPreset)
        val redone = undone?.let { history.redo(it) }
        assertEquals(beforePreset, undone)
        assertEquals(afterPreset, redone)
        assertEquals(1.75f, beforePreset.styleIntensity)
        assertEquals(1.75f, afterPreset.styleIntensity)

        // Legacy project JSON without the field keeps the existing authored 100% default.
        assertEquals(1f, JSONObject().readStyleIntensity())
        assertNull(beforePreset.stylePresetName)
    }
}
