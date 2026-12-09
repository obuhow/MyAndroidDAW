package com.daw.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.daw.ui.studio.TrackInput
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import kotlin.math.hypot

/** Flat text button used across the transport bar, the timeline and the mixer. */
@Composable
fun StudioToolButton(
    label: String,
    testTag: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    active: Boolean = false,
    enabled: Boolean = true,
    accent: Color = StudioColors.TextPrimary,
    icon: ImageVector? = null,
) {
    val background = if (active) accent else StudioColors.SurfaceElevated
    val foreground = when {
        !enabled -> StudioColors.TextMuted
        active -> StudioColors.Canvas
        else -> StudioColors.TextPrimary
    }
    Surface(
        color = background,
        shape = RoundedCornerShape(4.dp),
        modifier = modifier
            .height(32.dp)
            .testTag(testTag)
            .clickable(enabled = enabled, onClick = onClick),
    ) {
        Box(contentAlignment = Alignment.Center) {
            if (icon != null) {
                Icon(
                    imageVector = icon,
                    contentDescription = label,
                    tint = foreground,
                    modifier = Modifier.size(18.dp),
                )
            } else {
                Text(label, style = StudioText.Mono, color = foreground)
            }
        }
    }
}

/**
 * Transport button of the Top Transport Bar (Spec 006).
 *
 * The transport is touched most often and with a wet finger, so its buttons are bigger
 * than the other tool buttons: at least 48 x 44 dp with a 20 sp glyph and 10 dp of free
 * space around them, so a mistyped tap cannot start a recording by accident.
 */
@Composable
fun StudioTransportButton(
    label: String,
    testTag: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    active: Boolean = false,
    enabled: Boolean = true,
    accent: Color = StudioColors.TextPrimary,
) {
    val background = if (active) accent else StudioColors.SurfaceElevated
    val foreground = when {
        !enabled -> StudioColors.TextMuted
        active -> StudioColors.Canvas
        else -> StudioColors.TextPrimary
    }
    Surface(
        color = background,
        shape = RoundedCornerShape(8.dp),
        modifier = modifier
            .size(width = 52.dp, height = 44.dp)
            .testTag(testTag)
            .clickable(enabled = enabled, onClick = onClick),
    ) {
        Box(contentAlignment = Alignment.Center) {
            Text(label, style = StudioText.Transport, color = foreground)
        }
    }
}

/** Two-state segment switch (Timeline / Mixer). */
@Composable
fun StudioSegmentedSwitch(
    options: List<String>,
    testTags: List<String>,
    selectedIndex: Int,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    Surface(
        color = StudioColors.SurfaceElevated,
        shape = RoundedCornerShape(4.dp),
        modifier = modifier,
    ) {
        Row {
            options.forEachIndexed { index, label ->
                val selected = index == selectedIndex
                Box(
                    modifier = Modifier
                        .testTag(testTags[index])
                        .background(
                            if (selected) StudioColors.Selection else StudioColors.SurfaceElevated,
                        )
                        .clickable { onSelect(index) }
                        .padding(horizontal = 14.dp, vertical = 7.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(
                        text = label,
                        style = StudioText.MonoSmall,
                        color = if (selected) StudioColors.Canvas else StudioColors.TextMuted,
                    )
                }
            }
        }
    }
}

/** Compact segmented level meter. Clipping (>= 0 dBFS) is highlighted in red. */
@Composable
fun StudioLevelMeter(
    level: Float,
    modifier: Modifier = Modifier,
    horizontal: Boolean = true,
    segments: Int = 12,
) {
    val clamped = level.coerceIn(0f, 1f)
    val filled = (clamped * segments).toInt().coerceIn(0, segments)
    Canvas(modifier) {
        val segmentExtent = if (horizontal) size.width / segments else size.height / segments
        val thickness = if (horizontal) size.height else size.width
        for (index in 0 until segments) {
            val active = index < filled
            val clipping = active && clamped >= 0.999f && index == segments - 1
            val color = when {
                clipping -> StudioColors.Rec
                active -> StudioColors.Waveform
                else -> StudioColors.Border
            }
            if (horizontal) {
                drawRect(
                    color = color,
                    topLeft = Offset(index * segmentExtent, 0f),
                    size = Size(segmentExtent * 0.7f, thickness),
                )
            } else {
                drawRect(
                    color = color,
                    topLeft = Offset(0f, size.height - (index + 1) * segmentExtent),
                    size = Size(thickness, segmentExtent * 0.7f),
                )
            }
        }
    }
}

/**
 * Vertical fader of the mixer strips.
 *
 * The drag handler computes the target position directly from the finger coordinate -
 * never from a delta accumulated against a stale captured value - so the handle tracks
 * the finger 1:1 for the whole gesture. The handler lives in `pointerInput(Unit)` and
 * reads the callbacks through `rememberUpdatedState`, so the ~30 Hz telemetry
 * recomposition and every value change leave the active drag running. Once past the
 * touch-slop threshold every change is consumed, which keeps the surrounding
 * `horizontalScroll` (and the sibling tap detector) from stealing the gesture mid-drag.
 * A double tap (which never crosses the slop threshold) still resets the fader.
 *
 * [onDragStart] and [onDragEnd] bracket the whole gesture, so the undo history gets one
 * step per fader move instead of one step per pixel.
 */
@Composable
fun StudioVerticalFader(
    position: Float,
    onPositionChange: (Float) -> Unit,
    onReset: () -> Unit,
    modifier: Modifier = Modifier,
    testTag: String? = null,
    onDragStart: () -> Unit = {},
    onDragEnd: () -> Unit = {},
) {
    var extentPx by remember { mutableIntStateOf(0) }
    val currentOnChange by rememberUpdatedState(onPositionChange)
    val currentOnReset by rememberUpdatedState(onReset)
    val currentOnDragStart by rememberUpdatedState(onDragStart)
    val currentOnDragEnd by rememberUpdatedState(onDragEnd)

    Box(
        modifier = modifier
            .onSizeChanged { extentPx = it.height }
            .then(
                if (testTag != null) Modifier.testTag(testTag) else Modifier,
            )
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    var dragging = false
                    try {
                        while (true) {
                            val event = awaitPointerEvent()
                            val change = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (!change.pressed) {
                                break
                            }
                            if (!dragging) {
                                val moved = change.position - down.position
                                if (hypot(moved.x, moved.y) > viewConfiguration.touchSlop) {
                                    dragging = true
                                    currentOnDragStart()
                                }
                            }
                            if (dragging) {
                                val extent = extentPx.coerceAtLeast(1)
                                currentOnChange((1f - (change.position.y / extent)).coerceIn(0f, 1f))
                                change.consume()
                            }
                        }
                    } finally {
                        if (dragging) currentOnDragEnd()
                    }
                }
            }
            .pointerInput(Unit) {
                detectTapGestures(onDoubleTap = { currentOnReset() })
            },
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val trackWidth = 4.dp.toPx()
            val center = size.width / 2f
            drawRect(
                color = StudioColors.Border,
                topLeft = Offset(center - trackWidth / 2f, 0f),
                size = Size(trackWidth, size.height),
            )
            val handleHeight = 18.dp.toPx()
            val travel = (size.height - handleHeight).coerceAtLeast(1f)
            val handleTop = travel * (1f - position.coerceIn(0f, 1f))
            drawRect(
                color = StudioColors.TextPrimary,
                topLeft = Offset(center - 10.dp.toPx(), handleTop),
                size = Size(20.dp.toPx(), handleHeight),
            )
        }
    }
}

/**
 * Horizontal fader (Pan); double tap resets it to the centre.
 *
 * Same gesture contract as [StudioVerticalFader]: the value comes straight from the
 * finger X coordinate, the handler survives recomposition, and consumed changes keep
 * the mixer's `horizontalScroll` from intercepting the drag.
 */
@Composable
fun StudioHorizontalFader(
    position: Float,
    onPositionChange: (Float) -> Unit,
    onReset: () -> Unit,
    modifier: Modifier = Modifier,
    testTag: String? = null,
    onDragStart: () -> Unit = {},
    onDragEnd: () -> Unit = {},
) {
    var extentPx by remember { mutableIntStateOf(0) }
    val currentOnChange by rememberUpdatedState(onPositionChange)
    val currentOnReset by rememberUpdatedState(onReset)
    val currentOnDragStart by rememberUpdatedState(onDragStart)
    val currentOnDragEnd by rememberUpdatedState(onDragEnd)

    Box(
        modifier = modifier
            .onSizeChanged { extentPx = it.width }
            .then(
                if (testTag != null) Modifier.testTag(testTag) else Modifier,
            )
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    var dragging = false
                    try {
                        while (true) {
                            val event = awaitPointerEvent()
                            val change = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (!change.pressed) {
                                break
                            }
                            if (!dragging) {
                                val moved = change.position - down.position
                                if (hypot(moved.x, moved.y) > viewConfiguration.touchSlop) {
                                    dragging = true
                                    currentOnDragStart()
                                }
                            }
                            if (dragging) {
                                val extent = extentPx.coerceAtLeast(1)
                                currentOnChange((change.position.x / extent).coerceIn(0f, 1f))
                                change.consume()
                            }
                        }
                    } finally {
                        if (dragging) currentOnDragEnd()
                    }
                }
            }
            .pointerInput(Unit) {
                detectTapGestures(onDoubleTap = { currentOnReset() })
            },
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val trackHeight = 4.dp.toPx()
            val center = size.height / 2f
            drawRect(
                color = StudioColors.Border,
                topLeft = Offset(0f, center - trackHeight / 2f),
                size = Size(size.width, trackHeight),
            )
            val handleWidth = 14.dp.toPx()
            val travel = (size.width - handleWidth).coerceAtLeast(1f)
            val handleLeft = travel * position.coerceIn(0f, 1f)
            drawRect(
                color = StudioColors.TextPrimary,
                topLeft = Offset(handleLeft, center - 9.dp.toPx()),
                size = Size(handleWidth, 18.dp.toPx()),
            )
        }
    }
}

/** Track input selector (In 1 / In 2 / St) with a dropdown menu. */
@Composable
fun StudioInputMenu(
    selected: TrackInput,
    onSelected: (TrackInput) -> Unit,
    modifier: Modifier = Modifier,
    testTag: String? = null,
) {
    var expanded by remember { mutableStateOf(false) }
    Box(modifier) {
        Surface(
            color = StudioColors.SurfaceElevated,
            shape = RoundedCornerShape(4.dp),
            modifier = Modifier
                .height(24.dp)
                .then(
                    if (testTag != null) Modifier.testTag(testTag) else Modifier,
                )
                .clickable { expanded = true },
        ) {
            Box(
                modifier = Modifier.padding(horizontal = 6.dp),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    text = "${selected.label} ▾",
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextPrimary,
                )
            }
        }
        DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
            TrackInput.entries.forEach { input ->
                DropdownMenuItem(
                    text = { Text(input.label, style = StudioText.MonoSmall) },
                    onClick = {
                        onSelected(input)
                        expanded = false
                    },
                )
            }
        }
    }
}

/** Small square state button (Arm / M / S). */
@Composable
fun StudioStateButton(
    label: String,
    testTag: String,
    active: Boolean,
    accent: Color,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val background = if (active) accent else StudioColors.SurfaceElevated
    val foreground = if (active) StudioColors.Canvas else StudioColors.TextMuted
    Box(
        modifier = modifier
            .size(26.dp)
            .background(background, RoundedCornerShape(4.dp))
            .testTag(testTag)
            .clickable(onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, style = StudioText.MonoSmall, color = foreground)
    }
}
