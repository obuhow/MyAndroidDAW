package com.daw.ui.screens

import android.graphics.Paint
import android.graphics.Typeface
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.daw.ui.components.StudioIcons
import com.daw.ui.components.StudioInputMenu
import com.daw.ui.components.StudioLevelMeter
import com.daw.ui.components.StudioStateButton
import com.daw.ui.components.StudioToolButton
import com.daw.ui.studio.BringFrameIntoViewRequest
import com.daw.ui.studio.ClipUi
import com.daw.ui.studio.TimeSignatureUi
import com.daw.ui.studio.TrackInput
import com.daw.ui.studio.TrackUi
import com.daw.ui.studio.peakBinRange
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import kotlin.math.ceil
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.roundToInt
import kotlin.math.roundToLong

/** Smallest width of one tempo grid beat (the unit of `TempoGrid::framesPerBeat`). */
val MinBeatWidth = 12.dp

/** Largest width of one tempo grid beat (pinch to zoom). */
val MaxBeatWidth = 96.dp

/** Separate strip for the edit buttons: they must not cover the bar ruler. */
private val EditBarHeight = 32.dp

/** Height of the bar ruler above the timeline canvas. */
private val RulerHeight = 36.dp

/** Height of the playhead head triangle on the bar ruler, in pixels. */
private const val RulerHeadHeight = 11f

/** Half width of the playhead head triangle on the bar ruler, in pixels. */
private const val RulerHeadHalfWidth = 7f

private val TrackRowHeight = 72.dp

private val TrackHeaderWidth = 190.dp

/** Distance between the bar line and the bar number in the ruler. */
private val BarNumberOffset = 4.dp

/** Font size of the bar numbers in the ruler. */
private val RulerTextSize = 11.sp

/** Grab zone of a trim handle (docs/UI_DESIGN.md, section 4.5). */
private val TrimHandleGrab = 28.dp

/** Shortest clip a trim handle may produce, in seconds. */
private const val MinimumClipSeconds = 0.1

/** What a drag on the canvas does. */
private enum class ClipDragMode { Move, TrimLeft, TrimRight }

/** Geometry of the clip that is dragged, captured when the gesture starts. */
private data class ClipDragState(
    val mode: ClipDragMode,
    val clipId: Int,
    val startFrame: Long,
    val trimStartFrames: Long,
    val lengthFrames: Long,
    val totalFrames: Long,
    // Spec 013.1 (D2): the Move gesture also carries a vertical component that
    // retargets the track. `downY` anchors the finger, `targetTrackId` follows it.
    val downY: Float = 0f,
    val originTrackId: Int = 0,
    val targetTrackId: Int = 0,
)

/** Live geometry of the dragged clip, drawn while the finger is down. */
private data class ClipPreview(
    val clipId: Int,
    val startFrame: Long,
    val trimStartFrames: Long,
    val lengthFrames: Long,
    // Spec 013.1 (D2): the lane the ghost is drawn on (differs from the clip's
    // own track while the finger is over another lane).
    val targetTrackId: Int,
)

/**
 * Timeline screen (docs/UI_DESIGN.md, section 4): track headers on the left, the edit bar,
 * the bar ruler and the timeline canvas with the moving playhead.
 *
 * The ruler and the canvas share the same tempo grid, the same `x = 0` origin and the same
 * scroll state, so a bar line of the ruler always sits above the bar line of the canvas.
 *
 * The gestures follow the contract of the mixer faders: the handler lives in
 * `pointerInput(Unit)`, reads the callbacks through `rememberUpdatedState` and consumes
 * every change once the touch slop is passed. A drag therefore never resets on a
 * recomposition and never fights with the horizontal scroll of the canvas.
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
    zoomDpPerBeat: Float,
    canUndo: Boolean,
    canRedo: Boolean,
    bringIntoViewRequest: BringFrameIntoViewRequest? = null,
    onToggleSnap: () -> Unit,
    onSplit: () -> Unit,
    onDelete: () -> Unit,
    onImportWav: () -> Unit = {},
    onPitch: () -> Unit = {},
    // Spec 013.1 (D2): a Move drag with a vertical component commits through this
    // callback: only `targetTrackId` (and the horizontal geometry as before) change,
    // the WAV path and the pitch data of the clip never do.
    onMoveClipToTrack: (clipId: Int, targetTrackId: Int, startFrame: Long, trimStartFrames: Long, lengthFrames: Long) -> Unit = { _, _, _, _, _ -> },
    onUndo: () -> Unit,
    onRedo: () -> Unit,
    onSelectClip: (Int?) -> Unit,
    onClipGeometryChanged: (clipId: Int, startFrame: Long, trimStartFrames: Long, lengthFrames: Long) -> Unit,
    onSeekToFrame: (Long) -> Unit,
    onZoomChange: (Float) -> Unit,
    onAddTrack: () -> Unit,
    onTrackInputChange: (Int, TrackInput) -> Unit,
    onToggleArm: (Int) -> Unit,
    onToggleMute: (Int) -> Unit,
    onToggleSolo: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val density = LocalDensity.current
    val scrollState = rememberScrollState()
    var drag by remember { mutableStateOf<ClipDragState?>(null) }
    var preview by remember { mutableStateOf<ClipPreview?>(null) }

    val safeBpm = if (bpm > 1.0) bpm else 120.0
    val safeSampleRate = if (sampleRate > 0) sampleRate else 48000

    // The tempo grid of the timeline follows the active time signature: one division per
    // beat of `TempoGrid`, one bar per `numerator` beats.
    val beatsPerBar = timeSignature.numerator.coerceAtLeast(1)
    val denominator = timeSignature.denominator.coerceIn(1, 16)
    val framesPerBeat = safeSampleRate * 60.0 / safeBpm * (4.0 / denominator)
    val framesPerBar = framesPerBeat * beatsPerBar

    val beatWidth = zoomDpPerBeat.coerceIn(MinBeatWidth.value, MaxBeatWidth.value)
    val barWidthDp = beatWidth * beatsPerBar
    val pixelsPerBeat = with(density) { beatWidth.dp.toPx() }
    val pixelsPerBar = pixelsPerBeat * beatsPerBar
    val pixelsPerFrame = (pixelsPerBeat / framesPerBeat).toFloat()
    val trackHeightPx = with(density) { TrackRowHeight.toPx() }
    val rulerPaint = remember(density) {
        Paint().apply {
            isAntiAlias = true
            color = StudioColors.TextMuted.toArgb()
            textSize = with(density) { RulerTextSize.toPx() }
            typeface = Typeface.MONOSPACE
            textAlign = Paint.Align.LEFT
        }
    }

    // The gesture handler is created once (pointerInput(Unit)); every value it needs is
    // read through a remembered state, so a recomposition never cancels a running drag.
    val currentFramesPerBeat by rememberUpdatedState(framesPerBeat)
    val currentPixelsPerBeat by rememberUpdatedState(pixelsPerBeat)
    val currentPixelsPerFrame by rememberUpdatedState(pixelsPerFrame)
    val currentTracks by rememberUpdatedState(tracks)
    val currentClips by rememberUpdatedState(clips)
    val currentSelectedClipId by rememberUpdatedState(selectedClipId)
    val currentSnapEnabled by rememberUpdatedState(snapEnabled)
    val currentZoom by rememberUpdatedState(beatWidth)
    val currentOnSelectClip by rememberUpdatedState(onSelectClip)
    val currentOnGeometryChanged by rememberUpdatedState(onClipGeometryChanged)
    val currentOnMoveClipToTrack by rememberUpdatedState(onMoveClipToTrack)
    val currentOnSeekToFrame by rememberUpdatedState(onSeekToFrame)
    val currentOnZoomChange by rememberUpdatedState(onZoomChange)

    /** Frame -> pixel mapping, shared by the canvas and the hit test. */
    fun frameToX(frame: Long): Float =
        (frame.toDouble() / currentFramesPerBeat * currentPixelsPerBeat).toFloat()

    /** Snaps a frame to the tempo grid (half beat when the timeline is zoomed in). */
    fun snapFrame(frame: Long): Long {
        val division = if (currentZoom >= 48f) currentFramesPerBeat / 2.0 else currentFramesPerBeat
        // The grid step is rounded to whole frames, so a fractional tempo (3/8, 5/8) does
        // not drift by one frame per beat.
        val step = Math.round(division)
        if (step <= 0L) return frame
        return Math.round(frame.toDouble() / step) * step
    }

    /**
     * Ruler x (content pixels) -> transport frame for the scrubbing gesture.
     *
     * The pointer positions of the ruler canvas are already content coordinates (the
     * canvas is the scrolled child), so the scroll offset is included in `x`. Snap
     * follows the same division as the clip editing: a beat, or half a beat when the
     * timeline is zoomed in; the result is never below zero.
     */
    fun rulerXToFrame(x: Float): Long {
        val raw = (x / currentPixelsPerFrame).roundToLong().coerceAtLeast(0L)
        return if (currentSnapEnabled) snapFrame(raw) else raw
    }

    /** Clip and action under the finger. */
    fun hitTest(position: Offset): Pair<Int, ClipDragMode>? {
        val row = (position.y / trackHeightPx).toInt()
        if (row < 0 || row >= currentTracks.size) return null
        val trackId = currentTracks[row].id
        val grab = with(density) { TrimHandleGrab.toPx() }

        val selected = currentSelectedClipId?.let { id -> currentClips.firstOrNull { it.id == id } }
        if (selected != null && selected.trackId == trackId) {
            val left = frameToX(selected.startFrame)
            val right = frameToX(selected.startFrame + selected.lengthFrames)
            if (position.x >= left - grab && position.x <= left + grab) {
                return selected.id to ClipDragMode.TrimLeft
            }
            if (position.x >= right - grab && position.x <= right + grab) {
                return selected.id to ClipDragMode.TrimRight
            }
            // Only the selected clip is dragged: a drag that starts anywhere else belongs
            // to the horizontal scroll of the canvas.
            if (position.x >= left && position.x <= right) {
                return selected.id to ClipDragMode.Move
            }
            return null
        }

        val clip = currentClips.firstOrNull { candidate ->
            candidate.trackId == trackId &&
                position.x >= frameToX(candidate.startFrame) &&
                position.x <= frameToX(candidate.startFrame + candidate.lengthFrames)
        }
        return clip?.let { it.id to ClipDragMode.Move }
    }

    /** Any clip under the finger - used by the tap that selects a clip. */
    fun hitClip(position: Offset): ClipUi? {
        val row = (position.y / trackHeightPx).toInt()
        if (row < 0 || row >= currentTracks.size) return null
        val trackId = currentTracks[row].id
        return currentClips.firstOrNull { candidate ->
            candidate.trackId == trackId &&
                position.x >= frameToX(candidate.startFrame) &&
                position.x <= frameToX(candidate.startFrame + candidate.lengthFrames)
        }
    }

    /**
     * New geometry of the dragged clip for the current finger position.
     *
     * Spec 013.1 (D2): the Move mode maps the vertical delta onto the track lanes —
     * `downY + deltaY` picks the target row, a finger above the first lane or below
     * the last one snaps the preview back onto the source lane (D3 reset).
     */
    fun updatePreview(deltaX: Float, deltaY: Float = 0f) {
        val active = drag ?: return
        val deltaFrames = (deltaX / currentPixelsPerFrame).roundToLong()
        val minimumLength = (safeSampleRate * MinimumClipSeconds).toLong()
        preview = when (active.mode) {
            ClipDragMode.Move -> {
                var start = (active.startFrame + deltaFrames).coerceAtLeast(0L)
                if (currentSnapEnabled) {
                    start = snapFrame(start)
                }
                var target = active.originTrackId
                val rawRow = ((active.downY + deltaY) / trackHeightPx).toInt()
                if (rawRow in currentTracks.indices) {
                    target = currentTracks[rawRow].id
                }
                ClipPreview(
                    clipId = active.clipId,
                    startFrame = start,
                    trimStartFrames = active.trimStartFrames,
                    lengthFrames = active.lengthFrames,
                    targetTrackId = target,
                )
            }

            ClipDragMode.TrimLeft -> {
                // The left edge moves the clip and trims its head at the same time.
                val lower = maxOf(-active.trimStartFrames, -active.startFrame)
                val upper = active.lengthFrames - minimumLength
                var delta = if (upper < lower) 0L else deltaFrames.coerceIn(lower, upper)
                if (currentSnapEnabled) {
                    val snapped = snapFrame(active.startFrame + delta)
                    delta = (snapped - active.startFrame).coerceIn(
                        minOf(lower, upper),
                        maxOf(lower, upper),
                    )
                }
                ClipPreview(
                    clipId = active.clipId,
                    startFrame = active.startFrame + delta,
                    trimStartFrames = active.trimStartFrames + delta,
                    lengthFrames = active.lengthFrames - delta,
                    targetTrackId = active.originTrackId,
                )
            }

            ClipDragMode.TrimRight -> {
                // The right edge only changes the length of the played fragment.
                val maximumLength = if (active.totalFrames > 0L) {
                    (active.totalFrames - active.trimStartFrames).coerceAtLeast(minimumLength)
                } else {
                    Long.MAX_VALUE / 4
                }
                var length = active.lengthFrames + deltaFrames
                if (currentSnapEnabled) {
                    length = snapFrame(active.startFrame + length) - active.startFrame
                }
                length = length.coerceIn(minimumLength, maximumLength)
                ClipPreview(
                    clipId = active.clipId,
                    startFrame = active.startFrame,
                    trimStartFrames = active.trimStartFrames,
                    lengthFrames = length,
                    targetTrackId = active.originTrackId,
                )
            }
        }
    }

    Row(modifier = modifier.fillMaxSize()) {
        TrackHeaders(
            tracks = tracks,
            onAddTrack = onAddTrack,
            onTrackInputChange = onTrackInputChange,
            onToggleArm = onToggleArm,
            onToggleMute = onToggleMute,
            onToggleSolo = onToggleSolo,
        )

        BoxWithConstraints(modifier = Modifier.weight(1f).fillMaxHeight()) {
            // --- Full-width timeline (Spec 006) ------------------------------------------
            // The viewport is measured, not guessed: the grid always fills the whole
            // visible width at any zoom (12..96 dp per beat) and still extends beyond
            // the content and the playhead, so no empty cut-off strip remains on the
            // right, especially on the wide screen of the Xiaomi Pad 7.
            val viewportWidthDp = maxWidth
            val viewportWidthPx = with(density) { viewportWidthDp.toPx() }
            val minViewportBars = ceil(viewportWidthDp.value / barWidthDp).toInt() + 4
            val playheadBar = (playheadFrames / framesPerBar).toInt() + 1
            val maxContentBar = clips.maxOfOrNull { clip ->
                ((clip.startFrame + clip.lengthFrames) / framesPerBar).toInt() + 1
            } ?: 1
            val totalBars = maxOf(minViewportBars, maxContentBar + 8, playheadBar + 4, 32)
            val canvasWidthPx = pixelsPerBar * totalBars
            val canvasWidth = with(density) { canvasWidthPx.toDp() }

            // After a manual Bar.Beat.Tick jump the timeline scrolls until the target
            // frame is visible again; the request id makes repeated jumps to the same
            // position re-run the effect every time.
            LaunchedEffect(bringIntoViewRequest) {
                val request = bringIntoViewRequest ?: return@LaunchedEffect
                val x = frameToX(request.frame)
                when {
                    x < scrollState.value -> {
                        scrollState.scrollTo(x.roundToInt().coerceAtLeast(0))
                    }

                    x > scrollState.value + viewportWidthPx -> {
                        scrollState.scrollTo(
                            (x - viewportWidthPx * 0.5f).roundToInt().coerceAtLeast(0),
                        )
                    }
                }
            }

            Column(modifier = Modifier.fillMaxSize()) {
                // Edit bar: Snap / Split / Del / Undo / Redo live in their own strip, the
                // whole width above the canvas stays free for the bar ruler.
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
                        // Spec 013.1: WAV import through SAF, next to the clip tools.
                        StudioToolButton(
                            label = "Import",
                            testTag = "import_wav_button",
                            onClick = onImportWav,
                        )
                        val pitchEnabled = selectedClipId != null && clips.any {
                            it.id == selectedClipId && !it.wavPath.isNullOrBlank()
                        }
                        StudioToolButton(
                            label = "Pitch",
                            testTag = "clip_pitch_button",
                            onClick = onPitch,
                            enabled = pitchEnabled,
                        )
                        // Spec 013.1 (D6): the fallback way to move a clip between
                        // tracks — a menu on the selected clip, accessible and testable.
                        var moveMenuOpen by remember { mutableStateOf(false) }
                        Box {
                            StudioToolButton(
                                label = "Move",
                                testTag = "clip_move_to_track_menu",
                                onClick = { moveMenuOpen = true },
                                enabled = selectedClipId != null,
                            )
                            DropdownMenu(
                                expanded = moveMenuOpen,
                                onDismissRequest = { moveMenuOpen = false },
                            ) {
                                tracks.forEach { track ->
                                    DropdownMenuItem(
                                        text = {
                                            Text(
                                                text = track.name,
                                                style = StudioText.MonoSmall,
                                                color = StudioColors.TextPrimary,
                                            )
                                        },
                                        onClick = {
                                            moveMenuOpen = false
                                            val clipId = selectedClipId ?: return@DropdownMenuItem
                                            val clip = clips.firstOrNull { it.id == clipId }
                                                ?: return@DropdownMenuItem
                                            onMoveClipToTrack(
                                                clip.id,
                                                track.id,
                                                clip.startFrame,
                                                clip.trimStartFrames,
                                                clip.lengthFrames,
                                            )
                                        },
                                        modifier = Modifier.testTag("clip_move_target_${track.id}"),
                                    )
                                }
                            }
                        }
                        StudioToolButton(
                            label = "Undo",
                            testTag = "edit_undo",
                            onClick = onUndo,
                            enabled = canUndo,
                            icon = StudioIcons.Undo,
                        )
                        StudioToolButton(
                            label = "Redo",
                            testTag = "edit_redo",
                            onClick = onRedo,
                            enabled = canRedo,
                            icon = StudioIcons.Redo,
                        )
                    }
                }

                // Bar ruler: the same tempo grid as the canvas, the bar numbers sit right
                // behind the bar line they belong to. The whole strip is also the
                // scrubbing surface of the playhead: a tap parks the playhead at the
                // touch point, a drag moves it in real time. Every change is consumed,
                // so the gesture never leaks into the horizontal scroll of the canvas
                // below (the same contract as the clip gestures).
                Canvas(
                    modifier = Modifier
                        .horizontalScroll(scrollState)
                        .width(canvasWidth)
                        .height(RulerHeight)
                        .background(StudioColors.Surface)
                        .pointerInput(Unit) {
                            awaitEachGesture {
                                val down = awaitFirstDown(requireUnconsumed = false)
                                // The tap seeks instantly; the pointer position is
                                // already a content coordinate of the scrolled ruler.
                                currentOnSeekToFrame(rulerXToFrame(down.position.x))
                                down.consume()
                                while (true) {
                                    val event = awaitPointerEvent()
                                    val change =
                                        event.changes.firstOrNull { it.id == down.id && it.pressed }
                                            ?: event.changes.firstOrNull { it.pressed }
                                            ?: break
                                    currentOnSeekToFrame(rulerXToFrame(change.position.x))
                                    change.consume()
                                }
                            }
                        },
                ) {
                    drawTempoGrid(
                        beatsPerBar = beatsPerBar,
                        barCount = totalBars,
                        pixelsPerBeat = pixelsPerBeat,
                        height = size.height,
                        visibleFromX = scrollState.value.toFloat(),
                        visibleToX = scrollState.value.toFloat() + size.width,
                    )
                    drawBarNumbers(
                        barCount = totalBars,
                        pixelsPerBar = pixelsPerBar,
                        offset = BarNumberOffset.toPx(),
                        paint = rulerPaint,
                        visibleFromX = scrollState.value.toFloat(),
                        visibleToX = scrollState.value.toFloat() + size.width,
                    )
                    // Visible playhead head on the ruler: a small triangle that tops the
                    // vertical playhead line of the canvas and reads as the grab target.
                    drawRulerPlayhead(
                        x = frameToX(playheadFrames),
                        height = size.height,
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
                            .pointerInput(Unit) {
                                awaitEachGesture {
                                    val down = awaitFirstDown(requireUnconsumed = false)
                                    var exceededSlop = false
                                    var pinchDistance = 0f
                                    var pinchZoom = 0f

                                    while (true) {
                                        val event = awaitPointerEvent()
                                        val pressed = event.changes.filter { it.pressed }
                                        if (pressed.isEmpty()) break

                                        if (pressed.size >= 2) {
                                            // Two fingers: pinch to zoom. A running clip drag
                                            // is cancelled, the zoom owns the gesture.
                                            drag = null
                                            preview = null
                                            val distance =
                                                (pressed[0].position - pressed[1].position).getDistance()
                                            if (pinchDistance <= 0f) {
                                                pinchDistance = distance
                                                pinchZoom = currentZoom
                                            } else if (pinchDistance > 1f) {
                                                currentOnZoomChange(
                                                    (pinchZoom * (distance / pinchDistance))
                                                        .coerceIn(
                                                            MinBeatWidth.value,
                                                            MaxBeatWidth.value,
                                                        ),
                                                )
                                            }
                                            event.changes.forEach { it.consume() }
                                            exceededSlop = true
                                            continue
                                        }

                                        val change = pressed.firstOrNull { it.id == down.id }
                                            ?: pressed.first()
                                        val delta = change.position - down.position
                                        if (!exceededSlop) {
                                            if (hypot(delta.x, delta.y) <= viewConfiguration.touchSlop) {
                                                continue
                                            }
                                            exceededSlop = true
                                            val hit = hitTest(down.position)
                                            val clip = hit?.let { entry ->
                                                currentClips.firstOrNull { it.id == entry.first }
                                            }
                                            if (hit == null || clip == null) {
                                                // Not on the selected clip: the canvas scroll
                                                // takes the gesture over.
                                                continue
                                            }
                                            drag = ClipDragState(
                                                mode = hit.second,
                                                clipId = clip.id,
                                                startFrame = clip.startFrame,
                                                trimStartFrames = clip.trimStartFrames,
                                                lengthFrames = clip.lengthFrames,
                                                totalFrames = clip.totalFrames,
                                                downY = down.position.y,
                                                originTrackId = clip.trackId,
                                                targetTrackId = clip.trackId,
                                            )
                                        }

                                        if (drag != null) {
                                            updatePreview(
                                                change.position.x - down.position.x,
                                                change.position.y - down.position.y,
                                            )
                                            change.consume()
                                        }
                                    }

                                    // The gesture is over: the preview becomes the real
                                    // geometry, one undo step for the whole gesture. A Move
                                    // with a vertical component commits through the track
                                    // move callback (Spec 013.1), a horizontal-only move
                                    // keeps the legacy geometry path.
                                    preview?.let { committed ->
                                        val activeDrag = drag
                                        val moved = activeDrag != null &&
                                            committed.targetTrackId != activeDrag.originTrackId
                                        if (moved) {
                                            currentOnMoveClipToTrack(
                                                committed.clipId,
                                                committed.targetTrackId,
                                                committed.startFrame,
                                                committed.trimStartFrames,
                                                committed.lengthFrames,
                                            )
                                        } else {
                                            currentOnGeometryChanged(
                                                committed.clipId,
                                                committed.startFrame,
                                                committed.trimStartFrames,
                                                committed.lengthFrames,
                                            )
                                        }
                                    }
                                    preview = null
                                    drag = null

                                    if (!exceededSlop) {
                                        // A tap selects the clip under the finger, a tap on the
                                        // empty canvas clears the selection.
                                        currentOnSelectClip(hitClip(down.position)?.id)
                                    }
                                }
                            },
                    ) {
                        val width = size.width
                        val height = size.height
                        val rowHeight = trackHeightPx

                        // Beat grid and bar lines.
                        drawTempoGrid(
                            beatsPerBar = beatsPerBar,
                            barCount = totalBars,
                            pixelsPerBeat = pixelsPerBeat,
                            height = height,
                            visibleFromX = scrollState.value.toFloat(),
                            visibleToX = scrollState.value.toFloat() + width,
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

                        // Spec 013.1 (D4): a clip body drawn with a global alpha, so the
                        // dimmed source (0.3) and the ghost on the target lane (0.5) keep
                        // their waveform.
                        fun drawClipBody(
                            clip: ClipUi,
                            row: Int,
                            startFrame: Long,
                            trimStartFrames: Long,
                            lengthFrames: Long,
                            alpha: Float,
                        ) {
                            val top = row * rowHeight + 6f
                            val bottom = top + rowHeight - 12f
                            val start = frameToX(startFrame)
                            val end = frameToX(startFrame + lengthFrames)
                            val clipWidth = (end - start).coerceAtLeast(24f)
                            drawIntoCanvas { canvas ->
                                canvas.nativeCanvas.saveLayerAlpha(
                                    null,
                                    (alpha * 255f).roundToInt().coerceIn(0, 255),
                                )
                            }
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
                                binRange = peakBinRange(
                                    clip.waveformPeaks,
                                    trimStartFrames,
                                    lengthFrames,
                                    clip.totalFrames,
                                ),
                            )
                            drawIntoCanvas { canvas -> canvas.nativeCanvas.restore() }
                        }

                        // Spec 013.1 (D4): highlight of the target lane while a clip is
                        // dragged across tracks (#8AB4F8 at 15% alpha).
                        val movingPreview = preview?.takeIf { live ->
                            live.targetTrackId !=
                                clips.firstOrNull { it.id == live.clipId }?.trackId
                        }
                        if (movingPreview != null) {
                            val targetRow = tracks.indexOfFirst { it.id == movingPreview.targetTrackId }
                            if (targetRow >= 0) {
                                drawRect(
                                    color = StudioColors.Selection.copy(alpha = 0.15f),
                                    topLeft = Offset(0f, targetRow * rowHeight),
                                    size = Size(width, rowHeight),
                                )
                            }
                        }

                        // Clips with the peak envelope of the recorded audio.
                        clips.forEach { clip ->
                            val row = tracks.indexOfFirst { it.id == clip.trackId }
                            if (row < 0) return@forEach
                            val live = preview?.takeIf { it.clipId == clip.id }
                            val ghosting =
                                live != null && live.targetTrackId != clip.trackId
                            if (ghosting) {
                                // Dimmed source at its lane...
                                drawClipBody(
                                    clip = clip,
                                    row = row,
                                    startFrame = live.startFrame,
                                    trimStartFrames = live.trimStartFrames,
                                    lengthFrames = live.lengthFrames,
                                    alpha = 0.3f,
                                )
                                // ...and the ghost on the target lane.
                                val targetRow =
                                    tracks.indexOfFirst { it.id == live.targetTrackId }
                                if (targetRow >= 0) {
                                    drawClipBody(
                                        clip = clip,
                                        row = targetRow,
                                        startFrame = live.startFrame,
                                        trimStartFrames = live.trimStartFrames,
                                        lengthFrames = live.lengthFrames,
                                        alpha = 0.5f,
                                    )
                                }
                            } else {
                                drawClipBody(
                                    clip = clip,
                                    row = row,
                                    startFrame = live?.startFrame ?: clip.startFrame,
                                    trimStartFrames = live?.trimStartFrames ?: clip.trimStartFrames,
                                    lengthFrames = live?.lengthFrames ?: clip.lengthFrames,
                                    alpha = 1f,
                                )
                            }
                        }

                        // Trim handles of the selected clip.
                        val selected = clips.firstOrNull { it.id == selectedClipId }
                        if (selected != null) {
                            val row = tracks.indexOfFirst { it.id == selected.trackId }
                            if (row >= 0) {
                                val live = preview?.takeIf { it.clipId == selected.id }
                                val clipStart = live?.startFrame ?: selected.startFrame
                                val clipLength = live?.lengthFrames ?: selected.lengthFrames
                                val top = row * rowHeight + 6f
                                val bottom = top + rowHeight - 12f
                                val start = frameToX(clipStart)
                                val end = frameToX(clipStart + clipLength)
                                drawRect(
                                    color = StudioColors.Selection,
                                    topLeft = Offset(start - 2f, top),
                                    size = Size(4f, bottom - top),
                                )
                                drawRect(
                                    color = StudioColors.Selection,
                                    topLeft = Offset(end - 2f, top),
                                    size = Size(4f, bottom - top),
                                )
                            }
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

                    // The trim handles are also real, findable controls: the grab zone is at
                    // least 28 dp wide on both edges of the selected clip.
                    val selectedClip = clips.firstOrNull { it.id == selectedClipId }
                    if (selectedClip != null) {
                        val row = tracks.indexOfFirst { it.id == selectedClip.trackId }
                        if (row >= 0) {
                            val live = preview?.takeIf { it.clipId == selectedClip.id }
                            val clipStart = live?.startFrame ?: selectedClip.startFrame
                            val clipLength = live?.lengthFrames ?: selectedClip.lengthFrames
                            val grab = with(density) { TrimHandleGrab.toPx() }
                            val top = row * trackHeightPx
                            Box(
                                modifier = Modifier
                                    .offset {
                                        IntOffset(
                                            (frameToX(clipStart) - scrollState.value - grab / 2f)
                                                .roundToInt(),
                                            top.roundToInt(),
                                        )
                                    }
                                    .size(TrimHandleGrab, TrackRowHeight)
                                    .testTag("clip_trim_left"),
                            )
                            Box(
                                modifier = Modifier
                                    .offset {
                                        IntOffset(
                                            (frameToX(clipStart + clipLength) - scrollState.value - grab / 2f)
                                                .roundToInt(),
                                            top.roundToInt(),
                                        )
                                    }
                                    .size(TrimHandleGrab, TrackRowHeight)
                                    .testTag("clip_trim_right"),
                            )
                        }
                    }

                    // Spec 013.1 (D9): findable source/target markers while a clip is
                    // dragged across tracks (non-interactive overlays over the canvas).
                    val crossPreview = preview?.takeIf { live ->
                        live.targetTrackId != clips.firstOrNull { it.id == live.clipId }?.trackId
                    }
                    if (crossPreview != null) {
                        val sourceRow =
                            tracks.indexOfFirst { it.id == clips.firstOrNull { c -> c.id == crossPreview.clipId }?.trackId }
                        val targetRow = tracks.indexOfFirst { it.id == crossPreview.targetTrackId }
                        if (sourceRow >= 0) {
                            val clipWidth =
                                (frameToX(crossPreview.startFrame + crossPreview.lengthFrames) -
                                    frameToX(crossPreview.startFrame)).coerceAtLeast(24f)
                            Box(
                                modifier = Modifier
                                    .offset {
                                        IntOffset(
                                            (frameToX(crossPreview.startFrame) - scrollState.value)
                                                .roundToInt(),
                                            (sourceRow * trackHeightPx).roundToInt(),
                                        )
                                    }
                                    .size(with(density) { clipWidth.toDp() }, TrackRowHeight)
                                    .testTag("clip_drag_source"),
                            )
                        }
                        if (targetRow >= 0) {
                            Box(
                                modifier = Modifier
                                    .offset { IntOffset(0, (targetRow * trackHeightPx).roundToInt()) }
                                    .fillMaxWidth()
                                    .height(TrackRowHeight)
                                    .testTag("clip_drag_target_${crossPreview.targetTrackId}"),
                            )
                        }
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
 *
 * `visibleFromX` / `visibleToX` are the content-coordinate window of the scrolled canvas:
 * beats outside it are skipped, so a long project never issues thousands of off-screen
 * draw calls per frame (a composition-time ANR at pathological zoom values).
 */
private fun DrawScope.drawTempoGrid(
    beatsPerBar: Int,
    barCount: Int,
    pixelsPerBeat: Float,
    height: Float,
    visibleFromX: Float = 0f,
    visibleToX: Float = Float.POSITIVE_INFINITY,
) {
    if (beatsPerBar < 1 || barCount < 0 || !pixelsPerBeat.isFinite() || pixelsPerBeat <= 0f) return
    val totalBeats = barCount * beatsPerBar
    val firstBeat = if (visibleToX.isInfinite()) {
        0
    } else {
        (visibleFromX / pixelsPerBeat).toInt().coerceIn(0, totalBeats)
    }
    val lastBeat = if (visibleToX.isInfinite()) {
        totalBeats
    } else {
        ceil(visibleToX / pixelsPerBeat).toInt().coerceIn(firstBeat, totalBeats)
    }
    for (beat in firstBeat..lastBeat) {
        val x = beat * pixelsPerBeat
        if (x < visibleFromX - pixelsPerBeat || x > visibleToX + pixelsPerBeat) continue
        val isBar = beat % beatsPerBar == 0
        drawLine(
            color = if (isBar) StudioColors.BarLine else StudioColors.Border,
            start = Offset(x, 0f),
            end = Offset(x, height),
            strokeWidth = if (isBar) 2f else 1f,
        )
    }
}

/** Bar numbers of the ruler, drawn right behind the bar line they belong to.
 *  Only bars whose line falls inside `[visibleFromX, visibleToX]` are drawn. */
private fun DrawScope.drawBarNumbers(
    barCount: Int,
    pixelsPerBar: Float,
    offset: Float,
    paint: Paint,
    visibleFromX: Float = 0f,
    visibleToX: Float = Float.POSITIVE_INFINITY,
) {
    if (barCount < 0 || !pixelsPerBar.isFinite() || pixelsPerBar <= 0f) return
    val baseline = offset - paint.fontMetrics.ascent

    drawIntoCanvas { canvas ->
        val native = canvas.nativeCanvas
        val firstBar = if (visibleToX.isInfinite()) {
            0
        } else {
            ((visibleFromX - offset) / pixelsPerBar).toInt().coerceIn(0, barCount - 1).coerceAtLeast(0)
        }
        val lastBar = if (visibleToX.isInfinite()) {
            barCount - 1
        } else {
            ((visibleToX - offset) / pixelsPerBar).toInt().coerceIn(firstBar, barCount - 1)
        }
        for (bar in firstBar..lastBar) {
            native.drawText("${bar + 1}", bar * pixelsPerBar + offset, baseline, paint)
        }
    }
}

/**
 * Playhead head on the bar ruler.
 *
 * A small contrast triangle tops the vertical playhead line of the canvas below and
 * makes the scrubbing target findable at a glance, at every zoom level.
 */
private fun DrawScope.drawRulerPlayhead(
    x: Float,
    height: Float,
) {
    if (x < 0f || x > size.width) return

    // Thin vertical line down the ruler, aligned with the playhead line of the canvas.
    drawLine(
        color = StudioColors.TextPrimary,
        start = Offset(x, RulerHeadHeight),
        end = Offset(x, height),
        strokeWidth = 2f,
    )
    // The head: a filled triangle at the top edge of the ruler.
    val head = Path().apply {
        moveTo(x - RulerHeadHalfWidth, 0f)
        lineTo(x + RulerHeadHalfWidth, 0f)
        lineTo(x, RulerHeadHeight)
        close()
    }
    drawPath(head, color = StudioColors.Selection)
}

/**
 * Draws the peak envelope of a clip.
 *
 * The envelope is prepared outside the canvas (live peak meter while recording, exact
 * bins read from the WAV afterwards) and covers the whole source file, so a trim or a
 * split only cuts the drawn bin range instead of stretching the waveform. A silent clip
 * is a flat line in the middle.
 */
private fun DrawScope.drawClipWaveform(
    left: Float,
    top: Float,
    width: Float,
    height: Float,
    peaks: List<Float>,
    binRange: IntRange,
) {
    if (peaks.isEmpty() || binRange.isEmpty()) return

    val center = top + height / 2f
    val amplitude = height / 2f
    var loudest = 0f
    for (index in binRange) {
        loudest = max(loudest, peaks[index])
    }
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

    val binWidth = width / binRange.count()
    for (index in binRange) {
        val binAmplitude = peaks[index].coerceIn(0f, 1f) * amplitude
        val x = left + (index - binRange.first + 0.5f) * binWidth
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
