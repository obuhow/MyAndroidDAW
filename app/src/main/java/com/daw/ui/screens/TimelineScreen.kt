package com.daw.ui.screens

import android.graphics.Paint
import android.graphics.Typeface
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
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.daw.ui.components.StudioInputMenu
import com.daw.ui.components.StudioLevelMeter
import com.daw.ui.components.StudioStateButton
import com.daw.ui.components.StudioToolButton
import com.daw.ui.studio.ClipUi
import com.daw.ui.studio.TimeSignatureUi
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import kotlin.math.max

/** Width of one tempo grid beat (the unit of `TempoGrid::framesPerBeat`). */
private val BeatWidth = 24.dp

/** Separate strip for the edit buttons: they must not cover the bar ruler. */
private val EditBarHeight = 32.dp

/** Height of the bar ruler above the timeline canvas. */
private val RulerHeight = 36.dp

private val TrackRowHeight = 72.dp

private val TrackHeaderWidth = 190.dp

/** Distance between the bar line and the bar number in the ruler. */
private val BarNumberOffset = 4.dp

/** Font size of the bar numbers in the ruler. */
private val RulerTextSize = 11.sp

/**
 * Timeline screen (docs/UI_DESIGN.md, section 4): track headers on the left, the edit bar,
 * the bar ruler and the timeline canvas with the moving playhead.
 *
 * The ruler and the canvas share the same tempo grid, the same `x = 0` origin and the same
 * scroll state, so a bar line of the ruler always sits above the bar line of the canvas.
 */
@Composable
fun TimelineScreen(
    tracks: List<TrackUi>,
    clips: List<ClipUi>,
    selectedClipId: Int?,
    playheadFrames: Long,
    bpm: Double,
    sampleRate: Int,
    timeSignature: TimeSignatureUi,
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

    // The tempo grid of the timeline follows the active time signature: one division per
    // beat of `TempoGrid`, one bar per `numerator` beats.
    val beatsPerBar = timeSignature.numerator.coerceAtLeast(1)
    val denominator = timeSignature.denominator.coerceIn(1, 16)
    val framesPerBeat = safeSampleRate * 60.0 / safeBpm * (4.0 / denominator)
    val framesPerBar = framesPerBeat * beatsPerBar

    val currentBar = (playheadFrames / framesPerBar).toInt() + 1
    val barCount = max(8, currentBar + 4)
    val pixelsPerBeat = with(density) { BeatWidth.toPx() }
    val pixelsPerBar = pixelsPerBeat * beatsPerBar
    val trackHeightPx = with(density) { TrackRowHeight.toPx() }
    val canvasWidthPx = pixelsPerBar * barCount
    val canvasWidth = with(density) { canvasWidthPx.toDp() }
    val rulerPaint = remember(density) {
        Paint().apply {
            isAntiAlias = true
            color = StudioColors.TextMuted.toArgb()
            textSize = with(density) { RulerTextSize.toPx() }
            typeface = Typeface.MONOSPACE
            textAlign = Paint.Align.LEFT
        }
    }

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
            // Edit bar: Snap / Split / Del live in their own strip, the whole width above
            // the canvas stays free for the bar ruler.
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(EditBarHeight)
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
            }

            // Bar ruler: the same tempo grid as the canvas, the bar numbers sit right
            // behind the bar line they belong to.
            Canvas(
                modifier = Modifier
                    .horizontalScroll(scrollState)
                    .width(canvasWidth)
                    .height(RulerHeight)
                    .background(StudioColors.Surface),
            ) {
                drawTempoGrid(
                    beatsPerBar = beatsPerBar,
                    barCount = barCount,
                    pixelsPerBeat = pixelsPerBeat,
                    height = size.height,
                )
                drawBarNumbers(
                    barCount = barCount,
                    pixelsPerBar = pixelsPerBar,
                    offset = BarNumberOffset.toPx(),
                    paint = rulerPaint,
                )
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
                    drawTempoGrid(
                        beatsPerBar = beatsPerBar,
                        barCount = barCount,
                        pixelsPerBeat = pixelsPerBeat,
                        height = height,
                    )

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

                    // Clips with the peak envelope of the recorded audio.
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
                            peaks = clip.waveformPeaks,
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
            .width(TrackHeaderWidth)
            .fillMaxHeight(),
    ) {
        Column(modifier = Modifier.fillMaxSize()) {
            // "+ Add" sits next to the edit bar, the band below keeps the track lanes
            // aligned with the lanes of the timeline canvas.
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(EditBarHeight)
                    .padding(horizontal = 8.dp),
                contentAlignment = Alignment.CenterStart,
            ) {
                StudioToolButton(
                    label = "+ Add",
                    testTag = "timeline_add_track",
                    onClick = onAddTrack,
                )
            }
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(RulerHeight),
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

/**
 * Beat grid and bar lines of the tempo grid.
 *
 * The ruler and the timeline canvas call this helper, so both use the same `x = 0` origin
 * and the same bar positions.
 */
private fun DrawScope.drawTempoGrid(
    beatsPerBar: Int,
    barCount: Int,
    pixelsPerBeat: Float,
    height: Float,
) {
    val totalBeats = barCount * beatsPerBar
    for (beat in 0..totalBeats) {
        val x = beat * pixelsPerBeat
        val isBar = beat % beatsPerBar == 0
        drawLine(
            color = if (isBar) StudioColors.BarLine else StudioColors.Border,
            start = Offset(x, 0f),
            end = Offset(x, height),
            strokeWidth = if (isBar) 2f else 1f,
        )
    }
}

/** Bar numbers of the ruler, drawn right behind the bar line they belong to. */
private fun DrawScope.drawBarNumbers(
    barCount: Int,
    pixelsPerBar: Float,
    offset: Float,
    paint: Paint,
) {
    val baseline = offset - paint.fontMetrics.ascent

    drawIntoCanvas { canvas ->
        val native = canvas.nativeCanvas
        for (bar in 0 until barCount) {
            native.drawText("${bar + 1}", bar * pixelsPerBar + offset, baseline, paint)
        }
    }
}

/**
 * Draws the peak envelope of a clip.
 *
 * The envelope is prepared outside the canvas (live peak meter while recording, exact
 * bins read from the WAV afterwards). A silent clip is a flat line in the middle.
 */
private fun DrawScope.drawClipWaveform(
    left: Float,
    top: Float,
    width: Float,
    height: Float,
    peaks: List<Float>,
) {
    if (peaks.isEmpty()) return

    val center = top + height / 2f
    val amplitude = height / 2f
    val loudest = peaks.max()
    if (loudest < 0.001f) {
        // Silence: a flat line in the middle of the clip.
        drawLine(
            color = StudioColors.Waveform,
            start = Offset(left, center),
            end = Offset(left + width, center),
            strokeWidth = 1f,
        )
        return
    }

    val binWidth = width / peaks.size
    peaks.forEachIndexed { index, peak ->
        val binAmplitude = peak.coerceIn(0f, 1f) * amplitude
        val x = left + (index + 0.5f) * binWidth
        if (binAmplitude < 0.001f) {
            drawLine(
                color = StudioColors.Waveform,
                start = Offset(x - binWidth / 2f, center),
                end = Offset(x + binWidth / 2f, center),
                strokeWidth = 1f,
            )
        } else {
            drawLine(
                color = StudioColors.Waveform,
                start = Offset(x, center - binAmplitude),
                end = Offset(x, center + binAmplitude),
                strokeWidth = binWidth.coerceAtLeast(1f),
            )
        }
    }
}
