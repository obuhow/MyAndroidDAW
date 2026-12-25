package com.daw.ui.components

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.daw.ui.studio.BarBeatTickUi
import com.daw.ui.studio.StudioTab
import com.daw.ui.studio.UsbStatusUi
import com.daw.ui.studio.compactDeviceName
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText

/**
 * Top Transport Bar (docs/UI_DESIGN.md, section 3): one 64 dp bar for both studio screens.
 *
 * Left: USB status pill. Centre: transport, Bar.Beat.Tick counter, BPM and metronome.
 * Right: the project manager and the Timeline / Mixer segment switch.
 *
 * The transport buttons are deliberately large (52 x 44 dp, 20 sp glyph, 10 dp of free
 * space between them): they are the controls that are used with a finger on a tablet.
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun TopTransportBar(
    usbStatus: UsbStatusUi,
    transportActive: Boolean,
    recordingActive: Boolean,
    recordEnabled: Boolean,
    bpm: Double,
    metronomeEnabled: Boolean,
    position: BarBeatTickUi,
    selectedTab: StudioTab,
    onRewind: () -> Unit,
    onPlay: () -> Unit,
    onStop: () -> Unit,
    onRecord: () -> Unit,
    onBpmClick: () -> Unit,
    /** Long press opens the direct numeric BPM input, keeping the tap for Tempo. */
    onBpmLongClick: () -> Unit,
    onPositionClick: () -> Unit,
    onMetronomeToggle: (Boolean) -> Unit,
    onTabSelected: (StudioTab) -> Unit,
    onUsbStatusClick: () -> Unit,
    onProjectsClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Surface(
        color = StudioColors.Surface,
        modifier = modifier
            .fillMaxWidth()
            .height(64.dp),
    ) {
        Row(
            modifier = Modifier
                .fillMaxSize()
                .padding(horizontal = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            UsbStatusPill(
                status = usbStatus,
                onClick = onUsbStatusClick,
            )

            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                StudioTransportButton(
                    label = "⏮",
                    testTag = "transport_rewind",
                    onClick = onRewind,
                )
                StudioTransportButton(
                    label = "▶",
                    testTag = "transport_play",
                    onClick = onPlay,
                    active = transportActive && !recordingActive,
                )
                StudioTransportButton(
                    // Neutral stop: the red accent is reserved for Rec (docs/UI_DESIGN.md, 2.4).
                    label = "■",
                    testTag = "transport_stop",
                    onClick = onStop,
                )
                StudioTransportButton(
                    label = "●",
                    testTag = "transport_record",
                    onClick = onRecord,
                    active = recordingActive,
                    enabled = recordEnabled,
                    accent = StudioColors.Rec,
                )
                // Spec 006: the mono Bar.Beat.Tick counter is a pill button in the style
                // of the BPM button - it opens the manual JumpToPositionDialog.
                Surface(
                    color = StudioColors.SurfaceElevated,
                    shape = RoundedCornerShape(8.dp),
                    modifier = Modifier
                        .height(44.dp)
                        .testTag("transport_position")
                        .clickable(onClick = onPositionClick),
                ) {
                    Box(
                        modifier = Modifier.padding(horizontal = 10.dp),
                        contentAlignment = Alignment.Center,
                    ) {
                        Text(
                            text = position.format(),
                            style = StudioText.Mono,
                            color = StudioColors.TextPrimary,
                        )
                    }
                }
                Surface(
                    color = if (metronomeEnabled) StudioColors.TextPrimary else StudioColors.SurfaceElevated,
                    shape = RoundedCornerShape(8.dp),
                    modifier = Modifier
                        .height(44.dp)
                        .testTag("transport_metronome")
                        .clickable { onMetronomeToggle(!metronomeEnabled) },
                ) {
                    Box(
                        modifier = Modifier.padding(horizontal = 12.dp),
                        contentAlignment = Alignment.Center,
                    ) {
                        Text(
                            text = "▲",
                            style = StudioText.Mono,
                            color = if (metronomeEnabled) StudioColors.Canvas else StudioColors.TextMuted,
                        )
                    }
                }
                Surface(
                    color = StudioColors.SurfaceElevated,
                    shape = RoundedCornerShape(8.dp),
                    modifier = Modifier
                        .height(44.dp)
                        .testTag("transport_bpm")
                        .combinedClickable(
                            onClick = onBpmClick,
                            onLongClick = onBpmLongClick,
                        ),
                ) {
                    Box(
                        modifier = Modifier.padding(horizontal = 12.dp),
                        contentAlignment = Alignment.Center,
                    ) {
                        Text(
                            text = "%.1f".format(bpm),
                            style = StudioText.Mono,
                            color = StudioColors.TextPrimary,
                        )
                    }
                }
            }

            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                StudioToolButton(
                    label = "Projects",
                    testTag = "projects_button",
                    onClick = onProjectsClick,
                    modifier = Modifier.height(44.dp),
                )
                StudioSegmentedSwitch(
                    options = StudioTab.entries.map { it.label },
                    testTags = listOf("tab_timeline", "tab_mixer"),
                    selectedIndex = StudioTab.entries.indexOf(selectedTab),
                    onSelect = { index -> onTabSelected(StudioTab.entries[index]) },
                )
            }
        }
    }
}

/**
 * Clickable USB status pill (docs/UI_DESIGN.md, section 3.1).
 *
 * The pill has to read as a button at a glance: elevated surface, hairline border,
 * rounded shape, a coloured status dot, the shortened device name, the stream format
 * and a drop marker that announces the diagnostics sheet behind the tap.
 */
@Composable
private fun UsbStatusPill(
    status: UsbStatusUi,
    onClick: () -> Unit,
) {
    val statusColor = if (status.error || (!status.connected && !status.live)) {
        StudioColors.StatusWarning
    } else if (status.live) {
        StudioColors.StatusConnected
    } else {
        StudioColors.TextMuted
    }
    Surface(
        color = StudioColors.SurfaceElevated,
        shape = RoundedCornerShape(999.dp),
        border = BorderStroke(1.dp, StudioColors.BarLine),
        modifier = Modifier
            .testTag("usb_status_pill")
            .clickable(onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 7.dp),
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Box(
                modifier = Modifier
                    .size(8.dp)
                    .background(
                        color = statusColor,
                        shape = CircleShape,
                    ),
            )
            Text(
                text = compactDeviceName(status.deviceName),
                style = StudioText.MonoSmall,
                color = StudioColors.TextPrimary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.widthIn(max = 140.dp),
            )
            Text(
                text = if (status.error || (!status.connected && !status.live)) {
                    "output unavailable"
                } else if (status.live && status.sampleRate > 0) {
                    "${status.sampleRate / 1000}k · output ready"
                } else if (status.live) {
                    "output ready"
                } else {
                    "output idle"
                },
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
                maxLines = 1,
            )
            Text(
                text = "▾",
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
            )
        }
    }
}
