package com.daw.ui.components

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import com.daw.ui.studio.BarBeatTickUi
import com.daw.ui.studio.ExportRangeUi
import com.daw.ui.studio.ProjectSummary
import com.daw.ui.studio.TimeSignatureUi
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Ticks per beat of `dsp::TempoGrid` (`dsp::kTicksPerBeat`); the tick field is 0..959. */
private const val TicksPerBeat = 960

/** BPM / tap tempo / time signature dialog of the Top Transport Bar. */
@Composable
fun BpmDialog(
    bpm: Double,
    timeSignature: TimeSignatureUi,
    onBpmChange: (Double) -> Unit,
    onTimeSignatureChange: (Int, Int) -> Unit,
    onDismiss: () -> Unit,
) {
    var localBpm by remember { mutableDoubleStateOf(bpm) }
    var taps by remember { mutableStateOf(emptyList<Long>()) }
    var tapHint by remember { mutableStateOf("Tap Tempo") }

    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = StudioColors.SurfaceElevated,
        title = {
            Text(
                text = "Tempo",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    StudioToolButton(
                        label = "-1",
                        testTag = "bpm_minus",
                        onClick = {
                            localBpm = (localBpm - 1.0).coerceIn(20.0, 300.0)
                            onBpmChange(localBpm)
                        },
                    )
                    Text(
                        text = "%.1f".format(localBpm),
                        style = StudioText.MonoLarge,
                        color = StudioColors.TextPrimary,
                    )
                    StudioToolButton(
                        label = "+1",
                        testTag = "bpm_plus",
                        onClick = {
                            localBpm = (localBpm + 1.0).coerceIn(20.0, 300.0)
                            onBpmChange(localBpm)
                        },
                    )
                }
                Slider(
                    value = localBpm.toFloat(),
                    onValueChange = {
                        localBpm = it.toDouble().coerceIn(20.0, 300.0)
                        onBpmChange(localBpm)
                    },
                    valueRange = 20f..300f,
                    modifier = Modifier.testTag("bpm_slider"),
                )
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    listOf(4 to 4, 1 to 1, 3 to 4, 6 to 8).forEach { (numerator, denominator) ->
                        val label = "$numerator/$denominator"
                        val selected = timeSignature.numerator == numerator &&
                            timeSignature.denominator == denominator
                        StudioToolButton(
                            label = label,
                            testTag = "time_signature_${numerator}_$denominator",
                            onClick = { onTimeSignatureChange(numerator, denominator) },
                            active = selected,
                            accent = StudioColors.Selection,
                        )
                    }
                }
                TextButton(
                    onClick = {
                        val now = System.currentTimeMillis()
                        val updated = (taps + now).takeLast(5)
                        taps = updated
                        if (updated.size >= 2) {
                            val intervals = updated.zipWithNext { first, second ->
                                (second - first).toDouble()
                            }
                            val average = intervals.average()
                            if (average > 50.0) {
                                val tapped = (60000.0 / average).coerceIn(20.0, 300.0)
                                localBpm = tapped
                                onBpmChange(tapped)
                                tapHint = "Tap Tempo (%.1f)".format(tapped)
                            }
                        } else {
                            tapHint = "Tap Tempo (keep tapping)"
                        }
                    },
                    modifier = Modifier.testTag("tap_tempo"),
                ) {
                    Text(text = tapHint, style = StudioText.MonoSmall, color = StudioColors.TextMuted)
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.testTag("bpm_close")) {
                Text("Close", style = StudioText.MonoSmall)
            }
        },
    )
}

/** WAV export format of the mixer master section (`nativeValue` is the JNI format id). */
enum class WavExportFormat(val label: String, val nativeValue: Int) {
    PCM24("24-bit PCM", 0),
    FLOAT32("32-bit Float", 1),
}

/**
 * Project manager of the Top Transport Bar (Spec 006).
 *
 * The list shows every saved project with its name, its date and its number of tracks.
 * A project can be opened, renamed, saved under a new name or deleted; "New Project"
 * starts an empty session.
 */
@Composable
fun ProjectsDialog(
    projects: List<ProjectSummary>,
    currentProjectId: String,
    currentName: String,
    onNewProject: () -> Unit,
    onSaveAs: (String) -> Unit,
    onRename: (String, String) -> Unit,
    onOpen: (String) -> Unit,
    onDelete: (String) -> Unit,
    onDismiss: () -> Unit,
) {
    var renamingId by remember { mutableStateOf<String?>(null) }
    var renameText by remember { mutableStateOf("") }
    var saveAsText by remember { mutableStateOf("") }
    var showSaveAs by remember { mutableStateOf(false) }

    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = StudioColors.SurfaceElevated,
        title = {
            Text(
                text = "Projects",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
        },
        text = {
            Column(
                modifier = Modifier.heightIn(max = 380.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                if (showSaveAs) {
                    OutlinedTextField(
                        value = saveAsText,
                        onValueChange = { saveAsText = it },
                        label = { Text("Project name", style = StudioText.MonoSmall) },
                        singleLine = true,
                        modifier = Modifier.testTag("project_name_field"),
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        TextButton(
                            onClick = {
                                val name = saveAsText.trim().ifBlank { currentName }
                                onSaveAs(name)
                                showSaveAs = false
                                saveAsText = ""
                            },
                            modifier = Modifier.testTag("project_save_as_confirm"),
                        ) {
                            Text("Save As", style = StudioText.MonoSmall)
                        }
                        TextButton(
                            onClick = {
                                showSaveAs = false
                                saveAsText = ""
                            },
                            modifier = Modifier.testTag("project_save_as_cancel"),
                        ) {
                            Text("Cancel", style = StudioText.MonoSmall)
                        }
                    }
                }

                if (projects.isEmpty()) {
                    Text(
                        text = "No saved projects yet.",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                    )
                }

                Column(
                    modifier = Modifier.verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    projects.forEach { project ->
                        Column(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(vertical = 2.dp),
                            verticalArrangement = Arrangement.spacedBy(2.dp),
                        ) {
                            Text(
                                text = if (project.projectId == currentProjectId) {
                                    "● ${project.name}"
                                } else {
                                    project.name
                                },
                                style = StudioText.Mono,
                                color = StudioColors.TextPrimary,
                            )
                            Text(
                                text = "${formatProjectDate(project.updatedAt)} · " +
                                    "${project.trackCount} tracks",
                                style = StudioText.MonoSmall,
                                color = StudioColors.TextMuted,
                            )
                            if (renamingId == project.projectId) {
                                OutlinedTextField(
                                    value = renameText,
                                    onValueChange = { renameText = it },
                                    singleLine = true,
                                    modifier = Modifier.testTag("project_rename_field"),
                                )
                                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    TextButton(
                                        onClick = {
                                            val name = renameText.trim()
                                            if (name.isNotBlank()) {
                                                onRename(project.projectId, name)
                                            }
                                            renamingId = null
                                        },
                                        modifier = Modifier.testTag("project_rename_confirm"),
                                    ) {
                                        Text("OK", style = StudioText.MonoSmall)
                                    }
                                    TextButton(
                                        onClick = { renamingId = null },
                                        modifier = Modifier.testTag("project_rename_cancel"),
                                    ) {
                                        Text("Cancel", style = StudioText.MonoSmall)
                                    }
                                }
                            } else {
                                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    TextButton(
                                        onClick = { onOpen(project.projectId) },
                                        modifier = Modifier.testTag("project_open"),
                                    ) {
                                        Text("Open", style = StudioText.MonoSmall)
                                    }
                                    TextButton(
                                        onClick = {
                                            renamingId = project.projectId
                                            renameText = project.name
                                        },
                                        modifier = Modifier.testTag("project_rename"),
                                    ) {
                                        Text("Rename", style = StudioText.MonoSmall)
                                    }
                                    TextButton(
                                        onClick = { onDelete(project.projectId) },
                                        modifier = Modifier.testTag("project_delete"),
                                    ) {
                                        Text("Delete", style = StudioText.MonoSmall)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onNewProject, modifier = Modifier.testTag("project_new")) {
                Text("New Project", style = StudioText.MonoSmall)
            }
        },
        dismissButton = {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                TextButton(
                    onClick = {
                        showSaveAs = true
                        saveAsText = currentName
                    },
                    modifier = Modifier.testTag("project_save_as"),
                ) {
                    Text("Save As", style = StudioText.MonoSmall)
                }
                TextButton(onClick = onDismiss, modifier = Modifier.testTag("project_close")) {
                    Text("Close", style = StudioText.MonoSmall)
                }
            }
        },
    )
}

private fun formatProjectDate(timestamp: Long): String {
    if (timestamp <= 0L) return "unknown date"
    return SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US).format(Date(timestamp))
}

/**
 * Manual `Bar.Beat.Tick` entry of the Top Transport Bar (Spec 006).
 *
 * Bar >= 1, Beat `1..numerator`, Tick `0..959`, typed on a numeric keyboard. The quick
 * buttons shift whole bars; `Go` hands the position to the caller, which converts it
 * to frames through the engine's own `dsp::TempoGrid::barBeatTickToFrame`, so the jump
 * lands exactly on the grid position the timeline displays.
 */
@Composable
fun JumpToPositionDialog(
    position: BarBeatTickUi,
    timeSignature: TimeSignatureUi,
    onGo: (bar: Int, beat: Int, tick: Int) -> Unit,
    onDismiss: () -> Unit,
) {
    val maxBeat = timeSignature.numerator.coerceAtLeast(1)
    var barText by remember { mutableStateOf(position.bar.coerceAtLeast(1).toString()) }
    var beatText by remember { mutableStateOf(position.beat.coerceIn(1, maxBeat).toString()) }
    var tickText by remember { mutableStateOf(position.tick.coerceIn(0, TicksPerBeat - 1).toString()) }

    val bar = barText.toIntOrNull()
    val beat = beatText.toIntOrNull()
    val tick = tickText.toIntOrNull()
    val valid = bar != null && bar >= 1 &&
        beat != null && beat in 1..maxBeat &&
        tick != null && tick in 0 until TicksPerBeat

    /** Writes the shifted position back into the fields (clamped to the valid range). */
    fun applyPosition(barValue: Int, beatValue: Int, tickValue: Int) {
        barText = barValue.coerceAtLeast(1).toString()
        beatText = beatValue.coerceIn(1, maxBeat).toString()
        tickText = tickValue.coerceIn(0, TicksPerBeat - 1).toString()
    }

    fun currentBar(): Int = bar?.coerceAtLeast(1) ?: position.bar

    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = StudioColors.SurfaceElevated,
        title = {
            Text(
                text = "Jump to Position",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    JumpPositionField(
                        label = "Bar",
                        value = barText,
                        onValueChange = { barText = it },
                        testTag = "jump_bar_field",
                        modifier = Modifier.weight(1f),
                    )
                    JumpPositionField(
                        label = "Beat",
                        value = beatText,
                        onValueChange = { beatText = it },
                        testTag = "jump_beat_field",
                        modifier = Modifier.weight(1f),
                    )
                    JumpPositionField(
                        label = "Tick",
                        value = tickText,
                        onValueChange = { tickText = it },
                        testTag = "jump_tick_field",
                        modifier = Modifier.weight(1f),
                    )
                }
                Row(
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    StudioToolButton(
                        label = "1.1.00",
                        testTag = "jump_reset",
                        onClick = { applyPosition(1, 1, 0) },
                    )
                    StudioToolButton(
                        label = "-1 Bar",
                        testTag = "jump_minus_bar",
                        onClick = { applyPosition(currentBar() - 1, beat ?: 1, tick ?: 0) },
                    )
                    StudioToolButton(
                        label = "+1 Bar",
                        testTag = "jump_plus_bar",
                        onClick = { applyPosition(currentBar() + 1, beat ?: 1, tick ?: 0) },
                    )
                }
                if (!valid) {
                    Text(
                        text = "Bar >= 1 · Beat 1..$maxBeat · Tick 0..${TicksPerBeat - 1}",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                    )
                }
            }
        },
        confirmButton = {
            TextButton(
                enabled = valid,
                onClick = { onGo(bar!!, beat!!, tick!!) },
                modifier = Modifier.testTag("jump_go"),
            ) {
                Text("Go", style = StudioText.MonoSmall)
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.testTag("jump_cancel")) {
                Text("Cancel", style = StudioText.MonoSmall)
            }
        },
    )
}

/**
 * Generic numeric input dialog (Spec 014, point 4): a single decimal field with range
 * validation. The value is committed in one Undo/Redo step through [onCommit].
 */
@Composable
fun NumericInputDialog(
    title: String,
    initialValue: Float,
    minValue: Float,
    maxValue: Float,
    decimals: Int = 2,
    onCommit: (Float) -> Unit,
    onDismiss: () -> Unit,
    testTag: String = "numeric_input_dialog",
) {
    var text by remember { mutableStateOf("%.${decimals}f".format(initialValue)) }
    val parsed = text.toFloatOrNull()
    val valid = parsed != null && parsed in minValue..maxValue

    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = StudioColors.SurfaceElevated,
        title = { Text(title, style = StudioText.Mono, color = StudioColors.TextPrimary) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedTextField(
                    value = text,
                    onValueChange = { raw ->
                        // Allow digits, decimal point and leading minus.
                        text = raw.filter { it.isDigit() || it == '.' || it == '-' }
                    },
                    singleLine = true,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                    modifier = Modifier.testTag("${testTag}_field"),
                )
                if (!valid) {
                    Text(
                        text = "Range: ${"%.${decimals}f".format(minValue)} .. ${"%.${decimals}f".format(maxValue)}",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                    )
                }
            }
        },
        confirmButton = {
            TextButton(
                enabled = valid,
                onClick = {
                    onCommit(parsed!!)
                    onDismiss()
                },
                modifier = Modifier.testTag("${testTag}_ok"),
            ) {
                Text("Применить", style = StudioText.MonoSmall)
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.testTag("${testTag}_cancel")) {
                Text("Отмена", style = StudioText.MonoSmall)
            }
        },
        modifier = Modifier.testTag(testTag),
    )
}

/** One numeric Bar / Beat / Tick field of the jump dialog. */
@Composable
private fun JumpPositionField(
    label: String,
    value: String,
    onValueChange: (String) -> Unit,
    testTag: String,
    modifier: Modifier = Modifier,
) {
    OutlinedTextField(
        value = value,
        onValueChange = { raw ->
            // Digits only: the fields never accept a sign or another locale's digits.
            onValueChange(raw.filter(Char::isDigit).take(3))
        },
        label = { Text(label, style = StudioText.MonoSmall) },
        singleLine = true,
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
        modifier = modifier.testTag(testTag),
    )
}

/** Export WAV dialog of the mixer master section. */
@Composable
fun ExportWavDialog(
    onDismiss: () -> Unit,
    onExport: (WavExportFormat, ExportRangeUi) -> Unit,
    isExporting: Boolean = false,
    resultText: String? = null,
    initialRange: ExportRangeUi = ExportRangeUi(),
    onExportM4: ((WavExportFormat, ExportRangeUi) -> Unit)? = null,
) {
    var format by remember { mutableStateOf(WavExportFormat.PCM24) }
    var range by remember { mutableStateOf(initialRange) }

    AlertDialog(
        onDismissRequest = { if (!isExporting) onDismiss() },
        containerColor = StudioColors.SurfaceElevated,
        title = {
            Text(
                text = "Export WAV",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                if (resultText != null) {
                    Text(
                        text = resultText,
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextPrimary,
                    )
                } else {
                    WavExportFormat.entries.forEach { candidate ->
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier
                                .fillMaxWidth()
                                .clickable(enabled = !isExporting) { format = candidate }
                                .testTag("export_format_${candidate.name}"),
                        ) {
                            RadioButton(
                                selected = format == candidate,
                                onClick = { format = candidate },
                                enabled = !isExporting,
                            )
                            Text(
                                text = candidate.label,
                                style = StudioText.MonoSmall,
                                color = StudioColors.TextPrimary,
                            )
                        }
                    }

                    // --- Spec 013.1: export range (Auto / Custom bars) --------------
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable(enabled = !isExporting) { range = range.copy(auto = true) }
                            .testTag("export_range_auto"),
                    ) {
                        RadioButton(
                            selected = range.auto,
                            onClick = { range = range.copy(auto = true) },
                            enabled = !isExporting,
                        )
                        Text(
                            text = "Auto (audible clips)",
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextPrimary,
                        )
                    }
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable(enabled = !isExporting) {
                                range = range.copy(auto = false)
                            }
                            .testTag("export_range_custom"),
                    ) {
                        RadioButton(
                            selected = !range.auto,
                            onClick = { range = range.copy(auto = false) },
                            enabled = !isExporting,
                        )
                        Text(
                            text = "Custom range (bars)",
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextPrimary,
                        )
                    }
                    if (!range.auto) {
                        ExportRangeStepper(
                            label = "Start bar",
                            value = range.startBar,
                            canDecrease = range.startBar > 1,
                            canIncrease = range.startBar + 1 < range.endBar,
                            enabled = !isExporting,
                            onDecrease = { range = range.copy(startBar = range.startBar - 1) },
                            onIncrease = { range = range.copy(startBar = range.startBar + 1) },
                            testTag = "export_start_bar",
                        )
                        ExportRangeStepper(
                            label = "End bar",
                            value = range.endBar,
                            canDecrease = range.endBar - 1 > range.startBar,
                            canIncrease = true,
                            enabled = !isExporting,
                            onDecrease = { range = range.copy(endBar = range.endBar - 1) },
                            onIncrease = { range = range.copy(endBar = range.endBar + 1) },
                            testTag = "export_end_bar",
                        )
                        if (!range.isValid) {
                            Text(
                                text = "Start must be before end",
                                style = StudioText.MonoSmall,
                                color = StudioColors.Rec,
                            )
                        }
                    }
                    Text(
                        text = if (isExporting) {
                            "Rendering the offline mixdown…"
                        } else if (range.auto) {
                            "All recorded tracks, their Gain / Pan / Mute / Solo and the " +
                                "Master Gain are rendered to a stereo WAV in " +
                                "Downloads/MyAndroidDAW/."
                        } else {
                            "Bars ${range.startBar}–${range.endBar} are rendered with the " +
                                "reverb tail (max +3 s) to a stereo WAV in " +
                                "Downloads/MyAndroidDAW/."
                        },
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                        modifier = Modifier.padding(top = 8.dp),
                    )
                }
            }
        },
        confirmButton = {
            when {
                resultText != null && onExportM4 != null -> {
                    Row {
                        TextButton(
                            onClick = { onExport(format, range) },
                            modifier = Modifier.testTag("export_retry_m5"),
                        ) {
                            Text("Retry M5", style = StudioText.MonoSmall)
                        }
                        TextButton(
                            onClick = { onExportM4(format, range) },
                            modifier = Modifier.testTag("export_m4"),
                        ) {
                            Text("Export M4 mix", style = StudioText.MonoSmall)
                        }
                    }
                }
                resultText != null -> {
                    TextButton(
                        onClick = onDismiss,
                        modifier = Modifier.testTag("export_close"),
                    ) {
                        Text("Done", style = StudioText.MonoSmall)
                    }
                }
                isExporting -> {
                    TextButton(
                        onClick = {},
                        enabled = false,
                        modifier = Modifier.testTag("export_confirm"),
                    ) {
                        Text("Exporting…", style = StudioText.MonoSmall)
                    }
                }
                else -> {
                    TextButton(
                        onClick = { onExport(format, range) },
                        enabled = range.isValid,
                        modifier = Modifier.testTag("export_confirm"),
                    ) {
                        Text("Export", style = StudioText.MonoSmall)
                    }
                }
            }
        },
        dismissButton = if (!isExporting && (resultText == null || onExportM4 != null)) {
            {
                TextButton(onClick = onDismiss, modifier = Modifier.testTag("export_cancel")) {
                    Text("Cancel", style = StudioText.MonoSmall)
                }
            }
        } else {
            null
        },
    )
}

/**
 * Spec 013.1: one bar stepper of the custom export range (1-based bars).
 * The whole row carries [testTag] (`export_start_bar` / `export_end_bar`) so the
 * L4 tests can find it; the value text is the second child.
 */
@Composable
private fun ExportRangeStepper(
    label: String,
    value: Int,
    canDecrease: Boolean,
    canIncrease: Boolean,
    enabled: Boolean,
    onDecrease: () -> Unit,
    onIncrease: () -> Unit,
    testTag: String,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .fillMaxWidth()
            .testTag(testTag),
    ) {
        Text(
            text = label,
            style = StudioText.MonoSmall,
            color = StudioColors.TextPrimary,
            modifier = Modifier.weight(1f),
        )
        TextButton(onClick = onDecrease, enabled = enabled && canDecrease) {
            Text("-", style = StudioText.MonoSmall)
        }
        Text(
            text = "$value",
            style = StudioText.MonoSmall,
            color = StudioColors.TextPrimary,
            modifier = Modifier.padding(horizontal = 8.dp),
        )
        TextButton(onClick = onIncrease, enabled = enabled && canIncrease) {
            Text("+", style = StudioText.MonoSmall)
        }
    }
}
