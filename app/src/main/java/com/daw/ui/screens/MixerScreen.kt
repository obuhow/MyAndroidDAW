package com.daw.ui.screens

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.daw.ui.components.NumericInputDialog
import com.daw.ui.components.StudioHorizontalFader
import com.daw.ui.components.StudioInputMenu
import com.daw.ui.components.StudioLevelMeter
import com.daw.ui.components.StudioStateButton
import com.daw.ui.components.StudioToolButton
import com.daw.ui.components.StudioVerticalFader
import com.daw.ui.studio.ChannelEqUi
import com.daw.ui.studio.M5KeysRole
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackRole
import com.daw.ui.studio.TrackUi
import com.daw.ui.studio.dbToFaderPosition
import com.daw.ui.studio.faderPositionToDb
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText

private const val StripWidthDp = 112

/**
 * Mixer screen (docs/UI_DESIGN.md, section 5): horizontally scrollable channel strips and
 * the pinned master section on the right.
 *
 * [onMixEditStart] and [onMixEditEnd] bracket a continuous fader or pan drag, so the
 * undo history records one step per gesture instead of one step per pixel.
 *
 * Spec 008 adds the compact `EQ` button of every strip (opens the ChannelEqSheet), the
 * `Lim` button of the master section (opens the MasterLimiterDialog) and the vertical
 * gain-reduction (`GR`) scale next to the stereo peak meter.
 */
@Composable
fun MixerScreen(
    tracks: List<TrackUi>,
    masterPeakLeft: Float,
    masterPeakRight: Float,
    masterGainReductionDb: Float,
    masterGainDb: Float,
    limiterEnabled: Boolean,
    reverbEnabled: Boolean,
    onMasterGainChange: (Float) -> Unit,
    onExportWav: () -> Unit,
    onOpenTrackEq: (Int) -> Unit,
    onOpenMasterLimiter: () -> Unit,
    onOpenMasterReverb: () -> Unit,
    onOpenStyle: () -> Unit = {},
    onMixEditStart: () -> Unit = {},
    onMixEditEnd: () -> Unit = {},
    onTrackInputChange: (Int, TrackInput) -> Unit,
    onTrackRoleChange: (Int, TrackRole) -> Unit = { _, _ -> },
    onTrackM5KeysRoleChange: (Int, M5KeysRole) -> Unit = { _, _ -> },
    onToggleArm: (Int) -> Unit,
    onToggleMute: (Int) -> Unit,
    onToggleSolo: (Int) -> Unit,
    onTrackGainChange: (Int, Float) -> Unit,
    onTrackPanChange: (Int, Float) -> Unit,
    onTrackReverbSendChange: (Int, Float) -> Unit,
    stylePresetApplied: Boolean = false,
    activeStylePresetName: String? = null,
    modifier: Modifier = Modifier,
) {
    val scrollState = rememberScrollState()
    Row(modifier = modifier.fillMaxSize()) {
        Row(
            modifier = Modifier
                .weight(1f)
                .fillMaxHeight()
                .horizontalScroll(scrollState),
        ) {
            tracks.forEach { track ->
                ChannelStrip(
                    track = track,
                    onInputChange = { onTrackInputChange(track.id, it) },
                    onRoleChange = { onTrackRoleChange(track.id, it) },
                    onM5KeysRoleChange = { onTrackM5KeysRoleChange(track.id, it) },
                    onToggleArm = { onToggleArm(track.id) },
                    onToggleMute = { onToggleMute(track.id) },
                    onToggleSolo = { onToggleSolo(track.id) },
                    onGainChange = { onTrackGainChange(track.id, it) },
                    onPanChange = { onTrackPanChange(track.id, it) },
                    onOpenEq = { onOpenTrackEq(track.id) },
                    onReverbSendChange = { onTrackReverbSendChange(track.id, it) },
                    onMixEditStart = onMixEditStart,
                    onMixEditEnd = onMixEditEnd,
                    stylePresetApplied = stylePresetApplied,
                )
            }
        }

        MasterSection(
            peakLeft = masterPeakLeft,
            peakRight = masterPeakRight,
            gainReductionDb = masterGainReductionDb,
            gainDb = masterGainDb,
            limiterEnabled = limiterEnabled,
            reverbEnabled = reverbEnabled,
            activeStylePresetName = activeStylePresetName,
            onGainChange = onMasterGainChange,
            onExportWav = onExportWav,
            onOpenLimiter = onOpenMasterLimiter,
            onOpenReverb = onOpenMasterReverb,
            onOpenStyle = onOpenStyle,
            onMixEditStart = onMixEditStart,
            onMixEditEnd = onMixEditEnd,
        )
    }
}

@Composable
private fun ChannelStrip(
    track: TrackUi,
    onInputChange: (TrackInput) -> Unit,
    onRoleChange: (TrackRole) -> Unit,
    onM5KeysRoleChange: (M5KeysRole) -> Unit,
    onToggleArm: () -> Unit,
    onToggleMute: () -> Unit,
    onToggleSolo: () -> Unit,
    onGainChange: (Float) -> Unit,
    onPanChange: (Float) -> Unit,
    onOpenEq: () -> Unit,
    onReverbSendChange: (Float) -> Unit,
    onMixEditStart: () -> Unit,
    onMixEditEnd: () -> Unit,
    stylePresetApplied: Boolean = false,
) {
    var numericDialog by remember { mutableStateOf<NumericDialogState?>(null) }

    Surface(
        color = StudioColors.Surface,
        modifier = Modifier
            .width(StripWidthDp.dp)
            .fillMaxHeight(),
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(8.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Text(
                text = track.name,
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
            StudioInputMenu(
                selected = track.input,
                onSelected = onInputChange,
                testTag = "mixer_input_${track.id}",
            )
            // Spec 014: role selector (dropdown, two clicks).
            var roleMenuExpanded by remember { mutableStateOf(false) }
            Box {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(22.dp)
                        .background(StudioColors.SurfaceElevated, RoundedCornerShape(4.dp))
                        .border(1.dp, StudioColors.Border, RoundedCornerShape(4.dp))
                        .testTag("track_role_${track.id}")
                        .clickable { roleMenuExpanded = true },
                    contentAlignment = Alignment.Center,
                ) {
                    Text(text = track.role.label, style = StudioText.MonoSmall, color = StudioColors.TextMuted)
                }
                DropdownMenu(
                    expanded = roleMenuExpanded,
                    onDismissRequest = { roleMenuExpanded = false },
                ) {
                    TrackRole.entries.forEach { role ->
                        DropdownMenuItem(
                            text = { Text(role.label, style = StudioText.MonoSmall) },
                            onClick = {
                                onRoleChange(role)
                                roleMenuExpanded = false
                            },
                            modifier = Modifier.testTag("track_role_option_${role.name.lowercase()}"),
                        )
                    }
                }
            }
            if (track.role == TrackRole.KEYS) {
                var keysRoleMenuExpanded by remember { mutableStateOf(false) }
                Box {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(22.dp)
                            .background(StudioColors.SurfaceElevated, RoundedCornerShape(4.dp))
                            .border(1.dp, StudioColors.Border, RoundedCornerShape(4.dp))
                            .testTag("track_m5_keys_role_${track.id}")
                            .clickable { keysRoleMenuExpanded = true },
                        contentAlignment = Alignment.Center,
                    ) {
                        Text(
                            text = "M5 ${track.m5KeysRole.label}",
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextMuted,
                        )
                    }
                    DropdownMenu(
                        expanded = keysRoleMenuExpanded,
                        onDismissRequest = { keysRoleMenuExpanded = false },
                    ) {
                        M5KeysRole.entries.forEach { role ->
                            DropdownMenuItem(
                                text = { Text(role.label, style = StudioText.MonoSmall) },
                                onClick = {
                                    onM5KeysRoleChange(role)
                                    keysRoleMenuExpanded = false
                                },
                                modifier = Modifier.testTag(
                                    "track_m5_keys_role_option_${role.name.lowercase()}",
                                ),
                            )
                        }
                    }
                }
            }
            Text(
                text = "Pan ${"%.2f".format(track.pan)}",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
                modifier = Modifier
                    .testTag("mixer_pan_value_${track.id}")
                    .clickable {
                        numericDialog = NumericDialogState(
                            title = "Pan",
                            initial = track.pan,
                            min = -1f,
                            max = 1f,
                            decimals = 2,
                            onCommit = { v ->
                                onMixEditStart()
                                onPanChange(v)
                                onMixEditEnd()
                            },
                        )
                    },
            )
            StudioHorizontalFader(
                position = ((track.pan + 1f) / 2f).coerceIn(0f, 1f),
                onPositionChange = { onPanChange(it * 2f - 1f) },
                onReset = {
                    onMixEditStart()
                    onPanChange(0f)
                    onMixEditEnd()
                },
                modifier = Modifier
                    .fillMaxWidth()
                    .height(24.dp),
                testTag = "mixer_pan_${track.id}",
                onDragStart = onMixEditStart,
                onDragEnd = onMixEditEnd,
            )
            // Spec 008: compact EQ button above Arm / M / S; highlighted while the
            // channel EQ is enabled so processed tracks are recognisable at a glance.
            EqStripButton(eq = track.eq, testTag = "track_eq_${track.id}", onClick = onOpenEq)
            if (stylePresetApplied && (track.role == TrackRole.VOCAL || track.role == TrackRole.KEYS)) {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(4.dp)
                        .background(StudioColors.Selection, RoundedCornerShape(2.dp))
                        .testTag("smart_processing_${track.id}"),
                )
            }
            // Spec 009: post-fader reverb send, 0-100 %, double-tap resets to 0.
            Text(
                text = "Rev ${"%.0f".format(track.reverbSend * 100f)}%",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
                modifier = Modifier
                    .testTag("mixer_rev_value_${track.id}")
                    .clickable {
                        numericDialog = NumericDialogState(
                            title = "Reverb Send",
                            initial = track.reverbSend,
                            min = 0f,
                            max = 1f,
                            decimals = 2,
                            onCommit = { v ->
                                onMixEditStart()
                                onReverbSendChange(v)
                                onMixEditEnd()
                            },
                        )
                    },
            )
            StudioHorizontalFader(
                position = track.reverbSend.coerceIn(0f, 1f),
                onPositionChange = onReverbSendChange,
                onReset = {
                    onMixEditStart()
                    onReverbSendChange(0f)
                    onMixEditEnd()
                },
                modifier = Modifier
                    .fillMaxWidth()
                    .height(24.dp),
                testTag = "track_reverb_send_${track.id}",
                onDragStart = onMixEditStart,
                onDragEnd = onMixEditEnd,
            )
            Row(
                horizontalArrangement = Arrangement.spacedBy(4.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                StudioStateButton(
                    label = "●",
                    testTag = "mixer_arm_${track.id}",
                    active = track.armed,
                    accent = StudioColors.Rec,
                    onClick = onToggleArm,
                )
                StudioStateButton(
                    label = "M",
                    testTag = "mixer_mute_${track.id}",
                    active = track.muted,
                    accent = StudioColors.Mute,
                    onClick = onToggleMute,
                )
                StudioStateButton(
                    label = "S",
                    testTag = "mixer_solo_${track.id}",
                    active = track.solo,
                    accent = StudioColors.Solo,
                    onClick = onToggleSolo,
                )
            }
            Row(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                StudioVerticalFader(
                    position = dbToFaderPosition(track.gainDb),
                    onPositionChange = { onGainChange(faderPositionToDb(it)) },
                    onReset = {
                        onMixEditStart()
                        onGainChange(0f)
                        onMixEditEnd()
                    },
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxHeight(),
                    testTag = "mixer_fader_${track.id}",
                    onDragStart = onMixEditStart,
                    onDragEnd = onMixEditEnd,
                )
                StudioLevelMeter(
                    level = track.level,
                    horizontal = false,
                    modifier = Modifier
                        .width(10.dp)
                        .fillMaxHeight(),
                )
            }
            Text(
                text = "%.1f dB".format(track.gainDb),
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
                modifier = Modifier
                    .fillMaxWidth()
                    .testTag("mixer_gain_value_${track.id}")
                    .clickable {
                        numericDialog = NumericDialogState(
                            title = "Gain",
                            initial = track.gainDb,
                            min = -60f,
                            max = 12f,
                            decimals = 1,
                            onCommit = { v ->
                                onMixEditStart()
                                onGainChange(v)
                                onMixEditEnd()
                            },
                        )
                    },
            )
        }
    }

    numericDialog?.let { spec ->
        NumericInputDialog(
            title = spec.title,
            initialValue = spec.initial,
            minValue = spec.min,
            maxValue = spec.max,
            decimals = spec.decimals,
            onCommit = { v ->
                spec.onCommit(v)
                numericDialog = null
            },
            onDismiss = { numericDialog = null },
        )
    }
}

/**
 * Compact EQ button of a channel strip (Spec 008): inactive — surface `#252830` with text
 * `#8E94A0`; enabled — accent frame and text `#8AB4F8`.
 */
@Composable
private fun EqStripButton(eq: ChannelEqUi, testTag: String, onClick: () -> Unit) {
    val accentColor = if (eq.enabled) StudioColors.Selection else StudioColors.Border
    val textColor = if (eq.enabled) StudioColors.Selection else StudioColors.TextMuted
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .height(22.dp)
            .background(StudioColors.SurfaceElevated, RoundedCornerShape(4.dp))
            .border(1.dp, accentColor, RoundedCornerShape(4.dp))
            .testTag(testTag)
            .clickable(onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(text = "EQ", style = StudioText.MonoSmall, color = textColor)
    }
}

@Composable
private fun MasterSection(
    peakLeft: Float,
    peakRight: Float,
    gainReductionDb: Float,
    gainDb: Float,
    limiterEnabled: Boolean,
    reverbEnabled: Boolean,
    activeStylePresetName: String? = null,
    onGainChange: (Float) -> Unit,
    onExportWav: () -> Unit,
    onOpenLimiter: () -> Unit,
    onOpenReverb: () -> Unit,
    onOpenStyle: () -> Unit,
    onMixEditStart: () -> Unit,
    onMixEditEnd: () -> Unit,
) {
    var numericDialog by remember { mutableStateOf<NumericDialogState?>(null) }
    Surface(
        color = StudioColors.Surface,
        modifier = Modifier
            .width(200.dp)
            .fillMaxHeight(),
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    text = "MASTER",
                    style = StudioText.Mono,
                    color = StudioColors.TextPrimary,
                )
                // Spec 008: Lim opens the master limiter dialog; highlighted while the
                // limiter is enabled.
                Box(
                    modifier = Modifier
                        .background(StudioColors.SurfaceElevated, RoundedCornerShape(4.dp))
                        .border(
                            1.dp,
                            if (limiterEnabled) StudioColors.Selection else StudioColors.Border,
                            RoundedCornerShape(4.dp),
                        )
                        .testTag("master_limiter_button")
                        .clickable(onClick = onOpenLimiter)
                        .padding(horizontal = 8.dp, vertical = 3.dp),
                ) {
                    Text(
                        text = "Lim",
                        style = StudioText.MonoSmall,
                        color = if (limiterEnabled) StudioColors.Selection else StudioColors.TextMuted,
                    )
                }
                // Spec 009: Rev opens the master reverb dialog; highlighted while the
                // reverb is enabled.
                Box(
                    modifier = Modifier
                        .background(StudioColors.SurfaceElevated, RoundedCornerShape(4.dp))
                        .border(
                            1.dp,
                            if (reverbEnabled) StudioColors.Selection else StudioColors.Border,
                            RoundedCornerShape(4.dp),
                        )
                        .testTag("master_reverb_button")
                        .clickable(onClick = onOpenReverb)
                        .padding(horizontal = 8.dp, vertical = 3.dp),
                ) {
                    Text(
                        text = "Rev",
                        style = StudioText.MonoSmall,
                        color = if (reverbEnabled) StudioColors.Selection else StudioColors.TextMuted,
                    )
                }
            }
            Box(
                modifier = Modifier
                    .background(StudioColors.SurfaceElevated, RoundedCornerShape(4.dp))
                    .border(1.dp, StudioColors.Border, RoundedCornerShape(4.dp))
                    .testTag("master_style_button")
                    .clickable(onClick = onOpenStyle)
                    .padding(horizontal = 8.dp, vertical = 3.dp),
            ) {
                Text(
                    text = if (activeStylePresetName != null) "Стиль: $activeStylePresetName" else "Стиль: нет",
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                )
            }
            Row(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                Column(
                    modifier = Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Text("L", style = StudioText.MonoSmall, color = StudioColors.TextMuted)
                    StudioLevelMeter(
                        level = peakLeft,
                        horizontal = false,
                        modifier = Modifier
                            .fillMaxWidth()
                            .weight(1f),
                    )
                }
                Column(
                    modifier = Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Text("R", style = StudioText.MonoSmall, color = StudioColors.TextMuted)
                    StudioLevelMeter(
                        level = peakRight,
                        horizontal = false,
                        modifier = Modifier
                            .fillMaxWidth()
                            .weight(1f),
                    )
                }
                // Spec 008: narrow gain-reduction scale next to the stereo peak meter,
                // amber (#FF9F0A), visually separated from Rec (#FF453A) and Solo.
                Column(
                    modifier = Modifier.width(18.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Text("GR", style = StudioText.MonoSmall, color = StudioColors.TextMuted)
                    GainReductionMeter(
                        gainReductionDb = gainReductionDb,
                        modifier = Modifier
                            .fillMaxWidth()
                            .weight(1f),
                    )
                }
                StudioVerticalFader(
                    position = dbToFaderPosition(gainDb),
                    onPositionChange = { onGainChange(faderPositionToDb(it)) },
                    onReset = {
                        onMixEditStart()
                        onGainChange(0f)
                        onMixEditEnd()
                    },
                    modifier = Modifier
                        .width(28.dp)
                        .fillMaxHeight(),
                    testTag = "master_fader",
                    onDragStart = onMixEditStart,
                    onDragEnd = onMixEditEnd,
                )
            }
            Text(
                text = "%.1f dB".format(gainDb),
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
                modifier = Modifier
                    .testTag("master_gain_value")
                    .clickable {
                        numericDialog = NumericDialogState(
                            title = "Master Gain",
                            initial = gainDb,
                            min = -60f,
                            max = 12f,
                            decimals = 1,
                            onCommit = { v ->
                                onMixEditStart()
                                onGainChange(v)
                                onMixEditEnd()
                            },
                        )
                    },
            )
            StudioToolButton(
                label = "Export WAV",
                testTag = "export_wav",
                onClick = onExportWav,
            )
        }
    }

    numericDialog?.let { spec ->
        NumericInputDialog(
            title = spec.title,
            initialValue = spec.initial,
            minValue = spec.min,
            maxValue = spec.max,
            decimals = spec.decimals,
            onCommit = { v ->
                spec.onCommit(v)
                numericDialog = null
            },
            onDismiss = { numericDialog = null },
        )
    }
}

/**
 * Vertical gain-reduction scale (Spec 008): fills top-down from 0 dB to -12 dB in amber
 * `#FF9F0A` with a monospace readout of the current value (e.g. `-2.4 dB`).
 */
@Composable
private fun GainReductionMeter(gainReductionDb: Float, modifier: Modifier = Modifier) {
    Column(modifier = modifier, verticalArrangement = Arrangement.spacedBy(2.dp)) {
        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .background(StudioColors.Canvas, RoundedCornerShape(2.dp)),
        ) {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val segments = 12
                val reduction = (-gainReductionDb).coerceIn(0f, 12f)
                val filled = (reduction / 12f * segments).toInt().coerceIn(0, segments)
                val segmentExtent = size.height / segments
                for (index in 0 until segments) {
                    if (index >= filled) break
                    drawRect(
                        color = StudioColors.StatusWarning,
                        topLeft = Offset(0f, index * segmentExtent),
                        size = Size(size.width, segmentExtent * 0.7f),
                    )
                }
            }
        }
        Text(
            text = "%.1f dB".format(gainReductionDb),
            style = StudioText.MonoSmall,
            color = StudioColors.StatusWarning,
            modifier = Modifier.testTag("master_gr_value"),
        )
    }
}

private data class NumericDialogState(
    val title: String,
    val initial: Float,
    val min: Float,
    val max: Float,
    val decimals: Int,
    val onCommit: (Float) -> Unit,
)
