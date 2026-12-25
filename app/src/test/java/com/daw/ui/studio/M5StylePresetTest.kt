package com.daw.ui.studio

import com.daw.ui.components.m5StatusText
import java.io.File
import kotlinx.coroutines.runBlocking
import org.json.JSONArray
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
    fun portableRoleMixRoundTripsAbsentAndExplicitZeroValues() {
        val mix = listOf(
            PortableRoleMixEntry(
                TrackRole.KEYS,
                eq = ChannelEqUi(enabled = true, midGainDb = -4f),
                reverbSend = 0f,
            ),
            PortableRoleMixEntry(TrackRole.VOCAL, eq = null, reverbSend = 0.35f),
        )
        val preset = StylePreset(presetName = "Portable", portableRoleMix = mix)
        val restored = StylePresetParser.parse(StylePresetSerializer.serializeToString(preset)).getOrThrow()
        assertEquals(mix, restored.portableRoleMix)
        val missingEqField = StylePresetSerializer.serialize(preset)
        missingEqField.getJSONObject("style").getJSONArray("portableRoleMix")
            .getJSONObject(0).getJSONObject("eq").remove("midGainDb")
        assertTrue(StylePresetParser.parse(missingEqField.toString()).errors.isNotEmpty())

        val absent = StylePreset(presetName = "Absent", portableRoleMix = listOf(
            PortableRoleMixEntry(TrackRole.KEYS, eq = null, reverbSend = null),
        ))
        assertFalse(StylePresetParser.validate(absent))
    }

    @Test
    fun savingPortableStyleCapturesOnlyUnambiguousRolesWithoutProjectIds() {
        val project = ProjectSnapshot(
            tracks = listOf(
                TrackUi(
                    7, "Vocal renamed", role = TrackRole.VOCAL,
                    eq = ChannelEqUi(enabled = true, highGainDb = 2f), reverbSend = 0f,
                ),
                TrackUi(12, "Keys one", role = TrackRole.KEYS, reverbSend = 0.2f),
                TrackUi(19, "Keys two", role = TrackRole.KEYS, reverbSend = 0.5f),
                TrackUi(23, "Bass", role = TrackRole.BASS, reverbSend = 0.7f),
            ),
            clips = emptyList(), bpm = 120.0, timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
        )

        assertNull(project.styleForSave().portableRoleMix)
        val preset = project.styleForSave(includeRoleMix = true).copy(presetName = "Saved portable mix")
        assertEquals(listOf(TrackRole.VOCAL, TrackRole.BASS), preset.portableRoleMix?.map { it.role })
        assertEquals(ChannelEqUi(enabled = true, highGainDb = 2f), preset.portableRoleMix?.first()?.eq)
        assertEquals(0f, preset.portableRoleMix?.first()?.reverbSend)

        val entries = StylePresetSerializer.serialize(preset).getJSONObject("style")
            .getJSONArray("portableRoleMix")
        for (index in 0 until entries.length()) {
            val entry = entries.getJSONObject(index)
            assertFalse(entry.has("id"))
            assertFalse(entry.has("name"))
        }

        val transferred = StylePresetParser.parse(
            StylePresetSerializer.serializeToString(preset),
        ).getOrThrow()
        val target = project.copy(tracks = listOf(
            TrackUi(90, "Bass destination", role = TrackRole.BASS),
            TrackUi(92, "Lead destination", role = TrackRole.VOCAL, reverbSend = 0.8f),
            TrackUi(94, "Unaffected", role = TrackRole.KEYS, reverbSend = 0.3f),
        ))
        val applied = applyPortableRoleMix(target, transferred.portableRoleMix)
        assertTrue(applied.isSuccess)
        val result = applied.snapshot!!.tracks
        assertEquals(target.tracks.map { it.id }, result.map { it.id })
        assertEquals(0.7f, result[0].reverbSend)
        assertEquals(ChannelEqUi(enabled = true, highGainDb = 2f), result[1].eq)
        assertEquals(0f, result[1].reverbSend)
        assertEquals(target.tracks[2], result[2])
    }

    @Test
    fun portableRoleCaptureRequiresAnExistingTrackWithTheSelectedRole() {
        val project = ProjectSnapshot(
            tracks = listOf(TrackUi(7, "Vocal", role = TrackRole.VOCAL, reverbSend = 0.3f)),
            clips = emptyList(), bpm = 120.0, timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
        )
        val captured = capturePortableRoleMix(project, mapOf(TrackRole.VOCAL to 7))
        assertTrue(captured.isSuccess)
        assertEquals(0.3f, captured.mix.single().reverbSend)

        assertFalse(capturePortableRoleMix(project, mapOf(TrackRole.KEYS to 7)).isSuccess)
        assertFalse(capturePortableRoleMix(project, mapOf(TrackRole.VOCAL to 19)).isSuccess)
    }

    @Test
    fun portableRoleMixUsesDestinationRoleAndRejectsAmbiguityAtomically() {
        val base = ProjectSnapshot(
            tracks = listOf(
                TrackUi(27, "Renamed vocal", role = TrackRole.VOCAL, reverbSend = 0.6f),
                TrackUi(82, "Keys A", role = TrackRole.KEYS, reverbSend = 0.2f),
                TrackUi(89, "Keys B", role = TrackRole.KEYS, reverbSend = 0.4f),
            ),
            clips = emptyList(), bpm = 120.0, timeSignature = TimeSignatureUi(4, 4),
            masterGainDb = 0f,
        )
        val mix = listOf(PortableRoleMixEntry(TrackRole.VOCAL, reverbSend = 0f))
        val applied = applyPortableRoleMix(base, mix)
        assertTrue(applied.isSuccess)
        assertEquals(0f, applied.snapshot!!.tracks.first().reverbSend)
        assertEquals(0.2f, applied.snapshot.tracks[1].reverbSend)

        val absentParameter = applyPortableRoleMix(
            base,
            listOf(PortableRoleMixEntry(TrackRole.VOCAL, eq = ChannelEqUi(enabled = true))),
        )
        assertTrue(absentParameter.isSuccess)
        assertEquals(0.6f, absentParameter.snapshot!!.tracks.first().reverbSend)
        assertEquals(base, applyPortableRoleMix(base, null).snapshot)

        val ambiguous = applyPortableRoleMix(
            base,
            listOf(
                PortableRoleMixEntry(TrackRole.VOCAL, reverbSend = 0f),
                PortableRoleMixEntry(TrackRole.KEYS, reverbSend = 0f),
            ),
        )
        assertFalse(ambiguous.isSuccess)
        assertNull(ambiguous.snapshot)
        assertEquals(0.6f, base.tracks.first().reverbSend)
        assertEquals(0.2f, base.tracks[1].reverbSend)
        assertEquals(0.4f, base.tracks[2].reverbSend)

        val missingRole = applyPortableRoleMix(
            base.copy(tracks = base.tracks.take(1)),
            listOf(
                PortableRoleMixEntry(TrackRole.VOCAL, reverbSend = 0f),
                PortableRoleMixEntry(TrackRole.KEYS, reverbSend = 0f),
            ),
        )
        assertFalse(missingRole.isSuccess)
        assertNull(missingRole.snapshot)
        assertEquals(0.6f, base.tracks.first().reverbSend)

        val explicitlyMapped = applyPortableRoleMix(
            base,
            listOf(PortableRoleMixEntry(TrackRole.KEYS, reverbSend = 0f)),
            destinationTrackIds = mapOf(TrackRole.KEYS to 89),
        )
        assertTrue(explicitlyMapped.isSuccess)
        assertEquals(0.2f, explicitlyMapped.snapshot!!.tracks[1].reverbSend)
        assertEquals(0f, explicitlyMapped.snapshot.tracks[2].reverbSend)

        val foreignId = applyPortableRoleMix(
            base, mix, destinationTrackIds = mapOf(TrackRole.VOCAL to 999),
        )
        assertFalse(foreignId.isSuccess)
        assertNull(foreignId.snapshot)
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
    fun saveAsAndMeasureFromNoStylePersistTheNamedCandidate() {
        val directory = folder.newFolder()
        val library = store(directory)
        val project = ProjectSnapshot(emptyList(), emptyList(), 120.0, TimeSignatureUi(4, 4), 0f)
        val source = project.styleForSave()
        val saved = library.create("  Saved  ", source)
        val measuredSource = source.withMeasuredVoice(VoiceAnalysisUi(formants = listOf(670f)))
        val measured = library.create("Measured", measuredSource)

        val reopened = store(directory)
        assertEquals(source.copy(presetName = "Saved", createdAt = saved.preset.createdAt,
            presetOrigin = "user"), reopened.resolve(saved.id, null)?.preset)
        assertEquals(measuredSource.copy(presetName = "Measured", createdAt = measured.preset.createdAt),
            reopened.resolve(measured.id, null)?.preset)
        assertThrows(IllegalArgumentException::class.java) { library.create("   ", source) }
    }

    @Test
    fun storeCrudAndTransferUseStableIdentityAndProtectFactoryFiles() {
        val directory = folder.newFolder()
        val library = store(directory)
        val factories = library.list()
        assertEquals(8, factories.size)
        val bytes = factories.associate { it.id to factory(it.id).readBytes().toList() }
        for (entry in factories) {
            assertTrue(entry.factory)
            assertEquals("factory", entry.preset.presetOrigin)
            assertEquals(entry.id in setOf("chest_felt", "falsetto_air", "ghost_duet", "bellows_room"),
                entry.preset.m5.sessionConfiguration().enabled)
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
        assertFalse(File(directory, "${created.id}.json").exists())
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
    fun m5FactoryRecipesKeepTheirM4BaseAndUseApprovedAuthoredValues() {
        val library = store(folder.newFolder())
        val recipes = mapOf(
            "chest_felt" to ("dry_punchy" to listOf(3)),
            "falsetto_air" to ("intimate_vocal" to listOf(4)),
            "ghost_duet" to ("vintage_warmth" to listOf(8, 9)),
            "bellows_room" to ("wide_ambient" to null),
        )
        for ((id, mapping) in recipes) {
            val recipe = library.resolve(id, null)!!.preset
            val base = library.resolve(mapping.first, null)!!.preset
            assertTrue(recipe.hasSameM4Settings(base))
            assertTrue(recipe.m5.adaptiveAcoustics.enabled)
            assertEquals(
                mapOf("chest_felt" to 4f, "falsetto_air" to 8f, "ghost_duet" to 10f, "bellows_room" to 6f)[id],
                recipe.m5.adaptiveAcoustics.microTuner.fusionFrictionCents,
            )
            val ghost = recipe.m5.adaptiveAcoustics.ghostHarmony
            assertEquals(id != "bellows_room", ghost.enabled)
            assertEquals(mapping.second, ghost.allowedIntervals)
        }
        val ghostMirror = library.resolve("ghost_duet", null)!!.preset.m5.adaptiveAcoustics.timbralMirror
        assertEquals(
            PresetTimbralMirror(deepLowMaxDb = 0f, airMaxDb = 0f, lowerMidMaxCutDb = 0f, articulationMaxDb = 0f),
            ghostMirror,
        )
        val calibration = StylePresetSerializer.serialize(library.resolve("chest_felt", null)!!.preset)
        assertFalse(calibration.has("m5VoiceCalibration"))
        assertFalse(calibration.getJSONObject("style").has("m5VoiceCalibration"))
    }

    @Test
    fun renameKeepsProjectValuesAndExplicitDeletionClearsStyleWithoutNameFallback() {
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
    fun m5RequestProjectsGlueAndFollowWithoutChangingRequiredStreams() {
        val off = M5SessionConfiguration()
        val on = preset.m5.sessionConfiguration()
        val changedFollow = preset.m5.copy(adaptiveAcoustics = preset.m5.adaptiveAcoustics.copy(microTuner = PresetMicroTuner()))
        assertEquals(0.63f, on.tuner.followAmount01)
        assertEquals(1f, changedFollow.sessionConfiguration().tuner.followAmount01)
        assertEquals(on.requiredStreams, changedFollow.sessionConfiguration().requiredStreams)
        assertEquals(15, on.requiredStreams)
        assertEquals(preset.m5.keysTailReturn, on.keysTail)
        val tailEdit = preset.m5.copy(keysTailReturn = preset.m5.keysTailReturn.copy(
            followAmount01 = 0.4f, maxShiftCents = 17f, holdMs = 100, returnLevelDb = -24f,
        ))
        assertEquals(on.copy(keysTail = tailEdit.keysTailReturn), tailEdit.sessionConfiguration())
        val tailOff = tailEdit.copy(keysTailReturn = tailEdit.keysTailReturn.copy(enabled = false))
        assertEquals(on.copy(keysTail = PresetKeysTailReturn()), tailOff.sessionConfiguration())
        assertEquals(7, tailOff.sessionConfiguration().requiredStreams)
        assertEquals(off.copy(voiceProfiles = preset.m5.voiceProfile),
            preset.m5.copy(adaptiveAcoustics = AdaptiveAcoustics()).sessionConfiguration())

        val authored = preset.m5.copy(
            adaptiveAcoustics = preset.m5.adaptiveAcoustics.copy(
                breathGroove = PresetBreathGroove(enabled = true, maxDuckDb = 2f, tremoloDepth = .5f),
                glue = PresetGlue(enabled = true, mix = 0.63f),
            ),
        )
        assertEquals(0.63f, authored.sessionConfiguration().glue.mix)
        assertEquals(2f, authored.sessionConfiguration().breathGroove.maxDuckDb)
    }

    @Test
    fun styleDialogReapplyClearsBypassButUnchangedApplyKeepsReadyAndDoesNotSave() = runBlocking {
        val state = ProjectSnapshot(
            emptyList(), emptyList(), 120.0, TimeSignatureUi(4, 4), 0f, stylePreset = preset,
        )
        val commands = mutableListOf<String>()
        val control = StyleBypassControl { commands.add("bypass:$it") }
        control.setBypass(true)
        commands.clear()
        suspend fun apply() = commitStyleDialogEdit(state, state, apply = {
            !control.bypassed || control.setBypass(false)
        }, commit = { _, _ -> error("No new history or autosave for reapply") })
        assertTrue(apply())
        assertFalse(control.bypassed)
        assertEquals(listOf("bypass:false"), commands)
        commands.clear()
        assertTrue(apply())
        assertTrue(commands.isEmpty())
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
            val active = if (state == M5PreparationState.Active || effective != 0L) 9L else 0L
            val selection = block ?: M5PathStatus.Missing
            val status = M5PreparationStatus.decode(longArrayOf(
                2, state.ordinal.toLong(), selection.ordinal.toLong(), block?.ordinal?.toLong() ?: -1,
                59, if (block == M5PathStatus.Ready) 59 else 0, 1, 2, 3, requested, effective,
                9, 1, completed, 4, if (completed == 4L) 1 else 0, active, if (active != 0L) 1 else 0,
                if (block == M5PathStatus.Ready) 0.75f.toBits().toLong() else -1,
            ))
            return m5StatusText(preset.m5, requireNotNull(status))
        }
        assertTrue(text(M5PreparationState.Pending).contains("в очереди"))
        assertTrue(text(M5PreparationState.Rendering, completed = 2).contains("2/4"))
        assertTrue(text(M5PreparationState.Ready, completed = 4).contains("границе текущего воспроизведения"))
        assertTrue(text(M5PreparationState.Active, effective = 15).contains("первого аудиоблока"))
        val effective = text(M5PreparationState.Active, block = M5PathStatus.Ready, effective = 15)
        assertTrue(effective.contains("59 отсч."))
        assertTrue(effective.contains("Glue Mix 75%"))
        val deferred = text(M5PreparationState.Deferred, block = M5PathStatus.Ready, effective = 15)
        assertTrue(deferred.contains("M5 активен"))
        assertTrue(deferred.contains("отложена"))
        assertFalse(deferred.contains("обычный микс"))
        assertTrue(text(M5PreparationState.Active, block = M5PathStatus.Invalid).contains("Обычный микс"))
        assertTrue(text(M5PreparationState.Stale).contains("устарели"))
        assertTrue(text(M5PreparationState.ResourceLimited).contains("лимит ресурсов"))
        assertTrue(text(M5PreparationState.Active, effective = 7, requested = 7).contains("ожидание статуса"))
        assertEquals("M5 выключен", m5StatusText(M5StyleSettings(), null))
        assertTrue(m5StatusText(preset.m5, null, M5SessionConfiguration()).contains("сохранены"))
    }
    @Test
    fun ghostOmissionUsesEtAndOnlySupportedSustainCanBeImported() {
        fun json(sustain: Number, ji: Boolean? = null): String {
            val ghost = JSONObject().put("minSustainMs", sustain)
            if (ji != null) ghost.put("justIntonation", ji)
            return JSONObject().put("schemaVersion", 5).put("presetName", "Ghost")
                .put("style", JSONObject().put("adaptiveAcoustics", JSONObject().put("ghostHarmony", ghost)))
                .toString()
        }
        fun ghost(text: String) = StylePresetParser.parse(text).getOrThrow().m5.adaptiveAcoustics.ghostHarmony
        assertFalse(ghost(json(150)).justIntonation)
        for (ji in listOf(false, true)) {
            val decoded = StylePresetParser.parse(json(150, ji)).getOrThrow()
            assertEquals(ji, ghost(StylePresetSerializer.serializeToString(decoded)).justIntonation)
            assertEquals(150, decoded.m5.adaptiveAcoustics.ghostHarmony.minSustainMs)
        }
        for (value in listOf(0, 149, -1, 150.5, Int.MAX_VALUE.toLong() + 1)) {
            assertTrue(json(value), StylePresetParser.parse(json(value)).isFailure)
        }
        val migrated = JSONObject(json(0, true)).put("schemaVersion", 4)
        val ghost = StylePresetParser.parse(migrated).getOrThrow().m5.adaptiveAcoustics.ghostHarmony
        assertFalse(ghost.justIntonation)
        assertEquals(150, ghost.minSustainMs)
    }

    @Test
    fun ghostPresetRoundTripProjectsAuthoredValuesIntoSessionConfiguration() {
        val ghost = PresetGhostHarmony(
            enabled = true, levelDb = -25f, lpfHz = 2700f, minSustainMs = 211,
            justIntonation = true, allowSixths = false, allowedIntervals = listOf(3, 8),
        )
        val preset = StylePreset(presetName = "Ghost", m5 = M5StyleSettings(
            adaptiveAcoustics = AdaptiveAcoustics(enabled = true, ghostHarmony = ghost),
        ))
        val restored = StylePresetParser.parse(StylePresetSerializer.serializeToString(preset)).getOrThrow()
        assertEquals(ghost, restored.m5.sessionConfiguration().ghost)
        assertEquals((1 shl 3) or (1 shl 8), restored.m5.sessionConfiguration().ghost.intervalMask)

        val json = JSONObject(StylePresetSerializer.serializeToString(preset))
        val section = json.getJSONObject("style").getJSONObject("adaptiveAcoustics").getJSONObject("ghostHarmony")
        for (invalid in listOf("[3,3]", "[7]", "[3.5]", """["3"]""")) {
            section.put("allowedIntervals", JSONArray(invalid))
            assertTrue(StylePresetParser.parse(json.toString()).isFailure)
        }
    }
}
