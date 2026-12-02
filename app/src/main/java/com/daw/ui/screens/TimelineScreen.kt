package com.daw.ui.screens

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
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
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.daw.ui.components.StudioInputMenu
import com.daw.ui.components.StudioLevelMeter
import com.daw.ui.components.StudioStateButton
import com.daw.ui.components.StudioToolButton
import com.daw.ui.studio.ClipUi
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.sin

private val BarWidth = 96.dp
private val TrackRowHeight = 72.dp

/**
 * Timeline screen (docs/UI_DESIGN.md, section 4): track headers on the left, the edit and
 * ruler bar on top and the timeline canvas with the moving playhead.
 */
@Composable
fun TimelineScreen(
    tracks: List<TrackUi>,
    clips: List<ClipUi>,
    selectedClipId: Int?,
    playheadFrames: Long,
    bpm: Double,
    sampleRate: Int,
    snapEnabled: Boolean,
    onToggleSnap: () -> Unit,
    onSplit: () -> Unit,
    onDelete: () -> Unit,
    onSelectClip: (Int?) -> Unit,
    onAddTrack: () -> Unit,
    onTrackInputChange: (Int, TrackInput) -> Unit,
    onToggleArm: (Int) -> Unit,
    onToggleMute: (Int) -> Unit,
    onToggleSolo: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val density = LocalDensity.current
    val scrollState = rememberScrollState()
    val safeBpm = if (bpm > 1.0) bpm else 120.0
    val safeSampleRate = if (sampleRate > 0) sampleRate else 48000
    val framesPerBeat = safeSampleRate * 60.0 / safeBpm
    val currentBar = (playheadFrames / (framesPerBeat * 4.0)).toInt() + 1
    val barCount = max(8, currentBar + 4)
    val pixelsPerBar = with(density) { BarWidth.toPx() }
    val pixelsPerBeat = pixelsPerBar / 4.0
    val trackHeightPx = with(density) { TrackRowHeight.toPx() }
    val canvasWidth = with(density) { (pixelsPerBar * barCount).toDp() }

    // The frame -> pixel mapping is shared by the canvas and the tap hit test.
    fun frameToX(frame: Long): Float =
        (frame.toDouble() / framesPerBeat * pixelsPerBeat).toFloat()

    Row(modifier = modifier.fillMaxSize()) {
        TrackHeaders(
            tracks = tracks,
            onAddTrack = onAddTrack,
            onTrackInputChange = onTrackInputChange,
            onToggleArm = onToggleArm,
            onToggleMute = onToggleMute,
            onToggleSolo = onToggleSolo,
        )

        Column(modifier = Modifier.weight(1f).fillMaxHeight()) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(36.dp)
                    .background(StudioColors.Surface),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    modifier = Modifier.padding(start = 8.dp),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    StudioToolButton(
                        label = "Snap",
                        testTag = "timeline_snap",
                        onClick = onToggleSnap,
                        active = snapEnabled,
                        accent = StudioColors.Selection,
                    )
                    StudioToolButton(
                        label = "Split",
                        testTag = "clip_split",
                        onClick = onSplit,
                    )
                    StudioToolButton(
                        label = "Del",
                        testTag = "clip_delete",
                        onClick = onDelete,
                    )
                }
                Box(modifier = Modifier.weight(1f).fillMaxHeight()) {
                    Row(
                        modifier = Modifier
                            .horizontalScroll(scrollState)
                            .fillMaxHeight(),
                    ) {
                        repeat(barCount) { index ->
                            Box(
                                modifier = Modifier.width(BarWidth),
                                contentAlignment = Alignment.CenterStart,
                            ) {
                                Text(
                                    text = "${index + 1}",
                                    style = StudioText.MonoSmall,
                                    color = StudioColors.TextMuted,
                                )
                            }
                        }
                    }
                }
            }

            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .background(StudioColors.Canvas),
            ) {
                Canvas(
                    modifier = Modifier
                        .horizontalScroll(scrollState)
                        .width(canvasWidth)
                        .fillMaxHeight()
                        .pointerInput(clips, selectedClipId, pixelsPerBar, framesPerBeat) {
                            detectTapGestures { offset ->
                                val hit = clips.firstOrNull { clip ->
                                    val start = frameToX(clip.startFrame)
                                    val end = frameToX(clip.startFrame + clip.lengthFrames)
                                    val row = tracks.indexOfFirst { it.id == clip.trackId }
                                    val top = row.coerceAtLeast(0) * trackHeightPx
                                    offset.x in start..end && offset.y in top..(top + trackHeightPx)
                                }
                                onSelectClip(hit?.id)
                            }
                        },
                ) {
                    val width = size.width
                    val height = size.height
                    val rowHeight = trackHeightPx

                    // Beat grid and bar lines.
                    val totalBeats = barCount * 4
                    for (beat in 0..totalBeats) {
                        val x = (beat * (pixelsPerBar / 4.0)).toFloat()
                        val isBar = beat % 4 == 0
                        drawLine(
                            color = if (isBar) StudioColors.BarLine else StudioColors.Border,
                            start = Offset(x, 0f),
                            end = Offset(x, height),
                            strokeWidth = 1f,
                        )
                    }

                    // Track lanes.
                    tracks.forEachIndexed { index, _ ->
                        val top = index * rowHeight
                        if (index % 2 == 1) {
                            drawRect(
                                color = StudioColors.Surface,
                                topLeft = Offset(0f, top),
                                size = Size(width, rowHeight),
                            )
                        }
                    }

                    // Clips with a deterministic waveform preview.
                    clips.forEach { clip ->
                        val row = tracks.indexOfFirst { it.id == clip.trackId }
                        if (row < 0) return@forEach
                        val top = row * rowHeight + 6f
                        val bottom = top + rowHeight - 12f
                        val start = frameToX(clip.startFrame)
                        val end = frameToX(clip.startFrame + clip.lengthFrames)
                        val clipWidth = (end - start).coerceAtLeast(24f)
                        drawRoundRect(
                            color = StudioColors.SurfaceElevated,
                            topLeft = Offset(start, top),
                            size = Size(clipWidth, bottom - top),
                            cornerRadius = CornerRadius(4f, 4f),
                        )
                        if (clip.id == selectedClipId) {
                            drawRoundRect(
                                color = StudioColors.Selection,
                                topLeft = Offset(start, top),
                                size = Size(clipWidth, bottom - top),
                                cornerRadius = CornerRadius(4f, 4f),
                                style = Stroke(width = 2f),
                            )
                        }
                        drawClipWaveform(
                            left = start + 4f,
                            top = top + 6f,
                            width = (clipWidth - 8f).coerceAtLeast(1f),
                            height = (bottom - top - 12f).coerceAtLeast(1f),
                        )
                    }

                    // Playhead across all lanes.
                    val playheadX = frameToX(playheadFrames)
                    if (playheadX in 0f..width) {
                        drawLine(
                            color = StudioColors.TextPrimary,
                            start = Offset(playheadX, 0f),
                            end = Offset(playheadX, height),
                            strokeWidth = 2f,
                        )
                        drawCircle(
                            color = StudioColors.TextPrimary,
                            radius = 4f,
                            center = Offset(playheadX, 4f),
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun TrackHeaders(
    tracks: List<TrackUi>,
    onAddTrack: () -> Unit,
    onTrackInputChange: (Int, TrackInput) -> Unit,
    onToggleArm: (Int) -> Unit,
    onToggleMute: (Int) -> Unit,
    onToggleSolo: (Int) -> Unit,
) {
    Surface(
        color = StudioColors.Surface,
        modifier = Modifier
            .width(190.dp)
            .fillMaxHeight(),
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(8.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            StudioToolButton(
                label = "+ Add",
                testTag = "timeline_add_track",
                onClick = onAddTrack,
            )
            tracks.forEach { track ->
                Surface(
                    color = StudioColors.SurfaceElevated,
                    shape = RoundedCornerShape(4.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(TrackRowHeight),
                ) {
                    Column(
                        modifier = Modifier
                            .fillMaxSize()
                            .padding(6.dp),
                        verticalArrangement = Arrangement.spacedBy(3.dp),
                    ) {
                        Text(
                            text = track.name,
                            style = StudioText.Mono,
                            color = StudioColors.TextPrimary,
                        )
                        StudioInputMenu(
                            selected = track.input,
                            onSelected = { onTrackInputChange(track.id, it) },
                            testTag = "track_input_${track.id}",
                        )
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            StudioStateButton(
                                label = "●",
                                testTag = "track_arm_${track.id}",
                                active = track.armed,
                                accent = StudioColors.Rec,
                                onClick = { onToggleArm(track.id) },
                            )
                            StudioStateButton(
                                label = "M",
                                testTag = "track_mute_${track.id}",
                                active = track.muted,
                                accent = StudioColors.Mute,
                                onClick = { onToggleMute(track.id) },
                            )
                            StudioStateButton(
                                label = "S",
                                testTag = "track_solo_${track.id}",
                                active = track.solo,
                                accent = StudioColors.Solo,
                                onClick = { onToggleSolo(track.id) },
                            )
                            StudioLevelMeter(
                                level = track.level,
                                modifier = Modifier
                                    .weight(1f)
                                    .height(8.dp),
                            )
                        }
                    }
                }
            }
        }
    }
}

/** Deterministic waveform preview: the UI never reads PCM (docs/ARCHITECTURE.md, 1.1). */
private fun DrawScope.drawClipWaveform(
    left: Float,
    top: Float,
    width: Float,
    height: Float,
) {
    val center = top + height / 2f
    val amplitude = height / 2f
    var x = left
    var step = 0
    while (x < left + width) {
        val phase = step * 0.35f
        val value = sin(phase) * 0.5f + sin(phase * 0.37f) * 0.3f + sin(phase * 1.7f) * 0.2f
        val barHeight = (abs(value) * amplitude).coerceAtLeast(1f)
        drawRect(
            color = StudioColors.Waveform,
            topLeft = Offset(x, center - barHeight),
            size = Size(1.5f, barHeight * 2f),
        )
        x += 3f
        step += 1
    }
}
