package com.daw.ui.studio

import android.content.Context
import android.content.SharedPreferences
import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.util.UUID
import org.json.JSONArray
import org.json.JSONObject

/** A project file on disk. */
data class ProjectFile(
    val projectId: String,
    val name: String,
    val updatedAt: Long,
    val snapshot: ProjectSnapshot,
)

/** Row of the project manager list. */
data class ProjectSummary(
    val projectId: String,
    val name: String,
    val updatedAt: Long,
    val trackCount: Int,
)

/**
 * Project persistence (Spec 006).
 *
 * The projects live in `filesDir/projects/<projectId>/project.json` and are written with
 * the platform JSON parser (`org.json`), so the app does not need an extra dependency.
 * A project file is written atomically: the JSON goes to a temporary file that is
 * renamed afterwards, so a crash in the middle of a save cannot destroy the project.
 */
class ProjectStore internal constructor(
    private val rootDir: File,
    private val preferences: SharedPreferences,
) {

    constructor(context: Context) : this(
        File(context.applicationContext.filesDir, "projects"),
        context.applicationContext.getSharedPreferences("daw_projects", Context.MODE_PRIVATE),
    )

    /**
     * Serialises the writes.
     *
     * The autosave is triggered from several places at once (the end of a gesture, a
     * mute toggle, `onPause` and `onStop`), and two concurrent writes of the same
     * project would destroy each other's file.
     */
    private val writeLock = Any()
    private val lastProjectLock = Any()
    private val saveRevisions = mutableMapOf<String, Long>()
    private val presetRemovals = mutableSetOf<String>()

    /**
     * Reserves the newest write for a project. A delayed request is accepted only if
     * its revision is still current when it reaches the serialized file commit.
     */
    fun reserveSave(projectId: String): Long = synchronized(writeLock) {
        val revision = (saveRevisions[projectId] ?: 0L) + 1L
        saveRevisions[projectId] = revision
        revision
    }

    fun isCurrentSave(projectId: String, revision: Long): Boolean = synchronized(writeLock) {
        saveRevisions[projectId] == revision
    }

    /** New unique id of a project. */
    fun newProjectId(): String = UUID.randomUUID().toString()

    /** Id of the project that was open last (null on a fresh install). */
    fun lastProjectId(): String? = preferences.getString(KEY_LAST_PROJECT, null)

    /** Remembers the project that has to be restored on the next start. */
    fun setLastProjectId(projectId: String) = synchronized(lastProjectLock) {
        preferences.edit().putString(KEY_LAST_PROJECT, projectId).apply()
    }

    /** All saved projects, newest first. */
    fun list(): List<ProjectSummary> {
        val directories = rootDir.listFiles { file -> file.isDirectory } ?: return emptyList()
        return directories.mapNotNull { directory ->
            val file = File(directory, PROJECT_FILE_NAME)
            if (!file.isFile) {
                return@mapNotNull null
            }
            runCatching { parseSummary(file) }.getOrNull()
        }.sortedByDescending { it.updatedAt }
    }

    /** Reads a project; a broken or missing file returns null instead of throwing. */
    fun load(projectId: String): ProjectFile? {
        val file = File(File(rootDir, projectId), PROJECT_FILE_NAME)
        if (!file.isFile) return null
        return runCatching { parseProject(file) }.getOrNull()
    }

    internal fun preparePresetRemoval(projectId: String, name: String, snapshot: ProjectSnapshot): JSONObject {
        val target = presetRemovalTarget(projectId)
        val parent = requireNotNull(target.parentFile)
        Files.createDirectories(parent.toPath())
        check(parent.canWrite() && (!target.exists() || target.isFile))
        syncPresetDeletionDirectory(rootDir.toPath())
        syncPresetDeletionDirectory(rootDir.toPath().parent)
        return serialize(projectId, name, System.currentTimeMillis(), snapshot)
    }

    internal fun installPresetRemoval(manifest: JSONObject, onRenamed: () -> Unit) {
        val projectId = manifest.getString("projectId")
        val target = presetRemovalTarget(projectId)
        val text = manifest.toString()
        synchronized(writeLock) {
            check(presetRemovals.add(projectId))
        }
        try {
            writePresetDeletionFile(target, text, onRenamed)
            check(target.readText() == text)
        } finally {
            synchronized(writeLock) {
                // Invalidate requests reserved before or during the installation.
                saveRevisions[projectId] = (saveRevisions[projectId] ?: 0L) + 1L
                presetRemovals.remove(projectId)
            }
        }
    }

    private fun presetRemovalTarget(projectId: String): File {
        require(projectId.matches(Regex("[a-zA-Z0-9_-]{1,128}")))
        return File(File(rootDir, projectId), PROJECT_FILE_NAME)
    }

    /** Writes a project; returns false when the file could not be stored. */
    fun save(
        projectId: String,
        name: String,
        snapshot: ProjectSnapshot,
        updatedAt: Long = System.currentTimeMillis(),
    ): Boolean = commitReservedSave(projectId, name, snapshot, reserveSave(projectId), updatedAt)

    /** Writes only if [revision] is still current; delete/rename/save serialize here. */
    fun commitReservedSave(
        projectId: String,
        name: String,
        snapshot: ProjectSnapshot,
        revision: Long,
        updatedAt: Long = System.currentTimeMillis(),
    ): Boolean = synchronized(writeLock) {
        if (projectId in presetRemovals || saveRevisions[projectId] != revision) return@synchronized false
        val directory = File(rootDir, projectId)
        if (!directory.isDirectory && !directory.mkdirs()) {
            return@synchronized false
        }
        val target = File(directory, PROJECT_FILE_NAME)
        // Every write uses its own temporary file, so two writes can never mix up their
        // content.
        val temporary = File(directory, "$PROJECT_FILE_NAME.${System.nanoTime()}.tmp")
        try {
            temporary.writeText(serialize(projectId, name, updatedAt, snapshot).toString())
            moveReplacing(temporary, target)
            true
        } catch (error: Exception) {
            temporary.delete()
            false
        }
    }

    /**
     * Moves [source] onto [target] and replaces an existing file.
     *
     * The atomic move is a rename inside the same directory: the project file is never
     * half written, and the previous version stays readable until the rename succeeds.
     */
    private fun moveReplacing(source: File, target: File) {
        try {
            Files.move(
                source.toPath(),
                target.toPath(),
                StandardCopyOption.REPLACE_EXISTING,
                StandardCopyOption.ATOMIC_MOVE,
            )
        } catch (atomicError: Exception) {
            Files.move(source.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING)
        }
    }

    /** Removes the manifest, retaining any user audio stored alongside it. */
    fun delete(projectId: String): Boolean = synchronized(writeLock) {
        if (projectId in presetRemovals) return@synchronized false
        saveRevisions[projectId] = (saveRevisions[projectId] ?: 0L) + 1L
        val directory = File(rootDir, projectId)
        val manifest = File(directory, PROJECT_FILE_NAME)
        if (manifest.exists() && !manifest.delete()) return@synchronized false
        directory.delete()
        synchronized(lastProjectLock) {
            if (lastProjectId() == projectId) setLastProjectId("")
        }
        true
    }

    /** Renames an existing project under the same commit lock used by autosaves. */
    fun rename(projectId: String, name: String): Boolean = synchronized(writeLock) {
        if (projectId in presetRemovals) return@synchronized false
        val target = File(File(rootDir, projectId), PROJECT_FILE_NAME)
        if (!target.isFile) return@synchronized false
        val file = runCatching { parseProject(target) }.getOrNull()
            ?: return@synchronized false
        saveRevisions[projectId] = (saveRevisions[projectId] ?: 0L) + 1L
        val temporary = File(target.parentFile, "$PROJECT_FILE_NAME.${System.nanoTime()}.tmp")
        try {
            temporary.writeText(serialize(projectId, name, file.updatedAt, file.snapshot).toString())
            moveReplacing(temporary, target)
            true
        } catch (error: Exception) {
            temporary.delete()
            false
        }
    }

    private fun parseSummary(file: File): ProjectSummary {
        val json = JSONObject(file.readText())
        val tracks = json.optJSONArray("tracks") ?: JSONArray()
        return ProjectSummary(
            projectId = json.optString("projectId", file.parentFile?.name.orEmpty()),
            name = json.optString("name", "Untitled"),
            updatedAt = json.optLong("updatedAt", 0L),
            trackCount = tracks.length(),
        )
    }

    private fun parseProject(file: File): ProjectFile {
        val json = JSONObject(file.readText())
        val tracksJson = json.optJSONArray("tracks") ?: JSONArray()
        val tracks = ArrayList<TrackUi>(tracksJson.length())
        val clips = ArrayList<ClipUi>()
        // The clip ids must be unique over the whole project: the timeline addresses the
        // clips by id, so a per track fallback would break the editing commands.
        var fallbackClipId = 0
        for (trackIndex in 0 until tracksJson.length()) {
            val trackJson = tracksJson.optJSONObject(trackIndex) ?: continue
            val trackId = trackJson.optInt("id", trackIndex + 1)
            tracks.add(
                TrackUi(
                    id = trackId,
                    name = trackJson.optString("name", "Track $trackId"),
                    input = parseInput(trackJson.optString("inputSource", "")),
                    armed = trackJson.optBoolean("armed", false),
                    muted = trackJson.optBoolean("muted", false),
                    solo = trackJson.optBoolean("solo", false),
                    gainDb = trackJson.optDouble("gain", 0.0).toFloat(),
                    pan = trackJson.optDouble("pan", 0.0).toFloat(),
                    eq = parseEq(trackJson.optJSONObject("eq")),
                    reverbSend = trackJson.optDouble("reverbSend", 0.0).toFloat().coerceIn(0f, 1f),
                    role = parseRole(trackJson.optString("role", "OTHER")),
                    m5KeysRole = parseM5KeysRole(trackJson.optString("m5KeysRole", "RIFF")),
                ),
            )
            val clipsJson = trackJson.optJSONArray("clips") ?: JSONArray()
            for (clipIndex in 0 until clipsJson.length()) {
                val clipJson = clipsJson.optJSONObject(clipIndex) ?: continue
                fallbackClipId += 1
                val clipId = clipJson.optInt("id", fallbackClipId)
                clips.add(
                    ClipUi(
                        id = clipId,
                        trackId = trackId,
                        name = clipJson.optString("name", "Clip ${clipIndex + 1}"),
                        startFrame = clipJson.optLong("startFrame", 0L),
                        lengthFrames = clipJson.optLong("lengthFrames", 0L),
                        wavPath = clipJson.optString("wavPath", "").ifBlank { null },
                        trimStartFrames = clipJson.optLong("trimStartFrames", 0L),
                        totalFrames = clipJson.optLong("totalFrames", 0L),
                    ),
                )
            }
        }
        val signature = json.optJSONObject("timeSignature")
        val preset = if (json.has("appliedStyle")) {
            StylePresetParser.parseStored(json.getJSONObject("appliedStyle")).getOrThrow()
        } else null
        val m5 = if (json.has("m5")) {
            AdaptiveAcousticsJson.read(json.getJSONObject("m5"), stored = true)
        } else M5StyleSettings()
        return ProjectFile(
            projectId = json.optString("projectId", file.parentFile?.name.orEmpty()),
            name = json.optString("name", "Untitled"),
            updatedAt = json.optLong("updatedAt", 0L),
            snapshot = ProjectSnapshot(
                tracks = tracks,
                clips = clips,
                bpm = json.optDouble("bpm", 120.0),
                timeSignature = TimeSignatureUi(
                    numerator = signature?.optInt("numerator", 4) ?: 4,
                    denominator = signature?.optInt("denominator", 4) ?: 4,
                ),
                masterGainDb = json.optDouble("masterGain", 0.0).toFloat(),
                // Spec 008: legacy M2 projects have no `masterLimiter` object; they load
                // with a disabled limiter (the bypass default).
                masterLimiter = parseLimiter(json.optJSONObject("masterLimiter")),
                // Spec 009: legacy projects without `masterReverb` load with reverb off.
                masterReverb = parseReverb(json.optJSONObject("masterReverb")),
                // Spec 014: an applied style preset is stored by its display name.
                stylePresetName = json.optString("stylePreset", "")
                    .takeIf { it.isNotBlank() },
                // Spec 014: legacy projects have no intensity and load at the authored 100%.
                styleIntensity = json.readStyleIntensity(),
                // Spec 014: the measured vocal analysis is optional; projects without it
                // simply have no measured formants.
                voiceAnalysis = VoiceAnalysisParser.fromJson(json.optJSONObject("voiceAnalysis")),
                presetId = if (json.has("presetId")) {
                    (json.get("presetId") as? String)?.takeIf(::isStylePresetId)
                        ?: throw IllegalArgumentException("Invalid project preset ID")
                } else null,
                stylePreset = preset,
                m5 = m5,
                voiceSections = json.readVoiceSections(),
                voiceCalibration = json.readVoiceCalibration(tracks, clips),
            ),
        )
    }

    private fun serialize(
        projectId: String,
        name: String,
        updatedAt: Long,
        snapshot: ProjectSnapshot,
    ): JSONObject {
        val json = JSONObject()
        json.put("schemaVersion", SCHEMA_VERSION)
        json.put("projectId", projectId)
        json.put("name", name)
        json.put("updatedAt", updatedAt)
        json.put("bpm", snapshot.bpm)
        json.put(
            "timeSignature",
            JSONObject()
                .put("numerator", snapshot.timeSignature.numerator)
                .put("denominator", snapshot.timeSignature.denominator),
        )
        // The master gain is stored in dB, exactly like the fader of the mixer.
        json.put("masterGain", snapshot.masterGainDb.toDouble())
        // Spec 008: the master limiter lives at the project root.
        json.put(
            "masterLimiter",
            JSONObject()
                .put("enabled", snapshot.masterLimiter.enabled)
                .put("ceilingDb", snapshot.masterLimiter.ceilingDb.toDouble())
                .put("releaseMs", snapshot.masterLimiter.releaseMs.toDouble()),
        )

        // Spec 009: the master reverb lives at the project root, next to the limiter.
        json.put(
            "masterReverb",
            JSONObject()
                .put("enabled", snapshot.masterReverb.enabled)
                .put("roomSize", snapshot.masterReverb.roomSize.toDouble())
                .put("damping", snapshot.masterReverb.damping.toDouble())
                .put("width", snapshot.masterReverb.width.toDouble())
                .put("returnGain", snapshot.masterReverb.returnGain.toDouble()),
        )
        // Spec 014: the applied style preset is re-applied when the project is opened.
        snapshot.stylePresetName?.let { json.put("stylePreset", it) }
        snapshot.presetId?.let {
            require(isStylePresetId(it))
            json.put("presetId", it)
        }
        snapshot.stylePreset?.let { json.put("appliedStyle", StylePresetSerializer.serializeStored(it)) }
        json.put("m5", JSONObject().also { AdaptiveAcousticsJson.writeInto(it, snapshot.m5, stored = true) })
        json.writeVoiceSections(snapshot.voiceSections)
        json.writeVoiceCalibration(snapshot.voiceCalibration.forVocalClips(snapshot.tracks, snapshot.clips))
        json.writeStyleIntensity(snapshot.styleIntensity)
        // Spec 014: the measured vocal analysis travels with the project.
        snapshot.voiceAnalysis?.let { analysis ->
            val analysisJson = VoiceAnalysisParser.toJson(analysis)
            analysisJson.put("clipId", analysis.clipId)
            json.put("voiceAnalysis", analysisJson)
        }

        val tracksJson = JSONArray()
        snapshot.tracks.forEach { track ->
            val trackJson = JSONObject()
            trackJson.put("id", track.id)
            trackJson.put("name", track.name)
            trackJson.put("inputSource", track.input.name)
            trackJson.put("gain", track.gainDb.toDouble())
            trackJson.put("pan", track.pan.toDouble())
            trackJson.put("muted", track.muted)
            trackJson.put("solo", track.solo)
            trackJson.put("armed", track.armed)
            trackJson.put("reverbSend", track.reverbSend.toDouble())
            trackJson.put("role", track.role.name)
            trackJson.put("m5KeysRole", track.m5KeysRole.name)
            // Spec 008: the channel EQ travels with its track. Older readers simply
            // ignore this object, so the schema stays backward compatible.
            trackJson.put(
                "eq",
                JSONObject()
                    .put("enabled", track.eq.enabled)
                    .put("hpfEnabled", track.eq.hpfEnabled)
                    .put("hpfFreqHz", track.eq.hpfFreqHz.toDouble())
                    .put("lowGainDb", track.eq.lowGainDb.toDouble())
                    .put("midGainDb", track.eq.midGainDb.toDouble())
                    .put("midFreqHz", track.eq.midFreqHz.toDouble())
                    .put("highGainDb", track.eq.highGainDb.toDouble()),
            )

            val clipsJson = JSONArray()
            snapshot.clips.filter { it.trackId == track.id }.forEach { clip ->
                clipsJson.put(
                    JSONObject()
                        .put("id", clip.id)
                        .put("name", clip.name)
                        .put("wavPath", clip.wavPath.orEmpty())
                        .put("startFrame", clip.startFrame)
                        .put("trimStartFrames", clip.trimStartFrames)
                        .put("lengthFrames", clip.lengthFrames)
                        .put("totalFrames", clip.totalFrames),
                )
            }
            trackJson.put("clips", clipsJson)
            tracksJson.put(trackJson)
        }
        json.put("tracks", tracksJson)
        return json
    }

    private fun parseInput(name: String): TrackInput =
        TrackInput.entries.firstOrNull { it.name == name } ?: TrackInput.IN_1

    private fun parseRole(name: String): TrackRole =
        TrackRole.entries.firstOrNull { it.name == name } ?: TrackRole.OTHER

    private fun parseM5KeysRole(name: String): M5KeysRole =
        M5KeysRole.entries.firstOrNull { it.name == name } ?: M5KeysRole.RIFF

    /** EQ of a track; a missing object (legacy M2 projects) means "EQ off". */
    private fun parseEq(eqJson: JSONObject?): ChannelEqUi {
        if (eqJson == null) return ChannelEqUi()
        return ChannelEqUi(
            enabled = eqJson.optBoolean("enabled", false),
            hpfEnabled = eqJson.optBoolean("hpfEnabled", false),
            hpfFreqHz = eqJson.optDouble("hpfFreqHz", 80.0).toFloat(),
            lowGainDb = eqJson.optDouble("lowGainDb", 0.0).toFloat(),
            midGainDb = eqJson.optDouble("midGainDb", 0.0).toFloat(),
            midFreqHz = eqJson.optDouble("midFreqHz", 1000.0).toFloat(),
            highGainDb = eqJson.optDouble("highGainDb", 0.0).toFloat(),
        )
    }

    /** Master limiter; a missing object (legacy M2 projects) means "limiter off". */
    private fun parseLimiter(limiterJson: JSONObject?): MasterLimiterUi {
        if (limiterJson == null) return MasterLimiterUi()
        return MasterLimiterUi(
            enabled = limiterJson.optBoolean("enabled", false),
            ceilingDb = limiterJson.optDouble("ceilingDb", -0.3).toFloat(),
            releaseMs = limiterJson.optDouble("releaseMs", 80.0).toFloat(),
        )
    }

    /** Master reverb; a missing object (legacy projects) means "reverb off" (Spec 009). */
    private fun parseReverb(reverbJson: JSONObject?): MasterReverbUi {
        if (reverbJson == null) return MasterReverbUi()
        return MasterReverbUi(
            enabled = reverbJson.optBoolean("enabled", false),
            roomSize = reverbJson.optDouble("roomSize", 0.55).toFloat().coerceIn(0f, 1f),
            damping = reverbJson.optDouble("damping", 0.45).toFloat().coerceIn(0f, 1f),
            width = reverbJson.optDouble("width", 1.0).toFloat().coerceIn(0f, 1f),
            returnGain = reverbJson.optDouble("returnGain", 0.50).toFloat().coerceIn(0f, 1.5f),
        )
    }

    private companion object {
        const val SCHEMA_VERSION = 1
        const val PROJECT_FILE_NAME = "project.json"
        const val KEY_LAST_PROJECT = "last_project_id"
    }
}
