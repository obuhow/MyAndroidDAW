package com.daw.ui.components

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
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
import androidx.compose.ui.unit.dp
import com.daw.ui.studio.TimeSignatureUi
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText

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

/** Export WAV dialog of the mixer master section. */
@Composable
fun ExportWavDialog(
    onDismiss: () -> Unit,
    onExport: (WavExportFormat) -> Unit,
    isExporting: Boolean = false,
    resultText: String? = null,
) {
    var format by remember { mutableStateOf(WavExportFormat.PCM24) }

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
                    Text(
                        text = if (isExporting) {
                            "Rendering the offline mixdown…"
                        } else {
                            "All recorded tracks, their Gain / Pan / Mute / Solo and the " +
                                "Master Gain are rendered to a stereo WAV in " +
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
                        onClick = { onExport(format) },
                        modifier = Modifier.testTag("export_confirm"),
                    ) {
                        Text("Export", style = StudioText.MonoSmall)
                    }
                }
            }
        },
        dismissButton = if (!isExporting && resultText == null) {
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
