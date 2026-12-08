package com.daw.ui.studio

import android.content.SharedPreferences
import java.io.File
import java.lang.reflect.Proxy
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class ProjectStoreRevisionTest {
    @get:Rule val folder = TemporaryFolder()

    private fun store(root: File = folder.root): ProjectStore {
        val preferences = Proxy.newProxyInstance(
            SharedPreferences::class.java.classLoader,
            arrayOf(SharedPreferences::class.java),
        ) { _, method, _ ->
            when (method.name) {
                "getString" -> null
                else -> error("Unexpected preference access: ${method.name}")
            }
        }
        return ProjectStore(root, preferences as SharedPreferences)
    }

    private fun snapshot(name: String) = ProjectSnapshot(
        tracks = listOf(TrackUi(id = 1, name = name)),
        clips = emptyList(),
        bpm = 120.0,
        timeSignature = TimeSignatureUi(4, 4),
        masterGainDb = 0f,
    )

    @Test
    fun queuedSaveCannotRecreateProjectAfterDelete() {
        val store = store()
        val id = "deleted"
        val revision = store.reserveSave(id)

        store.delete(id)
        assertFalse(store.commitReservedSave(id, "Old", snapshot("old"), revision))
        assertFalse(File(folder.root, "$id/project.json").exists())
    }

    @Test
    fun olderAutosaveCannotOverwriteNewerReservedSnapshot() {
        val store = store()
        val old = store.reserveSave("ordered")
        val newest = store.reserveSave("ordered")

        assertFalse(store.commitReservedSave("ordered", "Old", snapshot("old"), old))
        assertTrue(store.commitReservedSave("ordered", "Newest", snapshot("new"), newest))
        assertNotNull(store.load("ordered"))
        assertTrue(File(folder.root, "ordered/project.json").readText().contains("Newest"))
    }

    @Test
    fun failedFilesystemSaveLeavesExistingProjectFileUntouched() {
        val parentIsFile = File(folder.root, "not-a-directory").apply { writeText("sentinel") }
        val store = store(parentIsFile)
        val revision = store.reserveSave("project")

        assertFalse(store.commitReservedSave("project", "New", snapshot("new"), revision))
        assertTrue(parentIsFile.readText() == "sentinel")
    }

    @Test
    fun delayedSaveIsInvalidatedByRenameAndRenamePreservesSnapshot() {
        val store = store()
        assertTrue(store.save("rename", "Before", snapshot("track")))
        val delayed = store.reserveSave("rename")

        assertTrue(store.rename("rename", "After"))
        assertFalse(store.commitReservedSave("rename", "Stale", snapshot("stale"), delayed))
        assertTrue(File(folder.root, "rename/project.json").readText().contains("After"))
        assertTrue(File(folder.root, "rename/project.json").readText().contains("track"))
    }
}
