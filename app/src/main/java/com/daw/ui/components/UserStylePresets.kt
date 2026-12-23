package com.daw.ui.components

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Checkbox
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import com.daw.ui.studio.StoredStylePreset
import com.daw.ui.studio.StylePreset
import com.daw.ui.studio.StylePresetStore
import com.daw.ui.theme.StudioText
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

private enum class PresetNameAction(val title: String) {
    Save("Сохранить как…"), Rename("Переименовать"), Measure("Собрать по моему голосу"),
}

@Composable
internal fun UserStylePresets(
    store: StylePresetStore,
    entries: List<StoredStylePreset>,
    appliedId: String?,
    currentStyle: (includeRoleMix: Boolean) -> StylePreset,
    canMeasure: Boolean,
    measure: suspend (StylePreset) -> StylePreset?,
    apply: suspend (StoredStylePreset) -> Unit,
    delete: suspend (StoredStylePreset) -> Unit,
    rename: suspend (StoredStylePreset, String) -> StoredStylePreset,
    refresh: suspend () -> Unit,
) {
    val resolver = LocalContext.current.contentResolver
    val scope = rememberCoroutineScope()
    var selectedId by remember { mutableStateOf(appliedId) }
    val selected = entries.firstOrNull { it.id == selectedId }
    var message by remember { mutableStateOf<String?>(null) }
    var busy by remember { mutableStateOf(false) }
    var naming by remember { mutableStateOf<PresetNameAction?>(null) }
    var name by remember { mutableStateOf("") }
    var includeRoleMix by remember { mutableStateOf(false) }
    var deleting by remember { mutableStateOf<StoredStylePreset?>(null) }
    var exportText by remember { mutableStateOf<String?>(null) }

    fun runOperation(operation: suspend () -> Unit) {
        if (busy) return
        busy = true
        message = null
        scope.launch {
            try {
                operation()
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                message = error.message ?: "Операция с пресетом не выполнена"
            } finally {
                busy = false
            }
        }
    }

    fun openName(action: PresetNameAction, initial: String = "") {
        name = initial
        includeRoleMix = false
        naming = action
    }

    val importer = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        runOperation {
            val (entry, warnings) = withContext(Dispatchers.IO) {
                resolver.openInputStream(uri)?.bufferedReader()?.use(store::import)
                    ?: error("Не удалось открыть JSON")
            }
            selectedId = entry.id
            refresh()
            message = listOf("Импортирован: ${entry.preset.presetName}").plus(warnings).joinToString("\n")
        }
    }
    val exporter = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/json")) { uri ->
        val text = exportText
        exportText = null
        if (uri == null || text == null) return@rememberLauncherForActivityResult
        runOperation {
            withContext(Dispatchers.IO) {
                resolver.openOutputStream(uri)?.bufferedWriter()?.use { it.write(text) }
                    ?: error("Не удалось сохранить JSON")
            }
            message = "JSON экспортирован"
        }
    }

    Column(Modifier.fillMaxWidth().testTag("m5_user_presets")) {
        Text("Мои пресеты", style = StudioText.Mono)
        Text("Библиотека хранит стиль, M5 и однозначные EQ/Sends по ролям. Импорт и сохранение не меняют звук.")
        entries.forEach { entry ->
            val pick = { selectedId = entry.id }
            Row(verticalAlignment = Alignment.CenterVertically) {
                RadioButton(selected = selectedId == entry.id, onClick = pick, enabled = !busy)
                TextButton(
                    onClick = pick,
                    enabled = !busy,
                    modifier = Modifier.testTag("m5_user_preset_${entry.id}"),
                ) { Text(entry.preset.presetName + if (entry.id == appliedId) " · применён" else "") }
            }
        }
        Row {
            TextButton(onClick = { openName(PresetNameAction.Save) }, enabled = !busy, modifier = Modifier.testTag("m5_save_preset")) {
                Text("Сохранить как…")
            }
            TextButton(onClick = { openName(PresetNameAction.Measure) }, enabled = !busy && canMeasure, modifier = Modifier.testTag("m5_measure_preset")) {
                Text("Собрать по моему голосу")
            }
        }
        Row {
            TextButton(onClick = { importer.launch(arrayOf("application/json", "text/plain", "application/octet-stream")) }, enabled = !busy) {
                Text("Импорт JSON")
            }
            TextButton(onClick = {
                val entry = selected ?: return@TextButton
                runOperation {
                    exportText = withContext(Dispatchers.IO) { store.export(entry.id) }
                    exporter.launch("${entry.id}.json")
                }
            }, enabled = !busy && selected != null) { Text("Экспорт JSON") }
        }
        if (selected != null) {
            Row {
                TextButton(onClick = {
                    runOperation { apply(selected) }
                }, enabled = !busy, modifier = Modifier.testTag("m5_apply_user_preset")) { Text("Применить") }
                TextButton(onClick = { openName(PresetNameAction.Rename, selected.preset.presetName) }, enabled = !busy) {
                    Text("Переименовать")
                }
                TextButton(onClick = { deleting = selected }, enabled = !busy) { Text("Удалить") }
            }
        }
        message?.let { Text(it, Modifier.testTag("m5_preset_message")) }
    }

    naming?.let { action ->
        AlertDialog(
            onDismissRequest = { naming = null },
            title = { Text(action.title) },
            text = {
                Column {
                    OutlinedTextField(name, { name = it }, label = { Text("Имя пресета") }, singleLine = true)
                    if (action != PresetNameAction.Rename) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Checkbox(
                                checked = includeRoleMix,
                                onCheckedChange = { includeRoleMix = it },
                                modifier = Modifier.testTag("m5_save_role_mix"),
                            )
                            Text("Включить EQ/Sends для ролей с одной дорожкой")
                        }
                    }
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    val entered = name
                    val saveRoleMix = includeRoleMix
                    naming = null
                    runOperation {
                        val entry = when (action) {
                            PresetNameAction.Rename -> {
                                val target = requireNotNull(selected)
                                rename(target, entered)
                            }
                            PresetNameAction.Save, PresetNameAction.Measure -> {
                                val current = currentStyle(saveRoleMix)
                                val preset = if (action == PresetNameAction.Measure) {
                                    checkNotNull(measure(current)) { "Не удалось проанализировать выбранный вокальный клип" }
                                } else current
                                withContext(Dispatchers.IO) { store.create(entered, preset) }
                            }
                        }
                        selectedId = entry.id
                        refresh()
                    }
                }, enabled = name.isNotBlank()) { Text("Сохранить") }
            },
            dismissButton = { TextButton(onClick = { naming = null }) { Text("Отмена") } },
        )
    }
    deleting?.let { entry ->
        AlertDialog(
            onDismissRequest = { deleting = null },
            title = { Text("Удалить «${entry.preset.presetName}»?") },
            confirmButton = { TextButton(onClick = {
                deleting = null
                runOperation {
                    delete(entry)
                    selectedId = null
                    refresh()
                }
            }) { Text("Удалить") } },
            dismissButton = { TextButton(onClick = { deleting = null }) { Text("Отмена") } },
        )
    }
}
