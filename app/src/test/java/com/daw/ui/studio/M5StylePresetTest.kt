package com.daw.ui.studio

import com.daw.ui.components.m5StatusText
import java.io.File
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

internal fun authoredM5Preset() = StylePreset(
    presetName = "Chest & Air",
    author = "User",
    presetOrigin = "measured",
    m5 = M5StyleSettings(
        adaptiveAcoustics = AdaptiveAcoustics(
            enabled = true,
            microTuner = PresetMicroTuner(followAmount01 = 0.63f, fusionFrictionCents = 8f),
            breathGroove = PresetBreathGroove(microDetuneMs = 0.2f),
            glue = PresetGlue(bias = 0.3f, mix = 0.75f),
        ),
        voiceProfile = PresetVoiceProfiles("chest", listOf(
            VoiceProfile("chest", "Грудной", listOf(200f, 1240f, 4000f), boom = true,
                vocalBands = listOf(StyleBand()), keysBands = listOf(StyleUnmaskBand()), measuredFromClipId = "clip-1"),
            VoiceProfile("falsetto", "Фальцет", listOf(2500f)),
        )),
        keysRoles = PresetKeysRoles(bassProtect01 = 0.7f, defaultRole = "bass"),
        keysTailReturn = PresetKeysTailReturn(enabled = true, holdMs = 1500, returnLevelDb = -12f),
    ),
)

class M5StylePresetTest {
    @get:Rule val folder = TemporaryFolder()

    private val preset = authoredM5Preset()
    private fun factory(id: String) = listOf(File("src/main/assets"), File("app/src/main/assets"))
        .map { File(it, "presets/style/$id.json") }.first { it.isFile }
    private fun store(directory: File) = StylePresetStore(directory) { factory(it).readText() }

    @Test
    fun v5RoundTripDefaultsAndUnknownFields() {
        val encoded = StylePresetSerializer.serialize(preset)
        assertEquals(5, encoded.getInt("schemaVersion"))
        assertEquals(preset, StylePresetParser.parse(encoded.toString()).getOrThrow())
        assertTrue(StylePresetParser.parse(encoded).warnings.isEmpty())
        encoded.put("future", true)
        encoded.getJSONObject("style").getJSONObject("keysRoles").put("future", 2)
        val decoded = StylePresetParser.parse(encoded)
        assertEquals(preset, decoded.getOrThrow())
        assertEquals(listOf("style.keysRoles.future: unknown field", "future: unknown field"), decoded.warnings)
        val defaults = StylePresetParser.parse("""{"schemaVersion":5,"presetName":"Defaults","style":{}}""")
        assertEquals(M5StyleSettings(), defaults.getOrThrow().m5)
    }

    @Test
    fun v5RejectsMalformedKnownFieldsAndBadRangesAsAWhole() {
        val mutations: List<JSONObject.() -> Unit> = listOf(
            { put("schemaVersion", 6) },
            { put("schemaVersion", 5.1) },
            { getJSONObject("style").put("adaptiveAcoustics", JSONObject.NULL) },
            { getJSONObject("style").getJSONObject("adaptiveAcoustics").put("enabled", "true") },
            { getJSONObject("style").getJSONObject("adaptiveAcoustics").getJSONObject("microTuner").put("followAmount01", 1.01) },
            { getJSONObject("style").getJSONObject("adaptiveAcoustics").getJSONObject("ghostHarmony").put("minSustainMs", -1) },
            { getJSONObject("style").getJSONObject("voiceProfile").put("active", "unknown") },
            { getJSONObject("style").getJSONObject("voiceProfile").getJSONArray("profiles").getJSONObject(1).put("id", "chest") },
            { getJSONObject("style").getJSONObject("voiceProfile").getJSONArray("profiles").getJSONObject(0).put("measuredFromClipId", "/audio.wav") },
            { getJSONObject("style").getJSONObject("keysRoles").put("defaultRole", "lead") },
            { getJSONObject("style").getJSONObject("keysTailReturn").put("holdMs", 1500.5) },
            { getJSONObject("style").put("presetOrigin", "other") },
        )
        for (mutate in mutations) {
            val json = StylePresetSerializer.serialize(preset).apply(mutate)
            val result = StylePresetParser.parse(json.toString())
            assertNull(json.toString(), result.preset)
            assertTrue(result.errors.isNotEmpty())
        }
        val forgedV4 = StylePresetSerializer.serialize(preset).put("schemaVersion", 4)
        assertEquals(M5StyleSettings(), StylePresetParser.parse(forgedV4).getOrThrow().m5)
    }

    @Test
    fun storeCrudAndTransferUseStableIdentityAndProtectFactoryFiles() {
        val directory = folder.newFolder()
        val library = store(directory)
        val factories = library.list()
        assertEquals(4, factories.size)
        val bytes = factories.associate { it.id to factory(it.id).readBytes().toList() }
        for (entry in factories) {
            assertTrue(entry.factory)
            assertEquals("factory", entry.preset.presetOrigin)
            assertFalse(entry.preset.m5.sessionConfiguration().enabled)
            assertThrows(IllegalArgumentException::class.java) { library.rename(entry.id, "Changed") }
            assertThrows(IllegalArgumentException::class.java) { library.delete(entry.id) }
        }
        val created = library.create(" My voice ", preset)
        assertThrows(IllegalArgumentException::class.java) { library.create("my VOICE", preset) }
        val renamed = library.rename(created.id, "New name")
        assertEquals(created.id, renamed.id)
        assertEquals(created.preset.copy(presetName = "New name"), renamed.preset)
        assertEquals(renamed, store(directory).resolve(created.id, null))
        val export = library.export(renamed.id)
        val other = store(folder.newFolder())
        val (imported, warnings) = export.reader().use(other::import)
        assertTrue(warnings.isEmpty())
        assertEquals(renamed.preset, imported.preset)
        assertFalse(renamed.id == imported.id)
        assertThrows(IllegalArgumentException::class.java) { export.reader().use(library::import) }
        library.delete(created.id)
        assertEquals(factories, library.list())
        assertTrue(directory.listFiles().orEmpty().isEmpty())
        for ((id, original) in bytes) assertEquals(original, factory(id).readBytes().toList())
    }

    @Test
    fun invalidImportDoesNotAddAnEntryAndValidImportDoesNotApplyIt() {
        val directory = folder.newFolder()
        val library = store(directory)
        val active = library.create("Playing", preset)
        val before = directory.listFiles().orEmpty().associate { it.name to it.readText() }
        val malformed = StylePresetSerializer.serialize(preset)
        malformed.getJSONObject("style").getJSONObject("keysRoles").put("riffDuckDb", 7)
        assertThrows(IllegalArgumentException::class.java) { malformed.toString().reader().use(library::import) }
        assertEquals(before, directory.listFiles().orEmpty().associate { it.name to it.readText() })
        StylePresetSerializer.serializeToString(preset).reader().use(library::import)
        assertEquals(active, library.resolve(active.id, null))
    }

    @Test
    fun renameKeepsProjectValuesAndMissingIdClearsStyleWithoutNameFallback() {
        val library = store(folder.newFolder())
        val selected = library.create("Applied", preset)
        val state = ProjectSnapshot(
            tracks = emptyList(), clips = emptyList(), bpm = 120.0, timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f, presetId = selected.id, stylePresetName = selected.preset.presetName,
            stylePreset = selected.preset, m5 = selected.preset.m5.copy(keysTailReturn = PresetKeysTailReturn()),
        )
        val renamed = library.rename(selected.id, "Renamed")
        assertEquals(state.copy(stylePresetName = "Renamed", stylePreset = renamed.preset), library.resolveProjectStyle(state))
        library.delete(selected.id)
        assertEquals(state.withoutStylePreset(), library.resolveProjectStyle(state))
        val factory = library.list().first()
        val legacy = state.withoutStylePreset().copy(stylePresetName = factory.preset.presetName)
        assertEquals(factory.id, library.resolveProjectStyle(legacy)?.presetId)
        assertFalse(requireNotNull(library.resolveProjectStyle(legacy)).m5.sessionConfiguration().enabled)
    }

    @Test
    fun m5RequestUsesOnlyV1SupportedValuesAndRollsBackOnM4Rejection() {
        val off = M5SessionConfiguration()
        val on = preset.m5.sessionConfiguration()
        val changedFollow = preset.m5.copy(adaptiveAcoustics = preset.m5.adaptiveAcoustics.copy(microTuner = PresetMicroTuner()))
        assertEquals(on, changedFollow.sessionConfiguration())
        assertEquals(15, on.requiredStreams)
        assertEquals(7, preset.m5.copy(keysTailReturn = PresetKeysTailReturn()).sessionConfiguration().requiredStreams)
        assertEquals(off, preset.m5.copy(adaptiveAcoustics = AdaptiveAcoustics()).sessionConfiguration())

        val requests = mutableListOf<M5SessionConfiguration>()
        assertFalse(applyM5AndStyle(on, off, { requests += it; false }) { error("M4 must not run") })
        assertEquals(listOf(on), requests)
        requests.clear()
        assertFalse(applyM5AndStyle(on, off, requests::add) { false })
        assertEquals(listOf(on, off), requests)
        requests.clear()
        assertTrue(applyM5AndStyle(on, off, requests::add) { true })
        assertEquals(listOf(on), requests)
    }

    @Test
    fun statusKeepsRequestedReadyAndEffectiveAudioDistinct() {
        fun text(
            state: M5PreparationState,
            completed: Long = 0,
            block: M5PathStatus? = null,
            effective: Long = 0,
            requested: Long = 15,
        ): String {
            val active = if (state == M5PreparationState.Active) 9L else 0L
            val selection = block ?: M5PathStatus.Missing
            val status = M5PreparationStatus.decode(longArrayOf(
                1, state.ordinal.toLong(), selection.ordinal.toLong(), block?.ordinal?.toLong() ?: -1,
                59, if (block == M5PathStatus.Ready) 59 else 0, 1, 2, 3, requested, effective,
                9, 1, completed, 4, if (completed == 4L) 1 else 0, active, if (active != 0L) 1 else 0,
            ))
            return m5StatusText(preset.m5, requireNotNull(status))
        }
        assertTrue(text(M5PreparationState.Pending).contains("в очереди"))
        assertTrue(text(M5PreparationState.Rendering, completed = 2).contains("2/4"))
        assertTrue(text(M5PreparationState.Ready, completed = 4).contains("при следующем запуске"))
        assertTrue(text(M5PreparationState.Active, effective = 15).contains("первого аудиоблока"))
        assertTrue(text(M5PreparationState.Active, block = M5PathStatus.Ready, effective = 15).contains("59 отсч."))
        assertTrue(text(M5PreparationState.Active, block = M5PathStatus.Invalid).contains("Обычный микс"))
        assertTrue(text(M5PreparationState.Stale).contains("устарели"))
        assertTrue(text(M5PreparationState.ResourceLimited).contains("лимит ресурсов"))
        assertTrue(text(M5PreparationState.Active, effective = 7, requested = 7).contains("ожидание статуса"))
        assertEquals("M5 выключен", m5StatusText(M5StyleSettings(), null))
    }
}
