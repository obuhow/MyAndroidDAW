package com.daw.ui.studio

import java.io.File
import java.io.IOException
import java.io.Reader
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.NoSuchFileException
import java.nio.file.StandardCopyOption
import java.nio.file.StandardOpenOption
import java.nio.file.attribute.BasicFileAttributes
import java.time.Instant
import java.util.Locale
import java.util.UUID

internal fun isStylePresetId(id: String): Boolean = id.matches(Regex("[a-z0-9_-]{1,64}"))

internal data class StoredStylePreset(val id: String, val preset: StylePreset, val factory: Boolean = false)

/** Call on IO. Only user entries are written; the asset IDs are reserved. */
internal class StylePresetStore(
    internal val directory: File,
    private val readAsset: (String) -> String,
) {
    private val factories by lazy {
        FACTORY_IDS.map { id ->
            StoredStylePreset(id, StylePresetParser.parse(readAsset(id)).getOrThrow().copy(presetOrigin = "factory"), true)
        }
    }

    @Synchronized
    fun list(): List<StoredStylePreset> = factories +
        directory.listFiles().orEmpty().mapNotNull { file ->
            val id = file.nameWithoutExtension
            if (!file.isFile || file.extension != "json" || !isStylePresetId(id) || id in FACTORY_IDS) return@mapNotNull null
            runCatching {
                val preset = file.bufferedReader().use { StylePresetParser.parseStored(readDocument(it)).getOrThrow() }
                StoredStylePreset(id, preset)
            }.getOrNull()
        }.sortedBy { nameKey(it.preset.presetName) }

    @Synchronized
    fun resolve(id: String?, legacyName: String?): StoredStylePreset? {
        if (id == null && legacyName == null) return null
        return list().firstOrNull { if (id != null) it.id == id else it.factory && it.preset.presetName == legacyName }
    }

    @Synchronized
    fun resolveProjectStyle(state: ProjectSnapshot): ProjectSnapshot? {
        if (state.presetId?.let { id -> isStylePresetId(id) && id !in FACTORY_IDS && deletedFile(id).isFile } == true) {
            return state.withoutStylePreset()
        }
        val entry = runCatching { resolve(state.presetId, state.stylePresetName) }.getOrNull()
        if (state.presetId != null && entry == null) {
            return state.takeIf { it.stylePreset != null || it.stylePresetName == null }
        }
        val preset = state.stylePreset ?: entry?.preset
        if (preset == null) return state.takeIf { it.stylePresetName == null }
        val name = entry?.preset?.presetName ?: preset.presetName
        return state.copy(presetId = entry?.id, stylePresetName = name, stylePreset = preset.copy(presetName = name))
    }

    @Synchronized
    fun create(name: String, preset: StylePreset): StoredStylePreset {
        val candidate = preset.copy(
            presetName = name.trim(),
            createdAt = Instant.now().toString(),
            presetOrigin = if (preset.presetOrigin == "measured") "measured" else "user",
        )
        require(StylePresetParser.validate(candidate)) { "Проверьте значения пресета перед сохранением в библиотеку" }
        return insert(candidate)
    }

    @Synchronized
    fun import(reader: Reader): Pair<StoredStylePreset, List<String>> {
        val result = StylePresetParser.parse(readDocument(reader))
        val preset = result.getOrThrow()
        return insert(preset.copy(
            presetName = preset.presetName.trim(),
            presetOrigin = if (preset.presetOrigin == "factory") "user" else preset.presetOrigin,
        )) to result.warnings
    }

    @Synchronized
    fun rename(id: String, name: String): StoredStylePreset {
        val entry = userEntry(id)
        val renamed = entry.preset.copy(presetName = name.trim())
        checkName(renamed.presetName, excluding = id)
        write(id, renamed)
        return entry.copy(preset = renamed)
    }

    @Synchronized
    fun delete(id: String, appliedId: String? = null) {
        require(id != appliedId) { "Сначала снимите применённый пресет. Удаление активного пресета пока недоступно." }
        validateDeletion(id)
        commitDeletion(id)
        syncPresetDeletionDirectory(directory.toPath())
    }

    internal fun validateDeletion(id: String) {
        // The uncommitted side must survive a restart even for a just-created ID.
        val source = synchronized(this) {
            userEntry(id)
            check(!deletionCommitted(id)) { "Пресет уже удалён" }
            FileChannel.open(file(id).toPath(), StandardOpenOption.WRITE)
        }
        source.use { it.force(true) }
        syncPresetDeletionDirectory(directory.toPath())
        generateSequence(directory.toPath().parent) { it.parent }.take(2)
            .forEach(::syncPresetDeletionDirectory)
    }

    @Synchronized
    internal fun commitDeletion(id: String) {
        // The same atomic rename retires the entry and records explicit deletion for
        // projects that have not been opened or saved since it was applied.
        require(id !in FACTORY_IDS && isStylePresetId(id))
        Files.move(file(id).toPath(), deletedFile(id).toPath(), StandardCopyOption.ATOMIC_MOVE)
    }

    internal fun deletionCommitted(id: String): Boolean {
        require(id !in FACTORY_IDS && isStylePresetId(id))
        return try {
            if (!Files.readAttributes(deletedFile(id).toPath(), BasicFileAttributes::class.java).isRegularFile) {
                throw IOException("Invalid preset deletion marker")
            }
            true
        } catch (_: NoSuchFileException) {
            false
        }
    }

    @Synchronized
    fun export(id: String): String = StylePresetSerializer.serialize(
        requireNotNull(resolve(id, null)) { "Пресет не найден" }.preset,
    ).toString(2)

    private fun insert(preset: StylePreset): StoredStylePreset {
        checkName(preset.presetName)
        val id = UUID.randomUUID().toString()
        write(id, preset)
        return StoredStylePreset(id, preset)
    }

    private fun userEntry(id: String): StoredStylePreset {
        require(id !in FACTORY_IDS) { "Заводской пресет изменить нельзя" }
        return requireNotNull(resolve(id, null)) { "Пресет не найден" }
    }

    private fun checkName(name: String, excluding: String? = null) {
        require(name.isNotBlank() && name.none { it.isISOControl() }) { "Введите имя пресета" }
        require(list().none { it.id != excluding && nameKey(it.preset.presetName) == nameKey(name) }) {
            "Пресет с таким именем уже существует"
        }
    }

    private fun write(id: String, preset: StylePreset) {
        val text = StylePresetSerializer.serializeStored(preset).toString()
        require(text.length <= MAX_DOCUMENT_CHARS) { "Файл пресета слишком большой" }
        Files.createDirectories(directory.toPath())
        val temporary = Files.createTempFile(directory.toPath(), "preset-", ".tmp").toFile()
        try {
            temporary.outputStream().use {
                it.write(text.toByteArray(Charsets.UTF_8))
                it.fd.sync()
            }
            Files.move(temporary.toPath(), file(id).toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        } finally {
            temporary.delete()
        }
    }

    private fun file(id: String) = File(directory, "$id.json")
    private fun deletedFile(id: String): File {
        require(isStylePresetId(id))
        return File(directory, "$id.deleted")
    }

    private fun nameKey(name: String) = name.trim().lowercase(Locale.ROOT)

    private fun readDocument(reader: Reader): String = buildString {
        val buffer = CharArray(4096)
        while (true) {
            val read = reader.read(buffer)
            if (read < 0) break
            require(length + read <= MAX_DOCUMENT_CHARS) { "Файл пресета слишком большой" }
            append(buffer, 0, read)
        }
    }

    private companion object {
        val FACTORY_IDS = listOf(
            "intimate_vocal", "wide_ambient", "dry_punchy", "vintage_warmth",
            "chest_felt", "falsetto_air", "ghost_duet", "bellows_room",
        )
        const val MAX_DOCUMENT_CHARS = 256 * 1024
    }
}
