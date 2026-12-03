package com.daw.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.daw.ui.theme.StudioColors

/**
 * Minimal Pitch Roll sheet (Spec 013). Renders a canvas with grid + pitch curve.
 * Data is passed as a flat FloatArray packed by nativeAnalyzeClipPitch.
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

@Composable
fun PitchRollSheet(
    clipName: String,
    packed: FloatArray?,
    loading: Boolean,
    algoLabel: String,
    onAlgoToggle: () -> Unit,
    onClose: () -> Unit,
    onReferenceTone: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    Surface(color = StudioColors.Canvas, modifier = modifier.fillMaxSize()) {
        Column(modifier = Modifier.fillMaxSize().padding(8.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(text = clipName, color = StudioColors.TextPrimary, fontSize = 16.sp)
                Spacer(Modifier.weight(1f))
                Surface(
                    onClick = onAlgoToggle,
                    modifier = Modifier.testTag("pitch_algo_toggle"),
                ) {
                    Text(text = algoLabel, color = StudioColors.TextPrimary, modifier = Modifier.padding(8.dp))
                }
                Spacer(Modifier.width(8.dp))
                Surface(onClick = onClose) { Text(text = "X", color = StudioColors.TextPrimary, modifier = Modifier.padding(8.dp)) }
            }
            if (loading) {
                Text(text = "Analyzing...", color = StudioColors.TextMuted, modifier = Modifier.padding(8.dp))
            }
            Canvas(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f)
                    .background(StudioColors.Surface)
                    .testTag("pitch_roll_canvas")
                    .pointerInput(Unit) {
                        detectTapGestures(
                            onTap = { offset ->
                                // tap handling for reference tone could be added; noop here
                            },
                            onLongPress = { offset ->
                                // inspector placeholder
                            },
                        )
                    },
            ) {
                val (sr, hop, frames) = if (packed != null) unpackPitch(packed) else Triple(48000f, 512f, emptyList())
                // draw grid lines
                val minMidi = 48
                val maxMidi = 84
                val range = (maxMidi - minMidi).coerceAtLeast(1)
                // horizontal semitone lines
                for (m in minMidi..maxMidi) {
                    val y = size.height * (1f - (m - minMidi).toFloat() / range)
                    val color = if (m % 12 == 0) Color(0xFF434957) else Color(0xFF2E323C)
                    drawLine(color, Offset(0f, y), Offset(size.width, y), strokeWidth = 1f)
                }
                // draw pitch curve per voiced segment
                var prev: Offset? = null
                for (f in frames) {
                    if (!f.voiced || f.midiNote < minMidi || f.midiNote > maxMidi) {
                        prev = null
                        continue
                    }
                    val x = (f.frameIndex.toFloat() / (frames.lastOrNull()?.frameIndex?.toFloat()?.coerceAtLeast(1f) ?: 1f)) * size.width
                    val midiFloat = f.midiNote + f.cents / 100f
                    val y = size.height * (1f - (midiFloat - minMidi) / range)
                    val col = when {
                        kotlin.math.abs(f.cents) <= 15f -> Color(0xFF30D158)
                        kotlin.math.abs(f.cents) <= 35f -> Color(0xFFFFD60A)
                        else -> Color(0xFFFF453A)
                    }
                    val stroke = (2f + 3f * f.confidence)
                    if (prev != null) {
                        drawLine(col, prev!!, Offset(x, y), strokeWidth = stroke)
                    }
                    prev = Offset(x, y)
                }
            }
        }
    }
}