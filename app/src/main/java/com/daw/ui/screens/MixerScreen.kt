package com.daw.ui.screens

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
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.daw.ui.components.StudioHorizontalFader
import com.daw.ui.components.StudioInputMenu
import com.daw.ui.components.StudioLevelMeter
import com.daw.ui.components.StudioStateButton
import com.daw.ui.components.StudioToolButton
import com.daw.ui.components.StudioVerticalFader
import com.daw.ui.studio.TrackInput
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
 */
@Composable
fun MixerScreen(
    tracks: List<TrackUi>,
    masterPeakLeft: Float,
    masterPeakRight: Float,
    masterGainDb: Float,
    onMasterGainChange: (Float) -> Unit,
    onExportWav: () -> Unit,
    onMixEditStart: () -> Unit = {},
    onMixEditEnd: () -> Unit = {},
    onTrackInputChange: (Int, TrackInput) -> Unit,
    onToggleArm: (Int) -> Unit,
    onToggleMute: (Int) -> Unit,
    onToggleSolo: (Int) -> Unit,
    onTrackGainChange: (Int, Float) -> Unit,
    onTrackPanChange: (Int, Float) -> Unit,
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
                    onToggleArm = { onToggleArm(track.id) },
                    onToggleMute = { onToggleMute(track.id) },
                    onToggleSolo = { onToggleSolo(track.id) },
                    onGainChange = { onTrackGainChange(track.id, it) },
                    onPanChange = { onTrackPanChange(track.id, it) },
                    onMixEditStart = onMixEditStart,
                    onMixEditEnd = onMixEditEnd,
                )
            }
        }

        MasterSection(
            peakLeft = masterPeakLeft,
            peakRight = masterPeakRight,
            gainDb = masterGainDb,
            onGainChange = onMasterGainChange,
            onExportWav = onExportWav,
            onMixEditStart = onMixEditStart,
            onMixEditEnd = onMixEditEnd,
        )
    }
}

@Composable
private fun ChannelStrip(
    track: TrackUi,
    onInputChange: (TrackInput) -> Unit,
    onToggleArm: () -> Unit,
    onToggleMute: () -> Unit,
    onToggleSolo: () -> Unit,
    onGainChange: (Float) -> Unit,
    onPanChange: (Float) -> Unit,
    onMixEditStart: () -> Unit,
    onMixEditEnd: () -> Unit,
) {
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
            Text(
                text = "Pan ${"%.2f".format(track.pan)}",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )
            StudioHorizontalFader(
                position = ((track.pan + 1f) / 2f).coerceIn(0f, 1f),
                onPositionChange = { onPanChange(it * 2f - 1f) },
                onReset = { onPanChange(0f) },
                modifier = Modifier
                    .fillMaxWidth()
                    .height(24.dp),
                testTag = "mixer_pan_${track.id}",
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
                    onReset = { onGainChange(0f) },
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
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }
}

@Composable
private fun MasterSection(
    peakLeft: Float,
    peakRight: Float,
    gainDb: Float,
    onGainChange: (Float) -> Unit,
    onExportWav: () -> Unit,
    onMixEditStart: () -> Unit,
    onMixEditEnd: () -> Unit,
) {
    Surface(
        color = StudioColors.Surface,
        modifier = Modifier
            .width(180.dp)
            .fillMaxHeight(),
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Text(
                text = "MASTER",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
            Row(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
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
                StudioVerticalFader(
                    position = dbToFaderPosition(gainDb),
                    onPositionChange = { onGainChange(faderPositionToDb(it)) },
                    onReset = { onGainChange(0f) },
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
            )
            StudioToolButton(
                label = "Export WAV",
                testTag = "export_wav",
                onClick = onExportWav,
            )
        }
    }
}
