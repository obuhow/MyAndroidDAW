package com.daw.ui.components

import android.graphics.Paint
import android.graphics.Typeface
import android.os.SystemClock
import android.util.Log
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.drawscope.withTransform
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.daw.BuildConfig
import com.daw.ui.theme.StudioColors
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.roundToLong
import java.util.Locale

private const val MIN_MIDI = 0
private const val MAX_MIDI = 127
private const val KEY_COLUMN_DP = 56f
private const val KEY_STRIP_DP = 20f
private const val RULER_HEIGHT_DP = 30f
private const val DEFAULT_ROW_DP = 36f
private const val MIN_ROW_DP = 20f
private const val MAX_ROW_DP = 96f
private const val MIN_VISIBLE_SECONDS = 1f
private const val INSPECTOR_HEIGHT_DP = 54f
private const val HEADER_MAX_DP = 96f
private const val PINCH_AXIS_THRESHOLD = 0.08f

private val InTuneColor = Color(0xFF30D158)
private val SlightlyOffColor = Color(0xFFFFD60A)
private val OffColor = Color(0xFFFF453A)
private val Accent = Color(0xFF8AB4F8)

private fun midiToNoteName(midi: Int): String {
    val names = arrayOf("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
    val safe = midi.coerceIn(MIN_MIDI, MAX_MIDI)
    return "${names[safe % 12]}${safe / 12 - 1}"
}

private fun midiToFreqHz(midiNote: Int): Float {
    if (midiNote < MIN_MIDI || midiNote > MAX_MIDI) return 0f
    return (440.0 * Math.pow(2.0, (midiNote - 69) / 12.0)).toFloat()
}

private fun isBlackKey(midi: Int): Boolean = midi % 12 in setOf(1, 3, 6, 8, 10)

private fun curveColor(cents: Float): Color = when {
    abs(cents) <= 15f -> InTuneColor
    abs(cents) <= 35f -> SlightlyOffColor
    else -> OffColor
}

/** H2: neutral below 50 %, yellow 50–79 %, green from 80 %. */
private fun percentColor(percent: Int): Color = when {
    percent >= 80 -> InTuneColor
    percent >= 50 -> SlightlyOffColor
    else -> StudioColors.TextPrimary
}

private class PitchPaths(
    val green: Path,
    val yellow: Path,
    val red: Path,
    val pointCount: Int,
    val minX: Float,
    val maxX: Float,
    val minY: Float,
    val maxY: Float,
)

private fun buildPitchPaths(
    frames: List<PitchFrame>,
    pxPerSample: Float,
    rowHeightPx: Float,
    minNote: Int,
    maxNote: Int,
    hopSize: Long,
): PitchPaths {
    val paths = arrayOf(Path(), Path(), Path())
    val safePx = pxPerSample.coerceAtLeast(1e-9f)
    val maxGap = hopSize.coerceAtLeast(1L) * safePx * 4f
    val maxPitchJump = 6f // semitones: larger jumps start a new segment
    val prevXByColor = FloatArray(3) { Float.NaN }
    val prevMidiByColor = FloatArray(3) { Float.NaN }
    val hasPrevByColor = BooleanArray(3)
    var pointCount = 0
    var minX = Float.POSITIVE_INFINITY
    var maxX = Float.NEGATIVE_INFINITY
    var minY = Float.POSITIVE_INFINITY
    var maxY = Float.NEGATIVE_INFINITY
    // The caller sorts by frameIndex; the confidence gate and note range break segments.
    for (f in frames) {
        if (!f.voiced || f.midiNote < minNote || f.midiNote > maxNote) {
            for (i in 0..2) hasPrevByColor[i] = false
            continue
        }
        val x = PitchGeometry.frameX(f.frameIndex, safePx)
        val midiFloat = f.midiNote + f.cents / 100f
        val y = PitchGeometry.midiY(midiFloat, maxNote, rowHeightPx)
        val colorIndex = when (curveColor(f.cents)) {
            InTuneColor -> 0
            SlightlyOffColor -> 1
            else -> 2
        }
        val path = paths[colorIndex]
        val gapShort = hasPrevByColor[colorIndex] && (x - prevXByColor[colorIndex]) <= maxGap
        val pitchContinuous = hasPrevByColor[colorIndex] &&
            abs(midiFloat - prevMidiByColor[colorIndex]) <= maxPitchJump
        if (gapShort && pitchContinuous) {
            path.lineTo(x, y)
        } else {
            // moveTo then a zero-length line so the round cap paints a visible dot even
            // for an isolated frame or after a gap/octave jump.
            path.moveTo(x, y)
            path.lineTo(x, y)
        }
        prevXByColor[colorIndex] = x
        prevMidiByColor[colorIndex] = midiFloat
        hasPrevByColor[colorIndex] = true
        for (i in 0..2) if (i != colorIndex) hasPrevByColor[i] = false
        pointCount++
        if (x < minX) minX = x
        if (x > maxX) maxX = x
        if (y < minY) minY = y
        if (y > maxY) maxY = y
    }
    if (pointCount == 0) {
        minX = 0f
        maxX = 0f
        minY = 0f
        maxY = 0f
    }
    return PitchPaths(paths[0], paths[1], paths[2], pointCount, minX, maxX, minY, maxY)
}

@Composable
fun PitchRollSheet(
    clipName: String,
    packed: FloatArray?,
    loading: Boolean,
    error: String? = null,
    onRetryAnalysis: () -> Unit = {},
    algoLabel: String,
    onAlgoToggle: () -> Unit,
    onClose: () -> Unit,
    onReferenceTone: (Float) -> Unit,
    bpm: Float = 120f,
    beatsPerBar: Int = 4,
    clipStartFrame: Long = 0L,
    trimStartFrames: Long = 0L,
    clipLengthFrames: Long = 0L,
    wavPath: String? = null,
    sampleRate: Int = 48000,
    isPlaying: Boolean = false,
    playheadFrames: Long = 0L,
    onTogglePlayClip: (Long) -> Unit = {},
    onSeekToFrame: (Long) -> Unit = {},
    modifier: Modifier = Modifier,
) {
    val density = LocalDensity.current
    val (packedSr, packedHop, frames) = remember(packed) {
        if (packed != null) unpackPitch(packed) else Triple(48000f, 512f, emptyList())
    }
    val effectiveSr = if (packedSr > 1f) packedSr.toInt() else sampleRate.coerceAtLeast(1)
    val hopSize = packedHop.toLong().coerceAtLeast(1L)
    val timeline = remember(clipStartFrame, trimStartFrames, hopSize, effectiveSr, bpm, beatsPerBar) {
        PitchTimeline(
            clipStartFrame = clipStartFrame,
            trimStartFrame = trimStartFrames,
            hopSize = hopSize.toInt(),
            sampleRate = effectiveSr,
            bpm = bpm.toDouble(),
            beatsPerBar = beatsPerBar,
        )
    }
    // P1: the trim is already consumed by the analyser slice (source = trim +
    // (playhead - clipStart)), so x = 0 is the clip's timeline position.
    val originFrame = PitchGeometry.clipOriginFrame(clipStartFrame, trimStartFrames)
    val isMpm = algoLabel == "MPM"

    // O3: the drawn curve uses every voiced frame, so the confidence filter can no
    // longer drop stable vowels inside a take. The algorithm-specific confidence
    // gate stays only for the summary (In-Tune %, mean deviation).
    val voicedFrames = remember(frames) {
        frames.filter { it.voiced && it.midiNote in 0..127 }.sortedBy { it.frameIndex }
    }
    val summary = remember(frames, isMpm) { summarizePitch(confidentPitchFrames(frames, isMpm)) }
    val meanAbsCents = remember(frames, isMpm) { meanAbsDeviationCents(frames, isMpm) }
    val rawVoicedCount = remember(frames) { frames.count { it.voiced } }
    // N1: robust vertical range around the median (2 %/98 % percentiles, ±3 padding).
    val robustRange = remember(voicedFrames) { robustPitchRange(voicedFrames) }
    // The roll shows the robust range directly; the ±3 headroom is already inside it.
    val clipMinNote = robustRange?.first ?: 60
    val clipMaxNote = robustRange?.last ?: 72
    val minNote = clipMinNote.coerceIn(MIN_MIDI, MAX_MIDI)
    val maxNote = clipMaxNote.coerceIn(minNote, MAX_MIDI)
    val noteCount = maxNote - minNote + 1
    val lastFrameIndex = frames.maxOfOrNull { it.frameIndex } ?: 0L
    val durationFrames = if (clipLengthFrames > 0L) {
        clipLengthFrames
    } else {
        (lastFrameIndex + hopSize).coerceAtLeast(hopSize)
    }
    val durationSeconds = durationFrames / effectiveSr.toDouble()

    val inTunePct = summary.inTunePct
    val startBarBeat = remember(timeline) { timeline.barBeatOf(0L) }
    val endBarBeat = timeline.barBeatOf((durationFrames - 1L).coerceAtLeast(0L))

    var secondsVisible by rememberSaveable { mutableStateOf(0f) } // 0 = fit to clip
    var scrollX by rememberSaveable { mutableStateOf(0f) }
    var scrollY by rememberSaveable { mutableStateOf(0f) }
    var rowHeightDp by rememberSaveable { mutableStateOf(DEFAULT_ROW_DP) }
    var viewportSize by remember { mutableStateOf(IntSize.Zero) }
    var highlightedMidi by remember { mutableStateOf<Int?>(null) }
    var selectedFrame by remember { mutableStateOf<PitchFrame?>(null) }
    var pinnedFrame by remember { mutableStateOf<PitchFrame?>(null) }
    var userInteracting by remember { mutableStateOf(false) }
    // P4: the inspector shows the pinned frame, else the tapped one, else the frame under
    // the playhead, so the characteristics are filled whenever a frame exists there.
    val playheadFrame = remember(voicedFrames, playheadFrames, originFrame, effectiveSr, durationFrames) {
        if (playheadFrames !in originFrame..(originFrame + durationFrames) || voicedFrames.isEmpty()) null else {
            val offset = (playheadFrames - originFrame).coerceAtLeast(0L)
            voicedFrames.minByOrNull { abs(it.frameIndex - offset) }
        }
    }
    val inspectorFrame = pinnedFrame ?: selectedFrame ?: playheadFrame
    val inspectorPinned = pinnedFrame != null

    LaunchedEffect(highlightedMidi) {
        if (highlightedMidi != null) {
            kotlinx.coroutines.delay(450)
            highlightedMidi = null
        }
    }

    val vpWidth = viewportSize.width.toFloat().takeIf { it > 0f } ?: 1f
    val vpHeight = viewportSize.height.toFloat().takeIf { it > 0f } ?: 1f
    val fitVisibleSeconds = max(MIN_VISIBLE_SECONDS, durationSeconds.toFloat())
    val visibleSeconds = if (secondsVisible > 0f) {
        secondsVisible.coerceAtMost(fitVisibleSeconds)
    } else {
        fitVisibleSeconds
    }
    // I1: single scale for ruler, grid, curve and playhead.
    // pxPerSecond is computed once here and passed to PitchRuler;
    // pxPerSample = pxPerSecond / sampleRate is used by buildPitchPaths and
    // the playhead. All x-coordinates come from PitchGeometry helpers.
    val pxPerSecond = if (visibleSeconds > 0f) vpWidth / visibleSeconds else 1f
    val pxPerSample = pxPerSecond / effectiveSr
    // J3: playhead position from shared helper — same scale as ruler/grid/curve.
    val playheadContentX = PitchGeometry.playheadContentX(
        playheadFrames, originFrame, effectiveSr, pxPerSecond,
    )
    val playheadOnScreenX = PitchGeometry.screenX(playheadContentX, scrollX)
    val playheadInClip = playheadFrames in originFrame..(originFrame + durationFrames)

    val rowHeightPx = with(density) { rowHeightDp.dp.toPx() }
    val canvasHeightPx = noteCount * rowHeightPx

    fun maxScrollXFor(px: Float): Float = (durationSeconds.toFloat() * px - vpWidth).coerceAtLeast(0f)
    fun maxScrollYFor(rowDp: Float): Float =
        (noteCount * rowDp * density.density - vpHeight).coerceAtLeast(0f)

    val maxScrollX = maxScrollXFor(pxPerSecond)
    val maxScrollY = maxScrollYFor(rowHeightDp)

    LaunchedEffect(maxScrollX) { scrollX = scrollX.coerceIn(0f, maxScrollX) }
    LaunchedEffect(maxScrollY) { scrollY = scrollY.coerceIn(0f, maxScrollY) }
    LaunchedEffect(secondsVisible, fitVisibleSeconds) {
        if (secondsVisible > fitVisibleSeconds) secondsVisible = fitVisibleSeconds
    }
    LaunchedEffect(packed, viewportSize) {
        // N2: on clip open / algorithm change the new result is framed automatically —
        // the whole clip fits horizontally and the note range is centered vertically,
        // so the curve starts centered and is never cut off at the edges.
        if (viewportSize.height > 0 && packed != null) {
            secondsVisible = 0f
            scrollX = 0f
            val rowPx = rowHeightDp * density.density
            val centerNote = (clipMinNote + clipMaxNote) / 2f
            scrollY = ((maxNote - centerNote + 0.5f) * rowPx - vpHeight / 2f)
                .coerceIn(0f, maxScrollYFor(rowHeightDp))
            if (playheadInClip) {
                scrollX = PitchGeometry.followScrollX(
                    playheadContentX, 0f, vpWidth, maxScrollXFor(pxPerSecond),
                )
            }
        }
    }

    fun applyTimeZoom(scale: Float, anchorX: Float) {
        val old = visibleSeconds
        val next = (old / scale).coerceIn(MIN_VISIBLE_SECONDS, fitVisibleSeconds)
        if (abs(next - old) < 1e-4f) return
        val oldPx = vpWidth / old
        val anchorSec = (scrollX + anchorX) / oldPx
        val nextPx = vpWidth / next
        secondsVisible = next
        scrollX = (anchorSec * nextPx - anchorX).coerceIn(0f, maxScrollXFor(nextPx))
    }

    fun applyRowZoom(scale: Float, anchorY: Float) {
        val next = (rowHeightDp * scale).coerceIn(MIN_ROW_DP, MAX_ROW_DP)
        if (abs(next - rowHeightDp) < 0.01f) return
        val oldRowPx = rowHeightDp * density.density
        val anchorNote = (scrollY + anchorY) / oldRowPx
        val nextRowPx = next * density.density
        scrollY = (anchorNote * nextRowPx - anchorY).coerceIn(0f, maxScrollYFor(next))
        rowHeightDp = next
    }

    fun resetView() {
        secondsVisible = 0f
        scrollX = 0f
        rowHeightDp = DEFAULT_ROW_DP
        val rowPx = DEFAULT_ROW_DP * density.density
        val centerNote = (clipMinNote + clipMaxNote) / 2f
        scrollY = ((maxNote - centerNote + 0.5f) * rowPx - vpHeight / 2f)
            .coerceIn(0f, maxScrollYFor(DEFAULT_ROW_DP))
    }

    fun nearestFrameAt(position: Offset): PitchFrame? {
        val contentX = scrollX + position.x
        val sampleAtTap = (contentX / pxPerSample).roundToLong()
        val tolerance = (effectiveSr * 0.15).roundToLong().coerceAtLeast(1L)
        return voicedFrames
            .filter { abs(it.frameIndex - sampleAtTap) <= tolerance }
            .minByOrNull { abs(it.frameIndex - sampleAtTap) }
    }

    fun tappedMidiAt(position: Offset): Int {
        val contentY = scrollY + position.y
        return (maxNote - contentY / rowHeightPx + 0.5f)
            .roundToInt().coerceIn(minNote, maxNote)
    }

    fun handleTap(position: Offset) {
        val nearest = nearestFrameAt(position)
        selectedFrame = nearest
        pinnedFrame = null
        onReferenceTone(midiToFreqHz(nearest?.midiNote ?: tappedMidiAt(position)))
    }

    /** Seek the playhead to the transport frame under the given screen position. */
    fun seekToPosition(screenX: Float) {
        val contentX = scrollX + screenX
        val frame = PitchGeometry.contentXToFrame(contentX, originFrame, effectiveSr, pxPerSecond)
        onSeekToFrame(frame.coerceIn(0L..(originFrame + durationFrames)))
    }

    fun handleLongPress(position: Offset) {
        val nearest = nearestFrameAt(position) ?: return
        selectedFrame = nearest
        pinnedFrame = nearest
        onReferenceTone(midiToFreqHz(nearest.midiNote))
    }

    val currentTap by rememberUpdatedState<(Offset) -> Unit> { handleTap(it) }
    val currentLongPress by rememberUpdatedState<(Offset) -> Unit> { handleLongPress(it) }
    val currentReset by rememberUpdatedState { resetView() }
    val currentTimeZoom by rememberUpdatedState<(Float, Float) -> Unit> { s, a -> applyTimeZoom(s, a) }
    val currentRowZoom by rememberUpdatedState<(Float, Float) -> Unit> { s, a -> applyRowZoom(s, a) }
    val currentMaxScrollX by rememberUpdatedState(maxScrollX)
    val currentMaxScrollY by rememberUpdatedState(maxScrollY)

    val curveStroke = remember(density) {
        Stroke(
            width = with(density) { 3.dp.toPx() },
            cap = StrokeCap.Round,
            join = StrokeJoin.Round,
        )
    }
    val pitchPaths = remember(voicedFrames, pxPerSample, rowHeightPx, minNote, maxNote, hopSize) {
        buildPitchPaths(voicedFrames, pxPerSample, rowHeightPx, minNote, maxNote, hopSize)
    }

    if (BuildConfig.DEBUG) {
        // P7: one line per clip and algorithm — total / voiced / above the gate.
        LaunchedEffect(frames, wavPath, algoLabel) {
            val threshold = confidenceThresholdFor(isMpm)
            val voiced = frames.count { it.voiced && it.midiNote in 0..127 }
            val confident = frames.count { it.voiced && it.midiNote in 0..127 && it.confidence >= threshold }
            Log.d(
                "PitchRollStats",
                "clip=${wavPath.orEmpty().substringAfterLast('/')} algo=$algoLabel " +
                    "frames=${frames.size} voiced=$voiced confident=$confident " +
                    "(>=${threshold}) meanAbs=${"%.1f".format(Locale.US, meanAbsCents)}¢",
            )
        }
        LaunchedEffect(frames, pxPerSample, rowHeightPx, viewportSize, algoLabel) {
            val visible = PitchGeometry.visibleFrameRange(scrollX, vpWidth, pxPerSample)
            val firstVoiced = voicedFrames.firstOrNull()
            val lastVoiced = voicedFrames.lastOrNull()
            Log.d(
                "PitchRoll",
                formatPitchRollLog(
                    PitchRollLogData(
                        wavPath = wavPath,
                        algo = algoLabel,
                        frameCount = frames.size,
                        voicedCount = rawVoicedCount,
                        sampleRate = effectiveSr,
                        hopSize = hopSize,
                        trimStartFrames = trimStartFrames,
                        lengthFrames = clipLengthFrames,
                        voicedMinMidi = voicedFrames.minOfOrNull { it.midiNote },
                        voicedMaxMidi = voicedFrames.maxOfOrNull { it.midiNote },
                        clipSeconds = durationSeconds,
                        startBar = startBarBeat,
                        endBar = endBarBeat,
                        visibleFirstFrame = visible.first,
                        visibleLastFrame = visible.last,
                        firstVoicedX = firstVoiced?.let {
                            PitchGeometry.frameX(it.frameIndex, pxPerSample)
                        },
                        lastVoicedX = lastVoiced?.let {
                            PitchGeometry.frameX(it.frameIndex, pxPerSample)
                        },
                        pathPointCount = pitchPaths.pointCount,
                        pathMinX = pitchPaths.minX,
                        pathMaxX = pitchPaths.maxX,
                        canvasWidth = viewportSize.width,
                        canvasHeight = viewportSize.height,
                    ),
                ),
            )
        }
    }

    // P1: the playhead is framed when the sheet opens (or the result arrives) and is
    // followed while the transport runs. A stopped transport outside the clip never
    // moves the window; the user's gesture always wins.
    LaunchedEffect(packed, vpWidth, playheadInClip, isPlaying) {
        if (userInteracting || vpWidth <= 1f || !playheadInClip) return@LaunchedEffect
        val limit = maxScrollXFor(pxPerSecond)
        val next = PitchGeometry.followScrollX(playheadContentX, scrollX, vpWidth, limit)
        if (next != scrollX) scrollX = next
    }
    LaunchedEffect(playheadFrames, pxPerSecond) {
        if (!isPlaying || userInteracting || vpWidth <= 1f) return@LaunchedEffect
        val limit = maxScrollXFor(pxPerSecond)
        val next = PitchGeometry.followScrollX(playheadContentX, scrollX, vpWidth, limit)
        if (next != scrollX) scrollX = next
    }

    val canvasGesture = Modifier.pointerInput(Unit) {
        var lastTapTime = 0L
        var lastTapPosition = Offset.Zero
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false)
            userInteracting = true
            var drag = Offset.Zero
            var pastSlop = false
            var zooming = false
            var longPressed = false
            var seeking = false
            var pinchActive = false
            var pinchBaseDx = 1f
            var pinchBaseDy = 1f
            var appliedTimeScale = 1f
            var appliedRowScale = 1f
            var residualX = 0f
            var residualY = 0f
            val downTime = down.uptimeMillis
            val longPressDeadline = downTime + viewConfiguration.longPressTimeoutMillis
            while (true) {
                // A stationary finger produces no pointer events, so long-press has to be
                // driven by a deadline instead of waiting for the next move. Recomputing
                // the remaining time on every event also stops jitter from resetting it.
                val canLongPress = !zooming && !pastSlop && !longPressed
                val event = if (canLongPress) {
                    val remaining = longPressDeadline - SystemClock.uptimeMillis()
                    if (remaining <= 0L) {
                        longPressed = true
                        currentLongPress(down.position)
                        continue
                    }
                    withTimeoutOrNull(remaining) { awaitPointerEvent() }
                } else {
                    awaitPointerEvent()
                }
                if (event == null) {
                    longPressed = true
                    currentLongPress(down.position)
                    continue
                }
                val pressed = event.changes.filter { it.pressed }
                if (pressed.isEmpty()) {
                    val upTime = event.changes.maxOfOrNull { it.uptimeMillis } ?: downTime
                    if (seeking) {
                        // Final seek position on finger-up
                        seekToPosition(event.changes.first().position.x)
                    } else if (!zooming && !pastSlop && !longPressed) {
                        if (upTime - downTime >= viewConfiguration.longPressTimeoutMillis) {
                            currentLongPress(down.position)
                        } else {
                            val isDoubleTap = lastTapTime > 0L &&
                                upTime - lastTapTime <= viewConfiguration.doubleTapTimeoutMillis &&
                                (down.position - lastTapPosition).getDistance() <=
                                viewConfiguration.touchSlop * 2f
                            if (isDoubleTap) {
                                lastTapTime = 0L
                                currentReset()
                            } else {
                                lastTapTime = upTime
                                lastTapPosition = down.position
                                currentTap(down.position)
                            }
                        }
                    }
                    break
                }

                if (pressed.size >= 2) {
                    // Two fingers always mean zoom; one-finger scroll and long-press are off.
                    zooming = true
                    val a = pressed[0]
                    val b = pressed[1]
                    val centroid = (a.position + b.position) * 0.5f
                    val previousCentroid = (a.previousPosition + b.previousPosition) * 0.5f
                    val pan = centroid - previousCentroid
                    if (pan.getDistance() > 0.5f) {
                        scrollX = (scrollX - pan.x).coerceIn(0f, currentMaxScrollX)
                        scrollY = (scrollY - pan.y).coerceIn(0f, currentMaxScrollY)
                    }
                    val dx = abs(b.position.x - a.position.x).coerceAtLeast(1f)
                    val dy = abs(b.position.y - a.position.y).coerceAtLeast(1f)
                    if (!pinchActive) {
                        pinchActive = true
                        pinchBaseDx = dx
                        pinchBaseDy = dy
                        appliedTimeScale = 1f
                        appliedRowScale = 1f
                    } else {
                        val targetTime = dx / pinchBaseDx
                        if (abs(targetTime / appliedTimeScale - 1f) > PINCH_AXIS_THRESHOLD) {
                            currentTimeZoom(targetTime / appliedTimeScale, centroid.x)
                            appliedTimeScale = targetTime
                        }
                        val targetRow = dy / pinchBaseDy
                        if (abs(targetRow / appliedRowScale - 1f) > PINCH_AXIS_THRESHOLD) {
                            currentRowZoom(targetRow / appliedRowScale, centroid.y)
                            appliedRowScale = targetRow
                        }
                    }
                    event.changes.forEach { it.consume() }
                    continue
                }

                val change = pressed.first()
                if (zooming || longPressed) {
                    // After a long press the gesture belongs to the pinned inspector, not
                    // to scrolling; keep consuming so the parent sheet does not move.
                    change.consume()
                    continue
                }
                val delta = change.position - change.previousPosition
                drag += delta
                if (!pastSlop && drag.getDistance() > viewConfiguration.touchSlop) {
                    pastSlop = true
                    // Horizontal movement past slop → seek mode
                    if (abs(drag.x) > abs(drag.y)) {
                        seeking = true
                    }
                }
                if (pastSlop && seeking) {
                    // Seek: update playhead on every horizontal move
                    seekToPosition(change.position.x)
                    change.consume()
                } else if (pastSlop) {
                    residualX += delta.x
                    residualY += delta.y
                    val axisGate = viewConfiguration.touchSlop * PINCH_AXIS_THRESHOLD
                    if (abs(residualX) >= axisGate) {
                        scrollX = (scrollX - residualX).coerceIn(0f, currentMaxScrollX)
                        residualX = 0f
                    }
                    if (abs(residualY) >= axisGate) {
                        scrollY = (scrollY - residualY).coerceIn(0f, currentMaxScrollY)
                        residualY = 0f
                    }
                    change.consume()
                }
            }
            userInteracting = false
        }
    }

    Surface(color = StudioColors.Canvas, modifier = modifier.fillMaxSize()) {
        Column(modifier = Modifier.fillMaxSize().background(StudioColors.Canvas)) {
            // P2: a fixed header of at most two rows, never taller than 96 dp. Row 1 is
            // the hit-rate figure with the clip range and the mean deviation; row 2 holds
            // the legend and the controls (algorithm, Play, −, +, close).
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(max = HEADER_MAX_DP.dp)
                    .background(StudioColors.SurfaceElevated)
                    .padding(horizontal = 12.dp, vertical = 4.dp),
                verticalArrangement = Arrangement.Center,
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        text = when {
                            error != null -> "Err"
                            loading -> "…"
                            summary.hasData -> "$inTunePct%"
                            else -> "—"
                        },
                        color = when {
                            error != null -> OffColor
                            summary.hasData -> percentColor(inTunePct)
                            else -> StudioColors.TextMuted
                        },
                        fontSize = 34.sp,
                        fontWeight = FontWeight.Bold,
                        maxLines = 1,
                        modifier = Modifier.testTag("pitch_intune_percent"),
                    )
                    Spacer(Modifier.width(10.dp))
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            text = "$clipName · " + if (summary.hasData) {
                                "Range ${midiToNoteName(clipMinNote)} – ${midiToNoteName(clipMaxNote)}"
                            } else {
                                "Range —"
                            },
                            color = StudioColors.TextPrimary,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.SemiBold,
                            fontFamily = FontFamily.Monospace,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                        Text(
                            text = if (error != null) {
                                "Analysis error"
                            } else if (loading) {
                                "Analyzing clip…"
                            } else if (summary.hasData) {
                                meanDeviationText(meanAbsCents)
                            } else {
                                "No data"
                            },
                            color = if (error != null) OffColor else StudioColors.TextMuted,
                            fontSize = 12.sp,
                            fontFamily = FontFamily.Monospace,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier.weight(1f),
                    ) {
                        LegendItem(InTuneColor, "±15¢", Modifier.testTag("pitch_legend_in_tune"))
                        LegendItem(SlightlyOffColor, "±35¢", Modifier.testTag("pitch_legend_slightly"))
                        LegendItem(OffColor, ">35¢", Modifier.testTag("pitch_legend_off"))
                    }
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        AlgoToggle(isMpm = isMpm, onAlgoToggle = onAlgoToggle)
                        HeaderButton(
                            text = if (isPlaying) "Stop" else "Play",
                            active = isPlaying,
                            testTag = "pitch_play_button",
                            onClick = { onTogglePlayClip(clipStartFrame) },
                        )
                        HeaderButton(
                            text = "−",
                            enabled = visibleSeconds < fitVisibleSeconds - 1e-3f,
                            testTag = "pitch_zoom_out",
                            onClick = { applyTimeZoom(1f / 1.25f, zoomAnchor(playheadOnScreenX, vpWidth)) },
                        )
                        HeaderButton(
                            text = "+",
                            enabled = visibleSeconds > MIN_VISIBLE_SECONDS + 1e-3f,
                            testTag = "pitch_zoom_in",
                            onClick = { applyTimeZoom(1.25f, zoomAnchor(playheadOnScreenX, vpWidth)) },
                        )
                        HeaderButton(text = "X", testTag = "pitch_close", onClick = onClose)
                    }
                }
            }

            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(1.dp)
                    .background(StudioColors.Border),
            )

            // D2: 56 dp key column, canvas fills the rest, horizontal scroll is shared
            // with the ruler; only the canvas owns vertical scrolling.
            Row(modifier = Modifier.fillMaxWidth().weight(1f)) {
                Column(
                    modifier = Modifier
                        .width(KEY_COLUMN_DP.dp)
                        .fillMaxHeight()
                        .background(Color(0xFF161920)),
                ) {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(RULER_HEIGHT_DP.dp)
                            .background(StudioColors.Surface),
                    )
                    Box(modifier = Modifier.weight(1f).fillMaxWidth().clipToBounds()) {
                        Column(modifier = Modifier.offset { IntOffset(0, -scrollY.roundToInt()) }) {
                            for (m in maxNote downTo minNote) {
                                val black = isBlackKey(m)
                                val highlighted = highlightedMidi == m
                                // H4: the key column is a dark strip. Black keys are a
                                // darker row fill, white keys stay dark too; white is
                                // reserved for the reference-tone row highlight.
                                val rowColor = when {
                                    highlighted -> Color(0xFFE8EAED)
                                    black -> Color(0xFF0F1115)
                                    else -> Color(0xFF181A1F)
                                }
                                val stripColor = when {
                                    highlighted -> Color(0xFFE8EAED)
                                    black -> Color(0xFF08090B)
                                    else -> Color(0xFF1F2229)
                                }
                                val labelColor = when {
                                    highlighted -> Color(0xFF0F1115)
                                    m % 12 == 0 -> Color(0xFFE8ECF2)
                                    else -> StudioColors.TextMuted
                                }
                                Row(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .height(rowHeightDp.dp)
                                        .background(rowColor),
                                ) {
                                    Box(
                                        modifier = Modifier
                                            .width(KEY_STRIP_DP.dp)
                                            .fillMaxHeight()
                                            .background(stripColor)
                                            .clickable {
                                                highlightedMidi = m
                                                onReferenceTone(midiToFreqHz(m))
                                            },
                                    )
                                    Box(
                                        modifier = Modifier
                                            .weight(1f)
                                            .fillMaxHeight()
                                            .clickable {
                                                highlightedMidi = m
                                                onReferenceTone(midiToFreqHz(m))
                                            },
                                        contentAlignment = Alignment.CenterStart,
                                    ) {
                                        Text(
                                            text = midiToNoteName(m),
                                            color = labelColor,
                                            fontSize = 11.sp,
                                            fontFamily = FontFamily.Monospace,
                                            fontWeight = if (m % 12 == 0) FontWeight.Bold else FontWeight.Normal,
                                            modifier = Modifier.padding(start = 6.dp),
                                        )
                                    }
                                }
                            }
                        }
                    }
                }

                Column(modifier = Modifier.weight(1f).fillMaxHeight()) {
                    PitchRuler(
                        timeline = timeline,
                        originFrame = originFrame,
                        pxPerSecond = pxPerSecond,
                        scrollX = scrollX,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(RULER_HEIGHT_DP.dp)
                            .background(StudioColors.Surface),
                    )
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .fillMaxWidth()
                            .clipToBounds()
                            .onSizeChanged { viewportSize = it }
                            .testTag("pitch_roll_canvas")
                            .then(canvasGesture),
                    ) {
                        Canvas(modifier = Modifier.fillMaxSize()) {
                            val sx = scrollX
                            val sy = scrollY

                            // Semitone rows.
                            for (m in minNote..maxNote) {
                                val y = (maxNote - m + 0.5f) * rowHeightPx - sy
                                if (y < -2f || y > size.height + 2f) continue
                                val bar = m % 12 == 0
                                drawLine(
                                    color = if (bar) Color(0xFF434957) else Color(0xFF2E323C),
                                    start = Offset(0f, y),
                                    end = Offset(size.width, y),
                                    strokeWidth = if (bar) 1.5f else 1f,
                                )
                            }

                            // Bar/beat grid aligned to the absolute timeline (I1, I4).
                            // Uses PitchGeometry.visibleBeatRange / beatX — the same
                            // formula as PitchRuler and the unit tests.
                            val originSec = originFrame / effectiveSr.toDouble()
                            val secPerBeat = (timeline.framesPerBeat / effectiveSr)
                                .takeIf { it.isFinite() && it > 0.0 } ?: 1.0
                            val beatRange = PitchGeometry.visibleBeatRange(
                                scrollX = sx,
                                viewportWidthPx = size.width,
                                pxPerSecond = pxPerSecond,
                                secPerBeat = secPerBeat,
                                originSec = originSec,
                            )
                            for (beat in beatRange) {
                                val x = PitchGeometry.screenX(
                                    PitchGeometry.beatX(beat, secPerBeat, originSec, pxPerSecond),
                                    sx,
                                )
                                if (x < -4f || x > size.width + 4f) continue
                                val isBar = beat % beatsPerBar == 0L
                                drawLine(
                                    color = if (isBar) {
                                        StudioColors.BarLine.copy(alpha = 0.8f)
                                    } else {
                                        StudioColors.Border.copy(alpha = 0.5f)
                                    },
                                    start = Offset(x, 0f),
                                    end = Offset(x, size.height),
                                    strokeWidth = if (isBar) 1.5f else 1f,
                                )
                            }

                            // Cached pitch paths (built outside the draw pass).
                            withTransform({ translate(-sx, -sy) }) {
                                drawPath(pitchPaths.green, InTuneColor, style = curveStroke)
                                drawPath(pitchPaths.yellow, SlightlyOffColor, style = curveStroke)
                                drawPath(pitchPaths.red, OffColor, style = curveStroke)
                                // Isolated frames are already painted as round-capped dots by the
                                // moveTo+lineTo segments above, so no extra per-frame circles.

                                inspectorFrame?.let { sf ->
                                    if (sf.voiced && sf.midiNote in minNote..maxNote) {
                                        val x = PitchGeometry.frameX(sf.frameIndex, pxPerSample)
                                        val midiFloat = sf.midiNote + sf.cents / 100f
                                        val y = PitchGeometry.midiY(midiFloat, maxNote, rowHeightPx)
                                        drawLine(
                                            Accent,
                                            Offset(x, 0f),
                                            Offset(x, canvasHeightPx),
                                            strokeWidth = 2f,
                                        )
                                        drawCircle(Accent, radius = 6f, center = Offset(x, y))
                                        drawCircle(Color(0xFF121316), radius = 3f, center = Offset(x, y))
                                    }
                                }

                                if (playheadInClip) {
                                    // J3: use shared helper for playhead content-x.
                                    val x = PitchGeometry.playheadContentX(
                                        playheadFrames, originFrame, effectiveSr, pxPerSecond,
                                    ).coerceIn(
                                        1f,
                                        (durationSeconds.toFloat() * pxPerSecond - 1f)
                                            .coerceAtLeast(1f),
                                    )
                                    drawLine(
                                        Accent,
                                        Offset(x, 0f),
                                        Offset(x, canvasHeightPx),
                                        strokeWidth = 2f,
                                    )
                                }
                            }
                        }

                        // M4: state overlays on top of the canvas. Loading, empty and
                        // error are centered and independent of result arrival timing.
                        when {
                            loading -> Column(
                                modifier = Modifier.fillMaxSize(),
                                horizontalAlignment = Alignment.CenterHorizontally,
                                verticalArrangement = Arrangement.Center,
                            ) {
                                CircularProgressIndicator(
                                    modifier = Modifier.size(24.dp),
                                    strokeWidth = 2.dp,
                                    color = Accent,
                                )
                                Spacer(Modifier.height(10.dp))
                                Text(
                                    text = "Analyzing clip…",
                                    color = StudioColors.TextMuted,
                                    fontSize = 14.sp,
                                    textAlign = TextAlign.Center,
                                )
                            }
                            error != null -> Column(
                                modifier = Modifier.fillMaxSize(),
                                horizontalAlignment = Alignment.CenterHorizontally,
                                verticalArrangement = Arrangement.Center,
                            ) {
                                Text(
                                    text = "Could not analyze the clip",
                                    color = OffColor,
                                    fontSize = 14.sp,
                                    textAlign = TextAlign.Center,
                                )
                                Text(
                                    text = error,
                                    color = StudioColors.TextMuted,
                                    fontSize = 12.sp,
                                    maxLines = 2,
                                    textAlign = TextAlign.Center,
                                )
                                Spacer(Modifier.height(12.dp))
                                Button(
                                    onClick = onRetryAnalysis,
                                    modifier = Modifier.testTag("pitch_retry_button"),
                                ) {
                                    Text(text = "Retry")
                                }
                            }
                            packed == null || voicedFrames.isEmpty() -> Text(
                                text = "No data",
                                color = StudioColors.TextMuted,
                                fontSize = 14.sp,
                                modifier = Modifier.align(Alignment.Center),
                            )
                        }
                    }
                }
            }

            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(1.dp)
                    .background(StudioColors.Border),
            )
            InspectorBar(
                frame = inspectorFrame,
                timeline = timeline,
                pinned = inspectorPinned,
                summary = summary,
                inTunePct = inTunePct,
                meanAbsCents = meanAbsCents,
                sampleRate = effectiveSr,
                clipMinNote = clipMinNote,
                clipMaxNote = clipMaxNote,
                startBar = startBarBeat,
                endBar = endBarBeat,
                onClose = {
                    selectedFrame = null
                    pinnedFrame = null
                },
            )
        }
    }
}

private fun zoomAnchor(playheadX: Float, viewportWidth: Float): Float =
    if (playheadX in 0f..viewportWidth) playheadX else viewportWidth / 2f

@Composable
private fun LegendItem(color: Color, label: String, modifier: Modifier = Modifier) {
    Row(
        modifier = modifier,
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        Box(modifier = Modifier.size(12.dp).background(color, CircleShape))
        Text(text = label, color = StudioColors.TextMuted, fontSize = 12.sp)
    }
}

@Composable
private fun AlgoToggle(isMpm: Boolean, onAlgoToggle: () -> Unit) {
    Row(modifier = Modifier.testTag("pitch_algo_toggle")) {
        Surface(
            onClick = { if (!isMpm) onAlgoToggle() },
            shape = RoundedCornerShape(topStart = 10.dp, bottomStart = 10.dp),
            color = if (isMpm) Accent else Color(0xFF252830),
        ) {
            Text(
                text = "MPM (Vocal)",
                color = if (isMpm) Color(0xFF0F1115) else Color(0xFF8E94A0),
                modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                fontSize = 13.sp,
                fontWeight = if (isMpm) FontWeight.Bold else FontWeight.Normal,
            )
        }
        Surface(
            onClick = { if (isMpm) onAlgoToggle() },
            shape = RoundedCornerShape(topEnd = 10.dp, bottomEnd = 10.dp),
            color = if (!isMpm) Accent else Color(0xFF252830),
        ) {
            Text(
                text = "YIN (Clean)",
                color = if (!isMpm) Color(0xFF0F1115) else Color(0xFF8E94A0),
                modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                fontSize = 13.sp,
                fontWeight = if (!isMpm) FontWeight.Bold else FontWeight.Normal,
            )
        }
    }
}

@Composable
private fun HeaderButton(
    text: String,
    testTag: String,
    onClick: () -> Unit,
    enabled: Boolean = true,
    active: Boolean = false,
) {
    Surface(
        onClick = { if (enabled) onClick() },
        enabled = enabled,
        shape = RoundedCornerShape(10.dp),
        color = when {
            active -> Accent
            enabled -> StudioColors.Surface
            else -> StudioColors.Surface.copy(alpha = 0.35f)
        },
        modifier = Modifier.testTag(testTag),
    ) {
        Text(
            text = text,
            color = when {
                active -> Color(0xFF0F1115)
                enabled -> StudioColors.TextPrimary
                else -> StudioColors.TextMuted.copy(alpha = 0.5f)
            },
            modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp),
            fontSize = 15.sp,
            fontWeight = if (active) FontWeight.Bold else FontWeight.Normal,
        )
    }
}

@Composable
private fun InspectorBar(
    frame: PitchFrame?,
    timeline: PitchTimeline,
    pinned: Boolean,
    summary: PitchSummary,
    inTunePct: Int,
    meanAbsCents: Float,
    sampleRate: Int,
    clipMinNote: Int,
    clipMaxNote: Int,
    startBar: BarBeat,
    endBar: BarBeat,
    onClose: () -> Unit,
) {
    val bars = "Bars ${startBar.bar}.${startBar.beat} – ${endBar.bar}.${endBar.beat}"
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = INSPECTOR_HEIGHT_DP.dp)
            .background(StudioColors.SurfaceElevated)
            .padding(horizontal = 12.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (frame == null) {
            // H3: the characteristics panel is always populated, also without a selected
            // frame. The bar range moved here from the header (H1).
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    text = if (summary.hasData) {
                        "In-Tune $inTunePct% · Range ${midiToNoteName(clipMinNote)} – " +
                            "${midiToNoteName(clipMaxNote)} · Mean |dev| " +
                            "%.0f¢".format(Locale.US, meanAbsCents)
                    } else {
                        "In-Tune — · Range — · Mean —¢"
                    },
                    color = if (summary.hasData) StudioColors.TextPrimary else StudioColors.TextMuted,
                    fontSize = 14.sp,
                    fontFamily = FontFamily.Monospace,
                    maxLines = 1,
                )
                Text(
                    text = "$bars · Tap a note to inspect · long-press to pin",
                    color = StudioColors.TextMuted,
                    fontSize = 14.sp,
                    fontFamily = FontFamily.Monospace,
                    maxLines = 1,
                )
            }
        } else {
            val barBeat = timeline.barBeatOf(frame.frameIndex)
            Column(modifier = Modifier.weight(1f)) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    Text(
                        text = midiToNoteName(frame.midiNote),
                        color = curveColor(frame.cents),
                        fontSize = 18.sp,
                        fontWeight = FontWeight.Bold,
                        fontFamily = FontFamily.Monospace,
                    )
                    Text(
                        text = "MIDI ${frame.midiNote}",
                        color = StudioColors.TextPrimary,
                        fontSize = 14.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                    Text(
                        text = "${"%+.0f".format(Locale.US, frame.cents)}¢",
                        color = curveColor(frame.cents),
                        fontSize = 14.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                    if (pinned) {
                        Text(
                            text = "PINNED",
                            color = Accent,
                            fontSize = 14.sp,
                            fontWeight = FontWeight.Bold,
                        )
                    }
                }
                Text(
                    text = "${"%.1f".format(Locale.US, frame.freqHz)} Hz · " +
                        "${"%.0f".format(Locale.US, frame.confidence * 100)}% conf · " +
                        "Bar ${barBeat.bar}.${barBeat.beat} · " +
                        "${"%.2f".format(Locale.US, frame.frameIndex / sampleRate.coerceAtLeast(1).toDouble())} s in clip",
                    color = StudioColors.TextMuted,
                    fontSize = 14.sp,
                    fontFamily = FontFamily.Monospace,
                    maxLines = 1,
                )
            }
            Surface(
                onClick = onClose,
                shape = RoundedCornerShape(8.dp),
                color = StudioColors.Surface,
                modifier = Modifier.testTag("pitch_inspector_close"),
            ) {
                Text(
                    text = "Clear",
                    color = StudioColors.TextPrimary,
                    modifier = Modifier.padding(horizontal = 12.dp, vertical = 8.dp),
                    fontSize = 14.sp,
                )
            }
        }
    }
}

// P3: one label for both algorithms — mean absolute deviation over the frames that
// pass the algorithm's confidence gate, so +20¢ and −20¢ average to 20¢, not 0.
private fun meanDeviationText(meanAbsCents: Float): String =
    "mean |deviation| ${"%.0f".format(Locale.US, meanAbsCents)}¢"

// I2: ruler uses the same PitchGeometry helpers as the grid — single source of scale.
@Composable
private fun PitchRuler(
    timeline: PitchTimeline,
    originFrame: Long,
    pxPerSecond: Float,
    scrollX: Float,
    modifier: Modifier,
) {
    val paint = remember {
        Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.MONOSPACE }
    }
    Canvas(modifier) {
        val secPerBeat = (timeline.framesPerBeat / timeline.sampleRate)
            .takeIf { it.isFinite() && it > 0.0 } ?: 1.0
        val originSec = originFrame / timeline.sampleRate.toDouble()
        // Use shared helper — same formula as grid lines.
        val beatRange = PitchGeometry.visibleBeatRange(
            scrollX = scrollX,
            viewportWidthPx = size.width,
            pxPerSecond = pxPerSecond,
            secPerBeat = secPerBeat,
            originSec = originSec,
        )
        // I2: uniform bar labels with non-overlapping stride.
        val pxPerBar = (secPerBeat * timeline.beatsPerBar * pxPerSecond).toFloat()
        val stride = PitchGeometry.barLabelStride(pxPerBar)
        for (beat in beatRange) {
            val screenX = PitchGeometry.screenX(
                PitchGeometry.beatX(beat, secPerBeat, originSec, pxPerSecond),
                scrollX,
            )
            if (screenX < -4f || screenX > size.width + 4f) continue
            val isBar = beat % timeline.beatsPerBar == 0L
            drawLine(
                color = if (isBar) StudioColors.BarLine else StudioColors.Border,
                start = Offset(screenX, 0f),
                end = Offset(screenX, size.height),
                strokeWidth = if (isBar) 2f else 1f,
            )
            if (isBar) {
                val barNumber = beat / timeline.beatsPerBar
                // Only label every stride-th bar to avoid overlap.
                if (barNumber % stride == 0L) {
                    drawIntoCanvas { canvas ->
                        paint.color = StudioColors.TextMuted.toArgb()
                        paint.textSize = 11.sp.toPx()
                        canvas.nativeCanvas.drawText(
                            "${barNumber + 1}",
                            screenX + 4.dp.toPx(),
                            13.sp.toPx(),
                            paint,
                        )
                        // O1: the clip-local seconds are always visible under the bar
                        // number, on any clip — clamped at the clip start (0 s).
                        paint.textSize = 9.sp.toPx()
                        val barSec = (beat * secPerBeat - originSec).coerceAtLeast(0.0)
                        canvas.nativeCanvas.drawText(
                            "%.1f s".format(Locale.US, barSec),
                            screenX + 4.dp.toPx(),
                            26.sp.toPx(),
                            paint,
                        )
                    }
                }
            }
        }
    }
}
