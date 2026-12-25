package com.daw.ui.components

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Checkbox
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.daw.audio.CaptureProfile
import com.daw.audio.InputSource
import com.daw.ui.studio.EngineSnapshot
import com.daw.ui.studio.parseStreamTelemetry
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText

/**
 * Audio & USB Diagnostics sheet (docs/UI_DESIGN.md, section 6).
 *
 * The sheet keeps the complete M1 Test Harness: device selection, input preset probing,
 * the three live level indicators and the Oboe stream telemetry.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun DiagnosticsSheet(
    snapshot: EngineSnapshot,
    devices: List<String>,
    selectedDeviceIndex: Int,
    onSelectDevice: (Int) -> Unit,
    selectedProfile: CaptureProfile,
    onSelectProfile: (CaptureProfile) -> Unit,
    selectedSource: InputSource,
    onSelectSource: (InputSource) -> Unit,
    allowDuplicatedCapture: Boolean,
    onAllowDuplicatedCaptureChange: (Boolean) -> Unit,
    manualOffsetMs: Float,
    onManualOffsetChange: (Float) -> Unit,
    autoLatencyEnabled: Boolean = true,
    onAutoLatencyEnabledChange: (Boolean) -> Unit = {},
    autoLatencyAvailable: Boolean = false,
    autoLatencyOffsetFrames: Long = 0L,
    totalLatencyOffsetFrames: Long = 0L,
    sampleRate: Int = 48000,
    onDismiss: () -> Unit,
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    var showAdvancedProfiles by remember { mutableStateOf(false) }
    val inputTelemetry = remember(snapshot.streamDiagnostics) {
        parseStreamTelemetry(snapshot.streamDiagnostics)
    }
    val outputTelemetry = remember(snapshot.outputStreamDiagnostics) {
        parseStreamTelemetry(snapshot.outputStreamDiagnostics)
    }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = StudioColors.SurfaceElevated,
        contentColor = StudioColors.TextPrimary,
        modifier = Modifier.testTag("diagnostics_sheet"),
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .heightIn(max = 640.dp)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Text(
                text = "Audio & USB Diagnostics",
                style = MaterialTheme.typography.titleSmall,
                color = StudioColors.TextPrimary,
            )

            SectionTitle("Input device")
            RadioRow(
                items = devices,
                selectedIndex = selectedDeviceIndex,
                onSelected = onSelectDevice,
            )

            SectionTitle("Input preset")
            Text(
                text = "P6 · VoiceRecognition is the default and is recommended for HyperOS " +
                    "(ADR-004: it bypasses the Qualcomm PAL EC chain that duplicates mono " +
                    "into L/R).",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )
            CaptureProfile.inputPresets.forEach { profile ->
                RadioRow(
                    items = listOf(profile.label),
                    selectedIndex = if (profile == selectedProfile) 0 else -1,
                    onSelected = { onSelectProfile(profile) },
                    testTag = "input_preset_${profile.shortLabel}",
                )
            }
            TextButton(
                onClick = { showAdvancedProfiles = !showAdvancedProfiles },
                modifier = Modifier.testTag("input_preset_advanced_toggle"),
            ) {
                Text(
                    text = if (showAdvancedProfiles) {
                        "Hide advanced capture profiles (P0-P3)"
                    } else {
                        "Show advanced capture profiles (P0-P3)"
                    },
                    style = StudioText.MonoSmall,
                )
            }
            if (showAdvancedProfiles) {
                CaptureProfile.advancedProfiles.forEach { profile ->
                    RadioRow(
                        items = listOf(profile.label),
                        selectedIndex = if (profile == selectedProfile) 0 else -1,
                        onSelected = { onSelectProfile(profile) },
                        testTag = "input_preset_${profile.shortLabel}",
                    )
                }
            }

            SectionTitle("Recording source")
            RadioRow(
                items = InputSource.entries.map { it.label },
                selectedIndex = InputSource.entries.indexOf(selectedSource),
                onSelected = { onSelectSource(InputSource.entries[it]) },
            )

            SectionTitle("Live levels")
            LevelIndicator("Raw L (In 1)", snapshot.rawPeakLeft)
            LevelIndicator("Raw R (In 2)", snapshot.rawPeakRight)
            LevelIndicator("Routed", snapshot.routedPeak)

            SectionTitle("Spec 014 analysis")
            TelemetryRow("Spectrum blocks", snapshot.spectrumPublishedBlocks.toString())
            TelemetryRow("Spectra computed", snapshot.spectrumComputedBlocks.toString())
            TelemetryRow("Reduction updates", snapshot.reductionUpdateBlocks.toString())
            TelemetryRow("Spectrum drops", snapshot.spectrumDroppedBlocks.toString())

            SectionTitle("Playback output")
            Text(
                text = snapshot.outputStreamDiagnostics,
                style = StudioText.MonoSmall,
                color = if (snapshot.outputStreamError) StudioColors.Rec else StudioColors.TextMuted,
            )
            TelemetryRow("Device ID", outputTelemetry["Device ID"] ?: "n/a")
            TelemetryRow("ChannelCount", outputTelemetry["Channels"] ?: "n/a")
            TelemetryRow("SampleRate", outputTelemetry["SampleRate"] ?: "n/a")
            TelemetryRow("FramesPerBurst", outputTelemetry["FramesPerBurst"] ?: "n/a")
            TelemetryRow("Format", outputTelemetry["Format"] ?: "n/a")

            SectionTitle("Recording input")
            TelemetryRow("API", inputTelemetry["API"] ?: "n/a")
            TelemetryRow("ChannelCount", inputTelemetry["Channels"] ?: "n/a")
            TelemetryRow("SampleRate", inputTelemetry["SampleRate"] ?: "n/a")
            TelemetryRow("FramesPerBurst", inputTelemetry["FramesPerBurst"] ?: "n/a")
            TelemetryRow("SharingMode", inputTelemetry["SharingMode"] ?: "n/a")
            TelemetryRow("Estimated Latency", "%.2f ms".format(snapshot.latencyMs))
            TelemetryRow("Capture queue overruns", snapshot.captureOverruns.toString())
            TelemetryRow("Output device XRuns", snapshot.outputXRuns.takeIf { it >= 0 }?.toString() ?: "n/a")
            TelemetryRow("InputPreset", inputTelemetry["InputPreset"] ?: "n/a")
            TelemetryRow("ChannelMask", inputTelemetry["ChannelMask"] ?: "n/a")
            TelemetryRow("PerformanceMode", inputTelemetry["PerformanceMode"] ?: "n/a")

            if (!snapshot.hasOpenStream) {
                Text(
                    text = "No input stream is open. Open the stream with Record to collect " +
                        "the telemetry above.",
                    style = StudioText.MonoSmall,
                    color = StudioColors.Rec,
                )
            }
            if (snapshot.outputStreamError) {
                Text(
                    text = "Playback output is unavailable. Select/reconnect an output device and press Play again.",
                    style = StudioText.MonoSmall,
                    color = StudioColors.Rec,
                )
            }
            if (snapshot.channelDuplicationDetected) {
                Text(
                    text = if (allowDuplicatedCapture) {
                        "WARNING: the HAL duplicates mono into L/R. The diagnostic override " +
                            "is ON: the take is saved but it is not channel isolated."
                    } else {
                        "WARNING: the HAL duplicates mono into L/R. Recording is blocked and " +
                            "the invalid take is discarded."
                    },
                    style = StudioText.MonoSmall,
                    color = StudioColors.Rec,
                )
            }

            SectionTitle("Capture diagnostics")
            Row(verticalAlignment = Alignment.CenterVertically) {
                Checkbox(
                    checked = allowDuplicatedCapture,
                    onCheckedChange = onAllowDuplicatedCaptureChange,
                    enabled = !snapshot.recordingActive,
                )
                Text(
                    text = "Record anyway (diagnostic): save duplicated L/R take",
                    style = StudioText.MonoSmall,
                    modifier = Modifier.weight(1f),
                )
            }
            Text(
                text = "L/R independence ${"%.2f".format(snapshot.channelDifference)}",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )
            SectionTitle("Latency compensation")
            Row(verticalAlignment = Alignment.CenterVertically) {
                Checkbox(
                    checked = autoLatencyEnabled,
                    onCheckedChange = onAutoLatencyEnabledChange,
                    enabled = !snapshot.recordingActive,
                    modifier = Modifier.testTag("diagnostics_auto_latency"),
                )
                Text(
                    text = "Auto round-trip compensation" +
                        if (autoLatencyAvailable) {
                            " (${autoLatencyOffsetFrames} fr / %.2f ms)".format(
                                autoLatencyOffsetFrames * 1000.0 / sampleRate.coerceAtLeast(1),
                            )
                        } else {
                            " (unavailable)"
                        },
                    style = StudioText.MonoSmall,
                    modifier = Modifier.weight(1f),
                )
            }
            Text(
                text = "Total offset ${totalLatencyOffsetFrames} fr",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )
            Text(
                text = "Manual latency offset ${"%.1f".format(manualOffsetMs)} ms",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )
            Slider(
                value = manualOffsetMs,
                onValueChange = onManualOffsetChange,
                valueRange = -50f..100f,
                modifier = Modifier.testTag("diagnostics_latency_offset"),
            )
            Text(
                text = "-50 ms · 0 ms · +100 ms",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )

            HorizontalDivider(color = StudioColors.Border)
            SelectionContainer {
                Text(
                    text = snapshot.streamDiagnostics,
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                )
            }
            if (snapshot.recordingError.isNotBlank()) {
                SelectionContainer {
                    Text(
                        text = snapshot.recordingError,
                        style = StudioText.MonoSmall,
                        color = StudioColors.Rec,
                    )
                }
            }
            Spacer(Modifier.height(12.dp))
        }
    }
}

@Composable
private fun SectionTitle(title: String) {
    Text(
        text = title,
        style = StudioText.Mono,
        color = StudioColors.TextPrimary,
        modifier = Modifier.padding(top = 8.dp),
    )
}

@Composable
private fun RadioRow(
    items: List<String>,
    selectedIndex: Int,
    onSelected: (Int) -> Unit,
    testTag: String? = null,
) {
    items.forEachIndexed { index, label ->
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier
                .fillMaxWidth()
                .then(
                    if (testTag != null && index == 0) Modifier.testTag(testTag) else Modifier,
                )
                .clickable { onSelected(index) },
        ) {
            RadioButton(selected = selectedIndex == index, onClick = { onSelected(index) })
            Text(text = label, style = StudioText.MonoSmall, color = StudioColors.TextPrimary)
        }
    }
}

@Composable
private fun LevelIndicator(label: String, level: Float) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        modifier = Modifier.fillMaxWidth(),
    ) {
        Text(
            text = label,
            style = StudioText.MonoSmall,
            color = StudioColors.TextMuted,
            modifier = Modifier.width(110.dp),
        )
        StudioLevelMeter(
            level = level,
            modifier = Modifier
                .weight(1f)
                .height(10.dp),
        )
        Text(
            text = "%.3f".format(level),
            style = StudioText.MonoSmall,
            color = StudioColors.TextPrimary,
        )
    }
}

@Composable
private fun TelemetryRow(label: String, value: String) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Text(
            text = label,
            style = StudioText.MonoSmall,
            color = StudioColors.TextMuted,
            modifier = Modifier.width(150.dp),
        )
        Text(
            text = value,
            style = StudioText.MonoSmall,
            color = StudioColors.TextPrimary,
        )
    }
}
