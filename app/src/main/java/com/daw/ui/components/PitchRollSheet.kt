package com.daw.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.daw.ui.theme.StudioColors
import kotlinx.coroutines.delay
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.roundToInt
import kotlin.math.roundToLong

/**
 * Interactive Piano Roll sheet (Spec 013). Renders the pitch curve on a scrollable,
 * zoomable canvas with a note-key column, bar ruler and an inspector chip.
 *
 * Timing data (`bpm`, `beatsPerBar`, `clipStartFrame`, `sampleRate`) is supplied by the
 * caller so the ruler and vertical grid match the timeline.
 */
data class PitchFrame(
    val frameIndex: Long,
    val voiced: Boolean,
    val freqHz: Float,
    val midiNote: Int,
    val cents: Float,
    val confidence: Float,
)

fun unpackPitch(packed: FloatArray): Triple<Float, Float, List<PitchFrame>> {
    if (packed.size < 3) return Triple(48000f, 512f, emptyList())
    val sr = packed[0]
    val hop = packed[1]
    val count = packed[2].toInt()
    val frames = mutableListOf<PitchFrame>()
    var idx = 3
    for (i in 0 until count) {
        if (idx + 5 >= packed.size) break
        frames += PitchFrame(
            frameIndex = packed[idx].toLong(),
            voiced = packed[idx + 1] > 0.5f,
            freqHz = packed[idx + 2],
            midiNote = packed[idx + 3].toInt(),
            cents = packed[idx + 4],
            confidence = packed[idx + 5],
        )
        idx += 6
    }
    return Triple(sr, hop, frames)
}

private const val GLOBAL_MIN_NOTE = 36 // C2
private const val GLOBAL_MAX_NOTE = 84 // C6
private const val ROW_HEIGHT_DP = 22f
private const val KEY_STRIP_WIDTH_DP = 18f
private const val NOTE_LABEL_WIDTH_DP = 44f
private const val NOTE_COLUMN_WIDTH_DP = KEY_STRIP_WIDTH_DP + NOTE_LABEL_WIDTH_DP
private const val RULER_HEIGHT_DP = 24f

private fun midiToNoteName(midi: Int): String {
    val names = arrayOf("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
    val name = names[midi % 12]
    val octave = midi / 12 - 1
    return "$name$octave"
}

private fun midiToFreqHz(midiNote: Int): Float {
    if (midiNote < 0 || midiNote > 127) return 0f
    return (440.0 * Math.pow(2.0, (midiNote - 69) / 12.0)).toFloat()
}

private fun isBlackKey(midi: Int): Boolean = midi % 12 in setOf(1, 3, 6, 8, 10)

@Composable
fun PitchRollSheet(
    clipName: String,
    packed: FloatArray?,
    loading: Boolean,
    algoLabel: String,
    onAlgoToggle: () -> Unit,
    onClose: () -> Unit,
    onReferenceTone: (Float) -> Unit,
    bpm: Float = 120f,
    beatsPerBar: Int = 4,
    clipStartFrame: Long = 0L,
    sampleRate: Int = 48000,
    isPlaying: Boolean = false,
    playheadFrames: Long = 0L,
    onTogglePlayClip: (Long) -> Unit = {},
    modifier: Modifier = Modifier,
) {
    val density = LocalDensity.current
    val scope = rememberCoroutineScope()

    val (srPacked, hopPacked, frames) = remember(packed) {
        if (packed != null) unpackPitch(packed) else Triple(48000f, 512f, emptyList())
    }
    val safeSr = if (sampleRate > 0) sampleRate else srPacked.toInt().coerceAtLeast(1)
    val safeBpm = if (bpm > 1f) bpm.toDouble() else 120.0
    val safeBeatsPerBar = beatsPerBar.coerceAtLeast(1)
    val framesPerBeat = safeSr * 60.0 / safeBpm
    val framesPerBar = framesPerBeat * safeBeatsPerBar

    val voicedFrames = remember(frames) { frames.filter { it.voiced && it.midiNote in GLOBAL_MIN_NOTE..GLOBAL_MAX_NOTE } }
    val minNote = voicedFrames.minOfOrNull { it.midiNote } ?: 60
    val maxNote = voicedFrames.maxOfOrNull { it.midiNote } ?: 72
    val inTuneCount = voicedFrames.count { abs(it.cents) <= 15f }
    val inTunePct = if (voicedFrames.isNotEmpty()) inTuneCount * 100 / voicedFrames.size else 0

    val durationFrames = (frames.maxOfOrNull { it.frameIndex }?.plus(hopPacked.toLong()) ?: hopPacked.toLong())
        .coerceAtLeast(hopPacked.toLong())

    var zoom by remember { mutableStateOf(1f) }
    val pxPerSecond = 72f * zoom
    val pxPerSample = pxPerSecond / safeSr.toFloat()
    val canvasWidthPx = (durationFrames * pxPerSample).coerceAtLeast(320f)
    val rowHeightPx = with(density) { ROW_HEIGHT_DP.dp.toPx() }
    val canvasHeightPx = (GLOBAL_MAX_NOTE - GLOBAL_MIN_NOTE + 1) * rowHeightPx

    val vScroll = rememberScrollState()
    val hScroll = rememberScrollState()

    var highlightedMidi by remember { mutableStateOf<Int?>(null) }
    var selectedFrame by remember { mutableStateOf<PitchFrame?>(null) }
    var pinnedFrame by remember { mutableStateOf<PitchFrame?>(null) }
    val inspectorFrame = pinnedFrame ?: selectedFrame

    LaunchedEffect(highlightedMidi) {
        if (highlightedMidi != null) {
            delay(450)
            highlightedMidi = null
        }
    }

    LaunchedEffect(frames) {
        val centerNote = (minNote + maxNote) / 2f
        val target = (((GLOBAL_MAX_NOTE - centerNote + 0.5f) * rowHeightPx) - (canvasHeightPx / 3f))
            .toInt().coerceIn(0, vScroll.maxValue)
        vScroll.scrollTo(target)
        hScroll.scrollTo(0)
    }

    val currentPxPerSample by rememberUpdatedState(pxPerSample)
    val currentVoicedFrames by rememberUpdatedState(voicedFrames)
    val currentRowHeightPx by rememberUpdatedState(rowHeightPx)

    val isMpm = algoLabel == "MPM"

    val dragScrollModifier = Modifier.pointerInput(Unit) {
        detectDragGestures { change, dragAmount ->
            change.consume()
            hScroll.dispatchRawDelta(-dragAmount.x)
            vScroll.dispatchRawDelta(-dragAmount.y)
        }
    }

    val tapModifier = Modifier.pointerInput(Unit) {
        detectTapGestures(
            onTap = { offset ->
                val scrollX = hScroll.value.toFloat()
                val scrollY = vScroll.value.toFloat()
                val x = offset.x + scrollX
                val y = offset.y + scrollY
                val tappedNote = (GLOBAL_MAX_NOTE - (y / currentRowHeightPx) + 0.5f)
                    .roundToInt().coerceIn(GLOBAL_MIN_NOTE, GLOBAL_MAX_NOTE)
                val tapFrame = (x / currentPxPerSample).roundToLong()
                val toleranceFrames = (safeSr * 0.15).roundToLong()
                val nearest = currentVoicedFrames
                    .filter { abs(it.frameIndex - tapFrame) <= toleranceFrames }
                    .minByOrNull { abs(it.frameIndex - tapFrame) }
                selectedFrame = nearest
                pinnedFrame = null
                val midiToPlay = nearest?.midiNote ?: tappedNote
                onReferenceTone(midiToFreqHz(midiToPlay))
            },
            onLongPress = { offset ->
                val scrollX = hScroll.value.toFloat()
                val scrollY = vScroll.value.toFloat()
                val x = offset.x + scrollX
                val y = offset.y + scrollY
                val tapFrame = (x / currentPxPerSample).roundToLong()
                val toleranceFrames = (safeSr * 0.15).roundToLong()
                val nearest = currentVoicedFrames
                    .filter { abs(it.frameIndex - tapFrame) <= toleranceFrames }
                    .minByOrNull { abs(it.frameIndex - tapFrame) }
                if (nearest != null) {
                    selectedFrame = nearest
                    pinnedFrame = nearest
                    onReferenceTone(midiToFreqHz(nearest.midiNote))
                }
            },
        )
    }

    Surface(color = StudioColors.Canvas, modifier = modifier.fillMaxSize()) {
        Column(modifier = Modifier.fillMaxSize().background(StudioColors.Canvas)) {
            // Header
            Row(
                modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = clipName,
                        color = StudioColors.TextPrimary,
                        fontSize = 16.sp,
                        fontWeight = FontWeight.SemiBold,
                    )
                    Text(
                        text = "In-Tune: $inTunePct%   Range: ${midiToNoteName(minNote)} – ${midiToNoteName(maxNote)}",
                        color = StudioColors.TextMuted,
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                    LegendDot(Color(0xFF30D158), "±15¢")
                    LegendDot(Color(0xFFFFD60A), "±35¢")
                    LegendDot(Color(0xFFFF453A), ">35¢")
                }
                // Segmented detector toggle.
                Row(
                    modifier = Modifier.testTag("pitch_algo_toggle"),
                    horizontalArrangement = Arrangement.spacedBy(0.dp),
                ) {
                    Surface(
                        onClick = { if (!isMpm) onAlgoToggle() },
                        shape = RoundedCornerShape(topStart = 8.dp, bottomStart = 8.dp, topEnd = 0.dp, bottomEnd = 0.dp),
                        color = if (isMpm) Color(0xFF8AB4F8) else Color(0xFF252830),
                    ) {
                        Text(
                            text = "MPM (Vocal)",
                            color = if (isMpm) Color(0xFF0F1115) else Color(0xFF8E94A0),
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                            fontSize = 11.sp,
                            fontWeight = if (isMpm) FontWeight.Bold else FontWeight.Normal,
                        )
                    }
                    Surface(
                        onClick = { if (isMpm) onAlgoToggle() },
                        shape = RoundedCornerShape(topStart = 0.dp, bottomStart = 0.dp, topEnd = 8.dp, bottomEnd = 8.dp),
                        color = if (!isMpm) Color(0xFF8AB4F8) else Color(0xFF252830),
                    ) {
                        Text(
                            text = "YIN (Clean)",
                            color = if (!isMpm) Color(0xFF0F1115) else Color(0xFF8E94A0),
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                            fontSize = 11.sp,
                            fontWeight = if (!isMpm) FontWeight.Bold else FontWeight.Normal,
                        )
                    }
                }
                Surface(
                    onClick = { onTogglePlayClip(clipStartFrame) },
                    modifier = Modifier.testTag("pitch_play_button"),
                    shape = RoundedCornerShape(8.dp),
                    color = if (isPlaying) Color(0xFF8AB4F8) else StudioColors.SurfaceElevated,
                ) {
                    Text(
                        text = if (isPlaying) "Stop" else "Play",
                        color = if (isPlaying) Color(0xFF0F1115) else StudioColors.TextPrimary,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                        fontSize = 11.sp,
                        fontWeight = if (isPlaying) FontWeight.Bold else FontWeight.Normal,
                    )
                }
                Surface(onClick = { zoom = (zoom / 1.25f).coerceAtLeast(0.5f) }, shape = RoundedCornerShape(8.dp), color = StudioColors.SurfaceElevated) {
                    Text(text = "-", color = StudioColors.TextPrimary, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
                }
                Surface(onClick = { zoom = (zoom * 1.25f).coerceAtMost(4f) }, shape = RoundedCornerShape(8.dp), color = StudioColors.SurfaceElevated) {
                    Text(text = "+", color = StudioColors.TextPrimary, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
                }
                Surface(onClick = onClose, shape = RoundedCornerShape(8.dp), color = StudioColors.SurfaceElevated) {
                    Text(text = "X", color = StudioColors.TextPrimary, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp))
                }
            }

            if (loading) {
                Text(
                    text = "Analyzing...",
                    color = StudioColors.TextMuted,
                    modifier = Modifier.padding(horizontal = 12.dp, vertical = 4.dp),
                )
            }

            // Body: shared vertical scroll keeps the note column and canvas aligned.
            Row(modifier = Modifier.weight(1f).verticalScroll(vScroll)) {
                // Left note-key column: piano key strip + note labels.
                Row(modifier = Modifier.width(NOTE_COLUMN_WIDTH_DP.dp)) {
                    Column(modifier = Modifier.width(KEY_STRIP_WIDTH_DP.dp)) {
                        for (m in GLOBAL_MAX_NOTE downTo GLOBAL_MIN_NOTE) {
                            val highlighted = highlightedMidi == m
                            val black = isBlackKey(m)
                            val keyColor = if (black) Color(0xFF181A1F) else Color(0xFFE8EAED)
                            Box(
                                modifier = Modifier
                                    .height(ROW_HEIGHT_DP.dp)
                                    .fillMaxWidth()
                                    .background(if (highlighted) Color(0xFF8AB4F8) else keyColor)
                                    .clickable {
                                        highlightedMidi = m
                                        onReferenceTone(midiToFreqHz(m))
                                    },
                            )
                        }
                    }
                    Column(
                        modifier = Modifier
                            .width(NOTE_LABEL_WIDTH_DP.dp)
                            .background(Color(0xFF161920)),
                    ) {
                        for (m in GLOBAL_MAX_NOTE downTo GLOBAL_MIN_NOTE) {
                            val highlighted = highlightedMidi == m
                            Box(
                                modifier = Modifier
                                    .height(ROW_HEIGHT_DP.dp)
                                    .fillMaxWidth()
                                    .background(if (highlighted) Color(0xFF8AB4F8) else Color(0xFF161920))
                                    .clickable {
                                        highlightedMidi = m
                                        onReferenceTone(midiToFreqHz(m))
                                    },
                                contentAlignment = Alignment.CenterStart,
                            ) {
                                Text(
                                    text = midiToNoteName(m),
                                    color = if (m % 12 == 0) Color(0xFFE8ECF2) else StudioColors.TextMuted,
                                    fontSize = 10.sp,
                                    fontFamily = FontFamily.Monospace,
                                    fontWeight = if (m % 12 == 0) FontWeight.Bold else FontWeight.Normal,
                                    modifier = Modifier.padding(start = 6.dp),
                                )
                            }
                        }
                    }
                }

                // Right scrollable area: ruler + canvas.
                Column(modifier = Modifier.horizontalScroll(hScroll)) {
                    Canvas(
                        modifier = Modifier
                            .width(with(density) { canvasWidthPx.toDp() })
                            .height(RULER_HEIGHT_DP.dp),
                    ) {
                        drawRuler(
                            clipStartFrame = clipStartFrame,
                            framesPerBeat = framesPerBeat,
                            framesPerBar = framesPerBar,
                            beatsPerBar = safeBeatsPerBar,
                            pxPerSample = pxPerSample,
                            sr = safeSr,
                            zoom = zoom,
                        )
                    }

                    Box {
                        Canvas(
                            modifier = Modifier
                                .width(with(density) { canvasWidthPx.toDp() })
                                .height(with(density) { canvasHeightPx.toDp() })
                                .testTag("pitch_roll_canvas")
                                .then(dragScrollModifier)
                                .then(tapModifier),
                        ) {
                            // Horizontal semitone lines.
                            for (m in GLOBAL_MIN_NOTE..GLOBAL_MAX_NOTE) {
                                val y = (GLOBAL_MAX_NOTE - m + 0.5f) * rowHeightPx
                                val color = if (m % 12 == 0) Color(0xFF434957) else Color(0xFF2E323C)
                                val stroke = if (m % 12 == 0) 1.5f else 1f
                                drawLine(color, Offset(0f, y), Offset(size.width, y), strokeWidth = stroke)
                            }
                            // Vertical bar/beat grid.
                            drawVerticalGrid(
                                clipStartFrame = clipStartFrame,
                                framesPerBeat = framesPerBeat,
                                beatsPerBar = safeBeatsPerBar,
                                pxPerSample = pxPerSample,
                                height = canvasHeightPx,
                            )
                            // Pitch curve.
                            var prev: Offset? = null
                            var prevX = 0f
                            for (f in frames) {
                                if (!f.voiced || f.midiNote < GLOBAL_MIN_NOTE || f.midiNote > GLOBAL_MAX_NOTE) {
                                    prev = null
                                    continue
                                }
                                val x = f.frameIndex * pxPerSample
                                val midiFloat = f.midiNote + f.cents / 100f
                                val y = (GLOBAL_MAX_NOTE - midiFloat + 0.5f) * rowHeightPx
                                val col = when {
                                    abs(f.cents) <= 15f -> Color(0xFF30D158)
                                    abs(f.cents) <= 35f -> Color(0xFFFFD60A)
                                    else -> Color(0xFFFF453A)
                                }
                                val stroke = (2f + 3f * f.confidence).coerceAtLeast(1.5f)
                                val pt = Offset(x, y)
                                if (prev != null && x - prevX <= hopPacked * pxPerSample * 2f) {
                                    drawLine(col, prev!!, pt, strokeWidth = stroke)
                                }
                                prev = pt
                                prevX = x
                            }

                            // Inspector cursor / point.
                            inspectorFrame?.let { sf ->
                                if (sf.voiced && sf.midiNote in GLOBAL_MIN_NOTE..GLOBAL_MAX_NOTE) {
                                    val x = sf.frameIndex * pxPerSample
                                    drawLine(
                                        Color(0xFF8AB4F8),
                                        Offset(x, 0f),
                                        Offset(x, canvasHeightPx),
                                        strokeWidth = 2f,
                                    )
                                    val midiFloat = sf.midiNote + sf.cents / 100f
                                    val y = (GLOBAL_MAX_NOTE - midiFloat + 0.5f) * rowHeightPx
                                    drawCircle(Color(0xFF8AB4F8), radius = 6f, center = Offset(x, y))
                                    drawCircle(Color(0xFF121316), radius = 3f, center = Offset(x, y))
                                }
                            }

                            // Live playhead.
                            if (isPlaying) {
                                val x = (playheadFrames - clipStartFrame) * pxPerSample
                                if (x in 0f..size.width) {
                                    drawLine(
                                        Color(0xFF8AB4F8),
                                        Offset(x, 0f),
                                        Offset(x, canvasHeightPx),
                                        strokeWidth = 2f,
                                    )
                                }
                            }
                        }

                        inspectorFrame?.let { sf ->
                            Surface(
                                modifier = Modifier.align(Alignment.BottomCenter).padding(8.dp),
                                color = StudioColors.Surface.copy(alpha = 0.94f),
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                                ) {
                                    val absFrame = clipStartFrame + sf.frameIndex
                                    val barNum = (absFrame.toDouble() / framesPerBar).toInt() + 1
                                    val beatInBar = ((absFrame.toDouble() % framesPerBar) / framesPerBeat).toInt() + 1
                                    val seconds = sf.frameIndex / safeSr.toDouble()
                                    Text(
                                        text = "${midiToNoteName(sf.midiNote)} / MIDI ${sf.midiNote}  ·  " +
                                            "${"%.1f".format(sf.freqHz)} Hz  ·  " +
                                            "${"%+.0f".format(sf.cents)}¢  ·  " +
                                            "${"%.0f".format(sf.confidence * 100)}%  ·  " +
                                            "Bar $barNum.$beatInBar / ${"%.2f".format(seconds)}s",
                                        color = StudioColors.TextPrimary,
                                        fontSize = 11.sp,
                                        fontFamily = FontFamily.Monospace,
                                    )
                                    Surface(
                                        onClick = {
                                            selectedFrame = null
                                            pinnedFrame = null
                                        },
                                        shape = RoundedCornerShape(8.dp),
                                        color = StudioColors.SurfaceElevated,
                                        modifier = Modifier.testTag("pitch_inspector_close"),
                                    ) {
                                        Text(
                                            text = "×",
                                            color = StudioColors.TextPrimary,
                                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 2.dp),
                                            fontSize = 12.sp,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun LegendDot(color: Color, label: String) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(2.dp)) {
        Box(modifier = Modifier.size(8.dp).background(color, CircleShape))
        Text(text = label, color = StudioColors.TextMuted, fontSize = 9.sp)
    }
}


private fun DrawScope.drawRuler(
    clipStartFrame: Long,
    framesPerBeat: Double,
    framesPerBar: Double,
    beatsPerBar: Int,
    pxPerSample: Float,
    sr: Int,
    zoom: Float,
) {
    val firstBeat = floor(clipStartFrame.toDouble() / framesPerBeat).toInt()
    val lastBeat = firstBeat + (size.width / (framesPerBeat * pxPerSample).toFloat()).toInt() + 6
    for (beat in firstBeat..lastBeat) {
        val x = (beat * framesPerBeat - clipStartFrame) * pxPerSample
        if (x < -4f || x > size.width + 4f) continue
        val isBar = beat % beatsPerBar == 0
        val color = if (isBar) StudioColors.BarLine else StudioColors.Border
        drawLine(color, Offset(x.toFloat(), 0f), Offset(x.toFloat(), size.height), strokeWidth = if (isBar) 2f else 1f)
        if (isBar) {
            val barIndex = beat / beatsPerBar
            drawIntoCanvas { canvas ->
                val paint = android.graphics.Paint().apply {
                    isAntiAlias = true
                    this.color = StudioColors.TextMuted.toArgb()
                    textSize = 10f * density
                    typeface = android.graphics.Typeface.MONOSPACE
                }
                canvas.nativeCanvas.drawText("${barIndex + 1}", (x + 4f).toFloat(), 14f * density, paint)
                if (zoom > 1.5f) {
                    val sec = (beat * framesPerBeat - clipStartFrame) / sr
                    paint.textSize = 8f * density
                    canvas.nativeCanvas.drawText("%.1fs".format(sec), (x + 4f).toFloat(), 24f * density, paint)
                }
            }
        }
    }
}

private fun DrawScope.drawVerticalGrid(
    clipStartFrame: Long,
    framesPerBeat: Double,
    beatsPerBar: Int,
    pxPerSample: Float,
    height: Float,
) {
    val firstBeat = floor(clipStartFrame.toDouble() / framesPerBeat).toInt()
    val lastBeat = firstBeat + (size.width / (framesPerBeat * pxPerSample).toFloat()).toInt() + 4
    for (beat in firstBeat..lastBeat) {
        val x = (beat * framesPerBeat - clipStartFrame) * pxPerSample
        if (x < -4f || x > size.width + 4f) continue
        val isBar = beat % beatsPerBar == 0
        val color = if (isBar) StudioColors.BarLine.copy(alpha = 0.8f) else StudioColors.Border.copy(alpha = 0.5f)
        drawLine(color, Offset(x.toFloat(), 0f), Offset(x.toFloat(), height), strokeWidth = if (isBar) 1.5f else 1f)
    }
}