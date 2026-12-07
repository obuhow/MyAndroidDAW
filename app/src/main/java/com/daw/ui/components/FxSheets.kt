package com.daw.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.daw.ui.studio.ChannelEqUi
import com.daw.ui.studio.StyleBand
import com.daw.ui.studio.StyleUnmaskBand
import com.daw.ui.studio.DefaultChannelEq
import com.daw.ui.studio.reductionChannels
import com.daw.ui.studio.appliedStyleBandAtFrequency
import com.daw.ui.studio.MasterLimiterUi
import com.daw.ui.studio.MasterReverbUi
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.pow
import kotlin.math.roundToInt

// --- Curve sampling -------------------------------------------------------------------

/** Number of points of the drawn EQ response curve (Spec 008: ~64). */
private const val EqCurvePoints = 64

/**
 * Log-spaced frequency grid of the response canvas: exactly `20 Hz * 1000^(i/63)`,
 * i.e. 20 Hz .. 20 kHz with equal spacing per decade.
 */
private val EqCurveFreqsHz: DoubleArray = DoubleArray(EqCurvePoints) { index ->
    val t = index.toDouble() / (EqCurvePoints - 1).toDouble()
    20.0 * 1000.0.pow(t)
}

// --- Log mapping helpers --------------------------------------------------------------

/** Maps a slider position (`0f..1f`) to a frequency on a logarithmic scale. */
internal fun eqLogPositionToFreq(position: Float, minHz: Float, maxHz: Float): Float {
    val clamped = position.coerceIn(0f, 1f)
    return (minHz.toDouble() * (maxHz.toDouble() / minHz.toDouble()).pow(clamped.toDouble()))
        .toFloat()
}

/** Maps a frequency to a slider position on a logarithmic scale. */
internal fun eqFreqToLogPosition(freqHz: Float, minHz: Float, maxHz: Float): Float {
    val safe = freqHz.coerceAtLeast(minHz)
    return ((ln(safe.toDouble()) - ln(minHz.toDouble())) /
        (ln(maxHz.toDouble()) - ln(minHz.toDouble()))).toFloat().coerceIn(0f, 1f)
}

/** Maps a linear range to a slider position and back. */
internal fun eqRangeToPosition(value: Float, min: Float, max: Float): Float =
    ((value - min) / (max - min)).coerceIn(0f, 1f)

internal fun eqPositionToRange(position: Float, min: Float, max: Float): Float =
    min + position.coerceIn(0f, 1f) * (max - min)

// --- Shared FX toggle -----------------------------------------------------------------

/** Compact two-state pill used for the EQ / HPF / limiter toggles inside the FX sheets. */
@Composable
private fun FxToggle(
    label: String,
    checked: Boolean,
    testTag: String,
    onCheckedChange: () -> Unit,
) {
    Box(
        modifier = Modifier
            .background(
                if (checked) StudioColors.Selection else StudioColors.Surface,
                RoundedCornerShape(4.dp),
            )
            .testTag(testTag)
            .clickable(onClick = onCheckedChange)
            .padding(horizontal = 12.dp, vertical = 6.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text = label,
            style = StudioText.MonoSmall,
            color = if (checked) StudioColors.Canvas else StudioColors.TextMuted,
        )
    }
}

// --- FX slider (verified Compose gesture pattern) --------------------------------------

/**
 * Horizontal value slider of the FX panels (Spec 008).
 *
 * The gesture contract is identical to [StudioHorizontalFader] / [StudioVerticalFader]:
 * the handler lives in `pointerInput(Unit)` and reads every callback through
 * `rememberUpdatedState`, so recomposition (the ~30 Hz telemetry poll, live curve
 * updates) never cancels an active drag; once past touch slop each change is consumed;
 * a double tap resets the value without ever crossing the slop threshold.
 *
 * A continuous drag reports [onDragStart] once and [onDragEnd] when the finger lifts,
 * so the undo history records one step per gesture.
 */
@Composable
private fun FxSlider(
    label: String,
    valueText: String,
    position: Float,
    onPositionChange: (Float) -> Unit,
    onReset: () -> Unit,
    onDragStart: () -> Unit,
    onDragEnd: () -> Unit,
    modifier: Modifier = Modifier,
    testTag: String? = null,
    numericValue: Float? = null,
    numericMin: Float = 0f,
    numericMax: Float = 1f,
    numericDecimals: Int = 2,
    onNumericCommit: ((Float) -> Unit)? = null,
) {
    var extentPx by remember { mutableIntStateOf(0) }
    var numericDialogOpen by remember { mutableStateOf(false) }
    val currentOnChange by rememberUpdatedState(onPositionChange)
    val currentOnReset by rememberUpdatedState(onReset)
    val currentOnDragStart by rememberUpdatedState(onDragStart)
    val currentOnDragEnd by rememberUpdatedState(onDragEnd)

    Column(modifier = modifier.fillMaxWidth()) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(text = label, style = StudioText.MonoSmall, color = StudioColors.TextMuted)
            Text(
                text = valueText,
                style = StudioText.MonoSmall,
                color = StudioColors.TextPrimary,
                modifier = if (onNumericCommit != null) Modifier.clickable { numericDialogOpen = true } else Modifier,
            )
        }
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(30.dp)
                .onSizeChanged { extentPx = it.width }
                .then(if (testTag != null) Modifier.testTag(testTag) else Modifier)
                .pointerInput(Unit) {
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        var dragging = false
                        while (true) {
                            val event = awaitPointerEvent()
                            val change =
                                event.changes.firstOrNull { it.id == down.id } ?: break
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
                        if (dragging) {
                            currentOnDragEnd()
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
                drawRect(
                    color = StudioColors.Selection.copy(alpha = 0.5F),
                    topLeft = Offset(0f, center - trackHeight / 2f),
                    size = Size(size.width * position.coerceIn(0f, 1f), trackHeight),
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

    if (numericDialogOpen && onNumericCommit != null && numericValue != null) {
        NumericInputDialog(
            title = label,
            initialValue = numericValue,
            minValue = numericMin,
            maxValue = numericMax,
            decimals = numericDecimals,
            onCommit = { v ->
                onNumericCommit(v)
                numericDialogOpen = false
            },
            onDismiss = { numericDialogOpen = false },
        )
    }
}

// --- Channel EQ sheet ------------------------------------------------------------------

/**
 * Modal bottom sheet of the channel EQ (Spec 008, docs/UI_DESIGN.md section 5.4).
 *
 * Every parameter change reaches [onEqChange] immediately (the engine receives it
 * through lock-free atomics and the response curve re-samples live); a continuous drag
 * brackets itself with [onEditStart] / [onEditEnd], so the undo history records one step
 * per gesture. Toggles and Reset call [onCommit] — they push their own undo step.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ChannelEqSheet(
    trackName: String,
    eq: ChannelEqUi,
    onEqChange: (ChannelEqUi) -> Unit,
    onEditStart: () -> Unit,
    onEditEnd: () -> Unit,
    onCommit: (ChannelEqUi) -> Unit,
    sampleCurve: suspend (ChannelEqUi) -> FloatArray,
    onDismiss: () -> Unit,
    dynamicEqBands: List<StyleBand> = emptyList(),
    dynamicEqReductions: List<Float> = emptyList(),
    unmaskBands: List<StyleUnmaskBand> = emptyList(),
    unmaskReductions: List<Float> = emptyList(),
    formantFreqs: List<Int> = emptyList(),
    /** Spec 014: true when [formantFreqs] were measured from the recording. */
    formantsMeasured: Boolean = false,
    transportActive: Boolean = false,
    transportPlayheadFrames: Long = 0L,
    sampleRate: Int = 48000,
    spectrumFrameStampReader: (suspend () -> Long)? = null,
    /** Monotonic engine counter: advances every time reductions are republished. */
    reductionUpdateBlocks: Long = 0L,
    stylePresetName: String? = null,
    unmaskingMode: String = "sidechain_dynamic",
    /** Solo state of the track; the button is shown when [onToggleSolo] is set. */
    trackSolo: Boolean = false,
    onToggleSolo: (() -> Unit)? = null,
    /** Spec 014: style intensity 0..2 (1 = preset as authored, 0 = bypass). */
    styleIntensity: Float = 1f,
    onStyleIntensityChange: ((Float) -> Unit)? = null,
    /** Spec 014: A/B bypass of the style chain (listening only). */
    styleBypass: Boolean = false,
    onToggleStyleBypass: (() -> Unit)? = null,
    spectrumReader: (suspend () -> List<Float>)? = null,
    dynamicReductionReader: (suspend () -> List<Float>)? = null,
    unmaskReductionReader: (suspend () -> List<Float>)? = null,
    /** Peak of the selected track in dBFS; null while the transport is stopped. */
    trackPeakDb: Float? = null,
    selectedTrackRole: String = "",
    spectrumSourceDescription: String = "",
    selectedTrackKey: String = trackName,
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    // Spec 014: the same measured peak feeds the boost warning and the silence gate
    // that the native SignalPath applies, so the graph never disagrees with the sound.
    val unsafeBands = unsafeEqBands(eq, trackPeakDb)
    val silent = isSilentTrack(trackPeakDb)
    var curveDb by remember { mutableStateOf<FloatArray?>(null) }
    var spectrumEnabled by remember { mutableStateOf(true) }
    // Spec 014: the full-screen graph mode (the sheet stays open underneath).
    var fullscreen by remember { mutableStateOf(false) }
    var spectrumPoints by remember { mutableStateOf<List<Float>>(emptyList()) }
    var lastSpectrumFrameStamp by remember { mutableStateOf(0L) }
    var liveDynamicReductions by remember { mutableStateOf(dynamicEqReductions) }
    var liveUnmaskReductions by remember { mutableStateOf(unmaskReductions) }
    val currentSpectrumReader by rememberUpdatedState(spectrumReader)
    val currentSpectrumFrameStampReader by rememberUpdatedState(spectrumFrameStampReader)
    val currentDynamicReductionReader by rememberUpdatedState(dynamicReductionReader)
    val currentUnmaskReductionReader by rememberUpdatedState(unmaskReductionReader)
    val currentPlayheadFrames by rememberUpdatedState(transportPlayheadFrames)
    val currentSampleRate by rememberUpdatedState(sampleRate)
    // Spec 014: true when the reduction publication counter has not advanced for >1 s
    // while the transport runs. A frozen value must not be shown as a live 0,0 dB.
    var reductionsStale by remember { mutableStateOf(false) }
    val visibleDynamicReductions =
        if (transportActive && !reductionsStale) liveDynamicReductions else emptyList()
    val visibleUnmaskReductions =
        if (transportActive && !reductionsStale) liveUnmaskReductions else emptyList()

    // The curve re-samples on every parameter change (64 analytic magnitude evaluations
    // through the JNI bridge - microseconds of work, safe even at drag rate).
    LaunchedEffect(eq) {
        curveDb = runCatching { sampleCurve(eq) }.getOrNull()
    }

    LaunchedEffect(
        selectedTrackKey, spectrumEnabled, transportActive,
    ) {
        spectrumPoints = emptyList()
        lastSpectrumFrameStamp = 0L
        val initialFrameStamp = currentSpectrumFrameStampReader?.invoke() ?: 0L
        while (isActive && spectrumEnabled) {
            if (transportActive && currentSpectrumReader != null) {
                val stamp = currentSpectrumFrameStampReader?.invoke() ?: 0L
                if (stamp > 0L && stamp != initialFrameStamp && shouldAcceptSpectrumFrame(
                        stamp,
                        lastSpectrumFrameStamp,
                        currentPlayheadFrames,
                        currentSampleRate,
                    )
                ) {
                    spectrumPoints = currentSpectrumReader?.invoke().orEmpty()
                    if (stamp > 0L) lastSpectrumFrameStamp = stamp
                } else {
                    spectrumPoints = emptyList()
                }
            } else {
                spectrumPoints = emptyList()
                lastSpectrumFrameStamp = 0L
            }
            delay(33)
        }
        spectrumPoints = emptyList()
    }

    LaunchedEffect(selectedTrackKey, selectedTrackRole, transportActive) {
        liveDynamicReductions = emptyList()
        liveUnmaskReductions = emptyList()
        while (isActive) {
            if (transportActive) {
                liveDynamicReductions = currentDynamicReductionReader?.invoke() ?: emptyList()
                liveUnmaskReductions = currentUnmaskReductionReader?.invoke() ?: emptyList()
            } else {
                liveDynamicReductions = emptyList()
                liveUnmaskReductions = emptyList()
            }
            delay(33)
        }
    }

    // Every counter change restarts this effect, so the 1 s delay only completes when
    // the audio callback stopped republishing reductions (stale data, broken tap).
    LaunchedEffect(transportActive, reductionUpdateBlocks) {
        if (!transportActive) {
            reductionsStale = false
            return@LaunchedEffect
        }
        reductionsStale = false
        delay(1000)
        reductionsStale = true
    }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = StudioColors.SurfaceElevated,
        contentColor = StudioColors.TextPrimary,
        modifier = Modifier.testTag("channel_eq_sheet"),
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .heightIn(max = 520.dp)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            // Header: track name, On/Off, Reset, Close.
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = trackName,
                        style = StudioText.Mono,
                        color = StudioColors.TextPrimary,
                    )
                    // Item 4g: the header names the shown track signal and its unit.
                    Text(
                        text = "дБ относительно полной шкалы (dBFS)",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                        modifier = Modifier.testTag("eq_units"),
                    )
                }
                FxToggle(
                    label = if (eq.enabled) "EQ On" else "EQ Off",
                    checked = eq.enabled,
                    testTag = "eq_enabled_toggle",
                    onCheckedChange = { onCommit(eq.copy(enabled = !eq.enabled)) },
                )
                if (onToggleSolo != null) {
                    FxToggle(
                        label = "Solo",
                        checked = trackSolo,
                        testTag = "eq_solo_toggle",
                        onCheckedChange = onToggleSolo,
                    )
                }
                StudioToolButton(
                    label = "Reset",
                    testTag = "eq_reset",
                    onClick = { onCommit(DefaultChannelEq) },
                )
                // Spec 014: the graph can be opened full screen for a detailed look.
                StudioToolButton(
                    label = "⛶",
                    testTag = "eq_expand_button",
                    onClick = { fullscreen = true },
                )
                StudioToolButton(
                    label = "✕",
                    testTag = "eq_close",
                    onClick = onDismiss,
                )
            }

            if (stylePresetName != null) {
                Text(
                    text = "Стиль: $stylePresetName",
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                )
                // Spec 014: intensity scales the authored depths; 0 % is a bypass.
                if (onStyleIntensityChange != null) {
                    FxSlider(
                        label = "Выраженность",
                        valueText = "${(styleIntensity * 100f).roundToInt()} %",
                        position = (styleIntensity / 2f).coerceIn(0f, 1f),
                        onPositionChange = { onStyleIntensityChange(it * 2f) },
                        onReset = { onStyleIntensityChange(1f) },
                        onDragStart = onEditStart,
                        onDragEnd = onEditEnd,
                        testTag = "style_intensity_slider",
                    )
                }
                // Spec 014: A/B bypass of the whole style chain. Listening aid only:
                // the saved intensity is untouched and no undo step is created.
                if (onToggleStyleBypass != null) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        FxToggle(
                            label = if (styleBypass) "A/B: стиль выкл" else "A/B: стиль вкл",
                            checked = styleBypass,
                            testTag = "eq_bypass_toggle",
                            onCheckedChange = onToggleStyleBypass,
                        )
                        Text(
                            text = if (styleBypass) {
                                "Нажмите, чтобы снова включить стиль"
                            } else {
                                "Нажмите, чтобы временно отключить стиль"
                            },
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextMuted,
                        )
                    }
                }
            }

            ChannelEqCurveCanvas(
                curveDb = curveDb,
                enabled = eq.enabled,
                dynamicEqBands = dynamicEqBands,
                dynamicEqReductions = visibleDynamicReductions,
                unmaskBands = unmaskBands,
                unmaskReductions = visibleUnmaskReductions,
                formantFreqs = formantFreqs,
                spectrumEnabled = spectrumEnabled,
                spectrumPoints = if (spectrumEnabled) spectrumPoints else emptyList(),
                unmaskingMode = unmaskingMode,
                unsafeBands = unsafeBands,
                silent = silent,
            )
            if (spectrumSourceDescription.isNotBlank()) {
                Text(
                    text = "Спектр: $spectrumSourceDescription",
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                    modifier = Modifier.testTag("eq_spectrum_source"),
                )
            }
            EqGraphNotes(
                eq = eq,
                dynamicEqBands = dynamicEqBands,
                dynamicEqReductions = visibleDynamicReductions,
                unmaskBands = unmaskBands,
                unmaskReductions = visibleUnmaskReductions,
                unmaskingMode = unmaskingMode,
                unsafeBands = unsafeBands,
                silent = silent,
                selectedTrackRole = selectedTrackRole,
            )
            // Spec 014: the numeric values of the channel EQ, always visible.
            Text(
                text = "HPF %.0f Гц · Low %+.1f дБ · Mid %+.1f дБ @ %.0f Гц · High %+.1f дБ".format(
                    eq.hpfFreqHz,
                    eq.lowGainDb,
                    eq.midGainDb,
                    eq.midFreqHz,
                    eq.highGainDb,
                ),
                style = StudioText.MonoSmall,
                color = StudioColors.TextMuted,
                modifier = Modifier.testTag("eq_values_summary"),
            )

            // Spec 014: the formants are either measured from the recording or taken
            // from the preset; the note says which one is on screen.
            if (formantFreqs.isNotEmpty()) {
                Text(
                    text = if (formantsMeasured) {
                        "Форманты измерены по записи вокала"
                    } else {
                        "Типовые форманты из пресета, не подбираются по записи"
                    },
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                    modifier = Modifier.testTag("formant_note"),
                )
                Text(
                    text = formantFreqs.joinToString(", ") { "$it Гц" },
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                    modifier = Modifier.testTag("formant_values"),
                )
            }

            // Spec 014: spectrum toggle.
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.End,
            ) {
                StudioToolButton(
                    label = if (spectrumEnabled) "Spectrum On" else "Spectrum Off",
                    testTag = "eq_spectrum_toggle",
                    onClick = { spectrumEnabled = !spectrumEnabled },
                )
            }

            // Spec 014: live per-band reduction readouts (large font), each on its own line.
            if (dynamicEqBands.isNotEmpty()) {
                Column(modifier = Modifier.fillMaxWidth()) {
                    dynamicEqBands.forEachIndexed { index, band ->
                        val reduction = formatAppliedReduction(visibleDynamicReductions, dynamicEqBands.size, index)
                        Text(
                            text = if (reductionsStale || reduction == null) {
                                "${band.frequencyHz.toInt()} Гц: нет данных"
                            } else {
                                "${band.frequencyHz.toInt()} Гц: $reduction"
                            },
                            style = StudioText.MonoLarge,
                            color = StudioColors.StatusWarning,
                            modifier = Modifier.testTag("dynamic_eq_reduction_$index"),
                        )
                        // Spec 014: the numeric parameters of the band.
                        Text(
                            text = "%.0f Гц · Q %.1f · порог %.0f дБ · ratio %.1f · до %.1f дБ".format(
                                band.frequencyHz,
                                band.q,
                                band.thresholdDb,
                                band.ratio,
                                band.depthDb,
                            ),
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextMuted,
                            modifier = Modifier.testTag("dynamic_eq_band_$index"),
                        )
                    }
                }
            }
            if (unmaskBands.isNotEmpty()) {
                Column(modifier = Modifier.fillMaxWidth()) {
                    unmaskBands.forEachIndexed { index, band ->
                        val reduction = formatAppliedReduction(visibleUnmaskReductions, unmaskBands.size, index)
                        Text(
                            text = if (reductionsStale || reduction == null) {
                                "${band.frequencyHz.toInt()} Гц: нет данных"
                            } else {
                                "${band.frequencyHz.toInt()} Гц: $reduction"
                            },
                            style = StudioText.MonoLarge,
                            color = StudioColors.Solo,
                            modifier = Modifier.testTag("unmask_reduction_$index"),
                        )
                        // Spec 014: the numeric parameters of the band.
                        Text(
                            text = "%.0f Гц · Q %.1f · порог %.0f дБ · ratio %.1f · до %.1f дБ".format(
                                band.frequencyHz,
                                band.q,
                                band.thresholdDb,
                                band.ratio,
                                band.maxReductionDb,
                            ),
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextMuted,
                            modifier = Modifier.testTag("unmask_band_$index"),
                        )
                    }
                }
            }

            // HPF: toggle + logarithmic frequency slider (20..300 Hz, default 80 Hz).
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                FxToggle(
                    label = "HPF",
                    checked = eq.hpfEnabled,
                    testTag = "eq_hpf_toggle",
                    onCheckedChange = { onCommit(eq.copy(hpfEnabled = !eq.hpfEnabled)) },
                )
                Text(
                    text = "%.0f Hz".format(eq.hpfFreqHz),
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextPrimary,
                )
            }
            FxSlider(
                label = "HPF Frequency",
                valueText = "%.0f Hz".format(eq.hpfFreqHz),
                position = eqFreqToLogPosition(eq.hpfFreqHz, 20f, 300f),
                onPositionChange = { position ->
                    onEqChange(eq.copy(hpfFreqHz = eqLogPositionToFreq(position, 20f, 300f)))
                },
                onReset = { onCommit(eq.copy(hpfFreqHz = 80f)) },
                onDragStart = onEditStart,
                onDragEnd = onEditEnd,
                testTag = "eq_hpf_freq_slider",
                numericValue = eq.hpfFreqHz,
                numericMin = 20f,
                numericMax = 300f,
                numericDecimals = 0,
                onNumericCommit = { v -> onCommit(eq.copy(hpfFreqHz = v)) },
            )

            FxSlider(
                label = "Low · 120 Hz Shelf",
                valueText = "%+.1f dB".format(eq.lowGainDb),
                position = eqRangeToPosition(eq.lowGainDb, -12f, 12f),
                onPositionChange = { position ->
                    onEqChange(eq.copy(lowGainDb = eqPositionToRange(position, -12f, 12f)))
                },
                onReset = { onCommit(eq.copy(lowGainDb = 0f)) },
                onDragStart = onEditStart,
                onDragEnd = onEditEnd,
                testTag = "eq_low_gain_slider",
                numericValue = eq.lowGainDb,
                numericMin = -12f,
                numericMax = 12f,
                numericDecimals = 1,
                onNumericCommit = { v -> onCommit(eq.copy(lowGainDb = v)) },
            )

            FxSlider(
                label = "Mid Frequency",
                valueText = "%.0f Hz".format(eq.midFreqHz),
                position = eqFreqToLogPosition(eq.midFreqHz, 250f, 6000f),
                onPositionChange = { position ->
                    onEqChange(eq.copy(midFreqHz = eqLogPositionToFreq(position, 250f, 6000f)))
                },
                onReset = { onCommit(eq.copy(midFreqHz = 1000f)) },
                onDragStart = onEditStart,
                onDragEnd = onEditEnd,
                testTag = "eq_mid_freq_slider",
                numericValue = eq.midFreqHz,
                numericMin = 250f,
                numericMax = 6000f,
                numericDecimals = 0,
                onNumericCommit = { v -> onCommit(eq.copy(midFreqHz = v)) },
            )

            FxSlider(
                label = "Mid Gain · Peaking Q 1.0",
                valueText = "%+.1f dB".format(eq.midGainDb),
                position = eqRangeToPosition(eq.midGainDb, -12f, 12f),
                onPositionChange = { position ->
                    onEqChange(eq.copy(midGainDb = eqPositionToRange(position, -12f, 12f)))
                },
                onReset = { onCommit(eq.copy(midGainDb = 0f)) },
                onDragStart = onEditStart,
                onDragEnd = onEditEnd,
                testTag = "eq_mid_gain_slider",
                numericValue = eq.midGainDb,
                numericMin = -12f,
                numericMax = 12f,
                numericDecimals = 1,
                onNumericCommit = { v -> onCommit(eq.copy(midGainDb = v)) },
            )

            FxSlider(
                label = "High · 8 kHz Shelf",
                valueText = "%+.1f dB".format(eq.highGainDb),
                position = eqRangeToPosition(eq.highGainDb, -12f, 12f),
                onPositionChange = { position ->
                    onEqChange(eq.copy(highGainDb = eqPositionToRange(position, -12f, 12f)))
                },
                onReset = { onCommit(eq.copy(highGainDb = 0f)) },
                onDragStart = onEditStart,
                onDragEnd = onEditEnd,
                testTag = "eq_high_gain_slider",
                numericValue = eq.highGainDb,
                numericMin = -12f,
                numericMax = 12f,
                numericDecimals = 1,
                onNumericCommit = { v -> onCommit(eq.copy(highGainDb = v)) },
            )

            Spacer(modifier = Modifier.height(4.dp))
        }
    }

    // Spec 014: the full-screen graph. The sheet stays open underneath, so every
    // live value (curve, spectrum, reductions) keeps updating.
    if (fullscreen) {
        Dialog(
            onDismissRequest = { fullscreen = false },
            properties = DialogProperties(usePlatformDefaultWidth = false),
        ) {
            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .background(StudioColors.SurfaceElevated)
                    .windowInsetsPadding(WindowInsets.safeDrawing)
                    .padding(horizontal = 12.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            text = "$trackName · EQ",
                            style = StudioText.Mono,
                            color = StudioColors.TextPrimary,
                        )
                        Text(
                            text = "дБ относительно полной шкалы (dBFS)",
                            style = StudioText.MonoSmall,
                            color = StudioColors.TextMuted,
                        )
                    }
                    StudioToolButton(
                        label = "✕",
                        testTag = "eq_fullscreen_close",
                        onClick = { fullscreen = false },
                    )
                }
                // Same state variables as the sheet canvas: the full-screen view cannot
                // drift from the normal one, it only gets more room.
                ChannelEqCurveCanvas(
                    curveDb = curveDb,
                    enabled = eq.enabled,
                    modifier = Modifier.weight(1f),
                    height = null,
                    dynamicEqBands = dynamicEqBands,
                    dynamicEqReductions = visibleDynamicReductions,
                    unmaskBands = unmaskBands,
                    unmaskReductions = visibleUnmaskReductions,
                    formantFreqs = formantFreqs,
                    spectrumEnabled = spectrumEnabled,
                    spectrumPoints = if (spectrumEnabled) spectrumPoints else emptyList(),
                    unmaskingMode = unmaskingMode,
                    unsafeBands = unsafeBands,
                    silent = silent,
                )
                EqGraphNotes(
                    eq = eq,
                    dynamicEqBands = dynamicEqBands,
                    dynamicEqReductions = visibleDynamicReductions,
                    unmaskBands = unmaskBands,
                    unmaskReductions = visibleUnmaskReductions,
                    unmaskingMode = unmaskingMode,
                    unsafeBands = unsafeBands,
                    silent = silent,
                    selectedTrackRole = selectedTrackRole,
                )
                if (spectrumSourceDescription.isNotBlank()) {
                    Text(
                        text = "Спектр: $spectrumSourceDescription",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                        modifier = Modifier.testTag("eq_fullscreen_spectrum_source"),
                    )
                }
                Text(
                    text = "HPF %.0f Гц · Low %+.1f дБ · Mid %+.1f дБ @ %.0f Гц · High %+.1f дБ".format(
                        eq.hpfFreqHz,
                        eq.lowGainDb,
                        eq.midGainDb,
                        eq.midFreqHz,
                        eq.highGainDb,
                    ),
                    style = StudioText.MonoSmall,
                    color = StudioColors.TextMuted,
                    modifier = Modifier.testTag("eq_fullscreen_values"),
                )
                if (dynamicEqBands.isNotEmpty()) {
                    Column(modifier = Modifier.fillMaxWidth()) {
                        dynamicEqBands.forEachIndexed { index, band ->
                            val reduction = formatAppliedReduction(
                                visibleDynamicReductions, dynamicEqBands.size, index,
                            ) ?: "нет текущей телеметрии"
                            Text(
                                text = "Dynamic · конфигурация %.0f Гц · Q %.1f · порог %.0f дБ · ratio %.1f · " +
                                    "применяется %s".format(
                                    band.frequencyHz,
                                    band.q,
                                    band.thresholdDb,
                                    band.ratio,
                                    reduction,
                                ),
                                style = StudioText.MonoSmall,
                                color = StudioColors.StatusWarning,
                                modifier = Modifier.testTag("eq_fullscreen_dynamic_$index"),
                            )
                        }
                    }
                }
                if (unmaskBands.isNotEmpty()) {
                    Column(modifier = Modifier.fillMaxWidth()) {
                        unmaskBands.forEachIndexed { index, band ->
                            val reduction = formatAppliedReduction(
                                visibleUnmaskReductions, unmaskBands.size, index,
                            ) ?: "нет текущей телеметрии"
                            Text(
                                text = "Unmask · конфигурация %.0f Гц · применяется %s".format(
                                    band.frequencyHz,
                                    reduction,
                                ),
                                style = StudioText.MonoSmall,
                                color = StudioColors.Solo,
                                modifier = Modifier.testTag("eq_fullscreen_unmask_$index"),
                            )
                        }
                    }
                }
                Spacer(modifier = Modifier.height(4.dp))
            }
        }
    }
}

/**
 * Live EQ graph (Spec 014): log-frequency axis 20 Hz – 20 kHz with 50 Hz … 10 kHz
 * grid, level axis -60 … +12 dBFS with horizontal lines, the track spectrum, the
 * current dynamic reduction and the channel EQ response. Labels live in the axis
 * margins and the legend below the plot, so they never sit on top of a curve.
 */
@Composable
private fun ChannelEqCurveCanvas(
    curveDb: FloatArray?,
    enabled: Boolean,
    modifier: Modifier = Modifier,
    height: Dp? = 130.dp,
    dynamicEqBands: List<StyleBand> = emptyList(),
    dynamicEqReductions: List<Float> = emptyList(),
    unmaskBands: List<StyleUnmaskBand> = emptyList(),
    unmaskReductions: List<Float> = emptyList(),
    formantFreqs: List<Int> = emptyList(),
    spectrumEnabled: Boolean = true,
    spectrumPoints: List<Float> = emptyList(),
    unmaskingMode: String = "sidechain_dynamic",
    unsafeBands: List<EqBandWarning> = emptyList(),
    silent: Boolean = false,
) {
    val textMeasurer = rememberTextMeasurer()
    val density = LocalDensity.current
    val axisLeft = with(density) { 34.dp.toPx() }
    val axisRight = with(density) { 6.dp.toPx() }
    val axisTop = with(density) { 6.dp.toPx() }
    val axisBottom = with(density) { 16.dp.toPx() }

    var touchReadout by remember { mutableStateOf<Pair<Double, Float>?>(null) }
    var lastTouchNanos by remember { mutableLongStateOf(0L) }
    val currentTouch by rememberUpdatedState<(Offset, Float, Float) -> Unit> {
            offset, width, heightPx ->
        // Item 4d: touch readout, throttled to 30 Hz so a drag cannot outpace the UI.
        val now = System.nanoTime()
        if (now - lastTouchNanos >= 33_000_000L) {
            lastTouchNanos = now
            touchReadout = eqGraphFreqAtX(offset.x, width, axisLeft, axisRight) to
                eqGraphDbAtY(offset.y, heightPx, axisTop, axisBottom)
        }
    }

    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .then(if (height != null) Modifier.height(height) else Modifier)
            .background(StudioColors.Surface, RoundedCornerShape(6.dp))
            .testTag("eq_curve_canvas")
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    currentTouch(down.position, size.width.toFloat(), size.height.toFloat())
                    down.consume()
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) break
                        currentTouch(change.position, size.width.toFloat(), size.height.toFloat())
                        change.consume()
                    }
                }
            },
    ) {
        val width = size.width
        val heightPx = size.height
        val plotRight = width - axisRight
        val plotBottom = heightPx - axisBottom
        val axisStyle = TextStyle(color = StudioColors.TextMuted, fontSize = 9.sp)

        fun drawLabel(text: String, x: Float, y: Float, style: TextStyle = axisStyle) {
            val layout = textMeasurer.measure(text, style)
            drawText(layout, topLeft = Offset(x, y))
        }

        // Frequency grid and labels (item 4a).
        EqFrequencyGridHz.forEach { freq ->
            val x = eqGraphXForFreq(freq, width, axisLeft, axisRight)
            drawLine(
                color = StudioColors.Border,
                start = Offset(x, axisTop),
                end = Offset(x, plotBottom),
                strokeWidth = 0.5.dp.toPx(),
            )
        }
        val freqLabels = EqFrequencyGridHz.map { freq ->
            val text = formatEqFrequency(freq)
            val layout = textMeasurer.measure(text, axisStyle)
            val x = (eqGraphXForFreq(freq, width, axisLeft, axisRight) - layout.size.width / 2f)
                .coerceIn(axisLeft, plotRight - layout.size.width)
            EqGraphLabel(
                id = "f$freq",
                text = text,
                x = x,
                y = plotBottom + 1.dp.toPx(),
                width = layout.size.width.toFloat(),
                height = layout.size.height.toFloat(),
            )
        }
        placeEqGraphLabels(freqLabels, axisLeft, plotBottom, plotRight, heightPx,
            gap = 1.dp.toPx()).forEach { label ->
            drawLabel(label.text, label.x, label.y)
        }

        // Level grid and labels (item 4b).
        EqLevelGridDb.forEach { db ->
            val y = eqGraphYForDb(db, heightPx, axisTop, axisBottom)
            drawLine(
                color = if (db == 0f) StudioColors.BarLine else StudioColors.Border,
                start = Offset(axisLeft, y),
                end = Offset(plotRight, y),
                strokeWidth = if (db == 0f) 1.dp.toPx() else 0.5.dp.toPx(),
            )
        }
        val levelLabels = EqLevelGridDb.map { db ->
            val text = formatEqLevel(db)
            val layout = textMeasurer.measure(text, axisStyle)
            EqGraphLabel(
                id = "l$db",
                text = text,
                x = (axisLeft - 2.dp.toPx() - layout.size.width).coerceAtLeast(0f),
                y = (eqGraphYForDb(db, heightPx, axisTop, axisBottom) - layout.size.height / 2f)
                    .coerceIn(axisTop, plotBottom - layout.size.height),
                width = layout.size.width.toFloat(),
                height = layout.size.height.toFloat(),
            )
        }
        placeEqGraphLabels(levelLabels, 0f, axisTop, axisLeft, plotBottom).forEach { label ->
            drawLabel(label.text, label.x, label.y)
        }

        drawRect(
            color = StudioColors.Border,
            topLeft = Offset(axisLeft, axisTop),
            size = Size(plotRight - axisLeft, plotBottom - axisTop),
            style = Stroke(width = 1.dp.toPx()),
        )

        clipRect(left = axisLeft, top = axisTop, right = plotRight, bottom = plotBottom) {
            // Style preset bands: vertical guides for Dynamic EQ and unmasking.
            dynamicEqBands.forEach { band ->
                val x = eqGraphXForFreq(band.frequencyHz.toDouble(), width, axisLeft, axisRight)
                drawLine(
                    color = StudioColors.StatusWarning.copy(alpha = 0.6f),
                    start = Offset(x, axisTop),
                    end = Offset(x, plotBottom),
                    strokeWidth = 1.dp.toPx(),
                )
            }
            unmaskBands.forEach { band ->
                val x = eqGraphXForFreq(band.frequencyHz.toDouble(), width, axisLeft, axisRight)
                drawLine(
                    color = StudioColors.Solo.copy(alpha = 0.6f),
                    start = Offset(x, axisTop),
                    end = Offset(x, plotBottom),
                    strokeWidth = 1.dp.toPx(),
                )
            }
            // Item 1: warning marker on every band that pushes the track over the safe peak.
            unsafeBands.forEach { band ->
                val x = eqGraphXForFreq(band.frequencyHz.toDouble(), width, axisLeft, axisRight)
                val y = eqGraphYForDb(band.gainDb, heightPx, axisTop, axisBottom)
                drawLine(
                    color = StudioColors.StatusWarning,
                    start = Offset(x, axisTop),
                    end = Offset(x, plotBottom),
                    strokeWidth = 1.5.dp.toPx(),
                )
                drawCircle(StudioColors.StatusWarning, radius = 3.dp.toPx(), center = Offset(x, y))
            }
            formantFreqs.forEach { freq ->
                val x = eqGraphXForFreq(freq.toDouble(), width, axisLeft, axisRight)
                drawLine(
                    color = StudioColors.TextMuted.copy(alpha = 0.5f),
                    start = Offset(x, axisTop),
                    end = Offset(x, plotBottom),
                    strokeWidth = 1.dp.toPx(),
                )
            }

            // Spectrum of the selected track, in dBFS on the shared level axis.
            if (spectrumEnabled && spectrumPoints.isNotEmpty()) {
                val spectrumMax = spectrumPoints.maxOrNull() ?: -120f
                if (spectrumMax.isFinite() && spectrumMax > -110f) {
                    val path = Path()
                    var started = false
                    spectrumPoints.forEachIndexed { index, db ->
                        val freq = EqCurveFreqsHz.getOrElse(index) { 1000.0 }
                        val x = eqGraphXForFreq(freq, width, axisLeft, axisRight)
                        val y = eqGraphYForDb(db, heightPx, axisTop, axisBottom)
                        if (!started) {
                            path.moveTo(x, y)
                            started = true
                        } else {
                            path.lineTo(x, y)
                        }
                    }
                    drawPath(
                        path,
                        StudioColors.TextMuted.copy(alpha = 0.5f),
                        style = Stroke(width = 1.dp.toPx()),
                    )
                }
            }

            // Current dynamic reduction. Below the silence threshold the native path
            // does not attenuate, so the curve is not drawn at all (item 3).
            if (!silent && (dynamicEqBands.isNotEmpty() || unmaskBands.isNotEmpty())) {
                val maskPath = Path()
                var startedMask = false
                EqCurveFreqsHz.forEach { freq ->
                    val x = eqGraphXForFreq(freq, width, axisLeft, axisRight)
                    var db = 0f
                    dynamicEqBands.forEachIndexed { bi, band ->
                        val r = dynamicEqReductions.getOrElse(bi) { 0f }
                        val dist = (ln(freq) - ln(band.frequencyHz.toDouble()))
                        db += (r * kotlin.math.exp(-(dist * dist) / (2.0 * 0.5 * 0.5))).toFloat()
                    }
                    unmaskBands.forEachIndexed { bi, band ->
                        // Static mode still has live applied telemetry (including smoothing
                        // and A/B bypass); preset depth is not the currently applied gain.
                        db += appliedStyleBandAtFrequency(
                            freq,
                            band.frequencyHz.toDouble(),
                            unmaskReductions.getOrElse(bi) { 0f },
                        )
                    }
                    val y = eqGraphYForDb(db, heightPx, axisTop, axisBottom)
                    if (!startedMask) {
                        maskPath.moveTo(x, y)
                        startedMask = true
                    } else {
                        maskPath.lineTo(x, y)
                    }
                }
                drawPath(maskPath, StudioColors.Solo, style = Stroke(width = 2.dp.toPx()))
            }

            // Channel EQ response with a translucent fill down to 0 dB.
            val curve = curveDb
            if (enabled && curve != null && curve.size == EqCurvePoints) {
                val path = Path()
                val fillPath = Path()
                var started = false
                curve.forEachIndexed { index, db ->
                    val x = eqGraphXForFreq(EqCurveFreqsHz[index], width, axisLeft, axisRight)
                    val y = eqGraphYForDb(db, heightPx, axisTop, axisBottom)
                    if (!started) {
                        path.moveTo(x, y)
                        fillPath.moveTo(x, eqGraphYForDb(0f, heightPx, axisTop, axisBottom))
                        fillPath.lineTo(x, y)
                        started = true
                    } else {
                        path.lineTo(x, y)
                        fillPath.lineTo(x, y)
                    }
                }
                fillPath.lineTo(plotRight, eqGraphYForDb(0f, heightPx, axisTop, axisBottom))
                fillPath.close()
                drawPath(fillPath, StudioColors.Selection.copy(alpha = 0.16F))
                drawPath(path, StudioColors.Selection, style = Stroke(width = 2.dp.toPx()))
            }
        }

        // Touch crosshair and readout (item 4d).
        touchReadout?.let { (freq, db) ->
            val x = eqGraphXForFreq(freq, width, axisLeft, axisRight)
            val y = eqGraphYForDb(db, heightPx, axisTop, axisBottom)
            drawLine(
                color = StudioColors.Selection.copy(alpha = 0.5f),
                start = Offset(x, axisTop),
                end = Offset(x, plotBottom),
                strokeWidth = 0.5.dp.toPx(),
            )
            drawLine(
                color = StudioColors.Selection.copy(alpha = 0.5f),
                start = Offset(axisLeft, y),
                end = Offset(plotRight, y),
                strokeWidth = 0.5.dp.toPx(),
            )
            val text = "${formatEqFrequency(freq)} Гц · ${formatEqGainDb(db)}"
            val style = axisStyle.copy(color = StudioColors.TextPrimary)
            val layout = textMeasurer.measure(text, style)
            val pad = 2.dp.toPx()
            val tx = (plotRight - layout.size.width - pad).coerceAtLeast(axisLeft + pad)
            val ty = axisTop + pad
            drawRect(
                color = StudioColors.Surface.copy(alpha = 0.85f),
                topLeft = Offset(tx - pad, ty - pad),
                size = Size(layout.size.width + 2f * pad, layout.size.height + 2f * pad),
            )
            drawText(layout, topLeft = Offset(tx, ty))
        }
    }
}

/** Legend, boost warning and silence note shared by the sheet and full-screen graph. */
@Composable
private fun EqGraphNotes(
    eq: ChannelEqUi,
    dynamicEqBands: List<StyleBand>,
    dynamicEqReductions: List<Float>,
    unmaskBands: List<StyleUnmaskBand>,
    unmaskReductions: List<Float>,
    unmaskingMode: String,
    unsafeBands: List<EqBandWarning>,
    silent: Boolean,
    selectedTrackRole: String,
) {
    if (eq.enabled) {
        val parts = buildList {
            if (eq.hpfEnabled) add("HPF ${formatEqFrequency(eq.hpfFreqHz.toDouble())} Гц")
            add("Low 120 Гц ${formatEqGainDb(eq.lowGainDb)}")
            add("Mid ${formatEqFrequency(eq.midFreqHz.toDouble())} Гц " +
                formatEqGainDb(eq.midGainDb))
            add("High 8k Гц ${formatEqGainDb(eq.highGainDb)}")
        }
        if (parts.isNotEmpty()) {
            Text(
                text = "EQ · " + parts.joinToString(" · "),
                style = StudioText.MonoSmall,
                color = StudioColors.Selection,
                modifier = Modifier.testTag("eq_band_legend"),
            )
        }
    }
    if (dynamicEqBands.isNotEmpty()) {
        val count = dynamicEqBands.size
        Text(
            text = if (dynamicEqReductions.size < count * 2) {
                "Dynamic EQ · конфигурация полос, текущая телеметрия недоступна"
            } else {
                "Dynamic · " + dynamicEqBands.mapIndexed { index, band ->
                    "${formatEqFrequency(band.frequencyHz.toDouble())} Гц " +
                        formatAppliedReduction(dynamicEqReductions, count, index)
                }.joinToString(" · ")
            },
            style = StudioText.MonoSmall,
            color = StudioColors.StatusWarning,
            modifier = Modifier.testTag("eq_dynamic_legend"),
        )
    }
    if (unmaskBands.isNotEmpty()) {
        val count = unmaskBands.size
        Text(
            text = if (unmaskReductions.size < count * 2) {
                (if (selectedTrackRole == "KEYS") "Unmasking: общая шина Keys · " else "Unmask · ") +
                    "конфигурация полос, текущая телеметрия недоступна"
            } else {
                (if (selectedTrackRole == "KEYS") "Unmasking: общая шина Keys · " else "Unmask · ") +
                    unmaskBands.mapIndexed { index, band ->
                        "${formatEqFrequency(band.frequencyHz.toDouble())} Гц " +
                            formatAppliedReduction(unmaskReductions, count, index)
                    }.joinToString(" · ")
            },
            style = StudioText.MonoSmall,
            color = StudioColors.Solo,
            modifier = Modifier.testTag("eq_unmask_legend"),
        )
    }
    if (unsafeBands.isNotEmpty()) {
        val parts = unsafeBands.joinToString(" · ") {
            "${it.label} ${formatEqFrequency(it.frequencyHz.toDouble())} Гц " +
                formatEqGainDb(it.gainDb)
        }
        Text(
            text = "Уровень выше безопасного, возможны искажения: $parts",
            style = StudioText.MonoSmall,
            color = StudioColors.StatusWarning,
            modifier = Modifier.testTag("eq_level_warning"),
        )
    }
    if (silent) {
        Text(
            text = "Тишина или фон: кривая динамической обработки скрыта " +
                "(ниже ${formatEqLevel(EqSilenceThresholdDb)} dBFS)",
            style = StudioText.MonoSmall,
            color = StudioColors.TextMuted,
            modifier = Modifier.testTag("eq_silence_note"),
        )
    }
}

private fun formatAppliedReduction(
    values: List<Float>,
    bandCount: Int,
    bandIndex: Int,
): String? {
    if (bandCount <= 0 || values.size < bandCount * 2) return null
    val (left, right) = reductionChannels(values, bandCount, bandIndex)
    return if (kotlin.math.abs(left - right) > 0.05f) {
        "L ${formatEqGainDb(left)} / R ${formatEqGainDb(right)}"
    } else {
        formatEqGainDb(left)
    }
}

// --- Master limiter dialog --------------------------------------------------------------

/**
 * Compact master limiter dialog (Spec 008, docs/UI_DESIGN.md section 5.4).
 *
 * Same gesture/undo contract as [ChannelEqSheet]: drags bracket themselves through
 * [onEditStart] / [onEditEnd], toggles and Reset push their step via [onCommit].
 */
@Composable
fun MasterLimiterDialog(
    limiter: MasterLimiterUi,
    onLimiterChange: (MasterLimiterUi) -> Unit,
    onEditStart: () -> Unit,
    onEditEnd: () -> Unit,
    onCommit: (MasterLimiterUi) -> Unit,
    onDismiss: () -> Unit,
    stylePresetName: String? = null,
) {
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = StudioColors.SurfaceElevated,
        title = {
            Text(
                text = "Master Limiter",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                if (stylePresetName != null) {
                    Text(
                        text = "Стиль: $stylePresetName",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                    )
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Text(
                        text = "Enabled",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                        modifier = Modifier.weight(1f),
                    )
                    FxToggle(
                        label = if (limiter.enabled) "On" else "Off",
                        checked = limiter.enabled,
                        testTag = "limiter_enabled_toggle",
                        onCheckedChange = { onCommit(limiter.copy(enabled = !limiter.enabled)) },
                    )
                }

                FxSlider(
                    label = "Ceiling",
                    valueText = "%.1f dB".format(limiter.ceilingDb),
                    position = eqRangeToPosition(limiter.ceilingDb, -6f, 0f),
                    onPositionChange = { position ->
                        onLimiterChange(
                            limiter.copy(ceilingDb = eqPositionToRange(position, -6f, 0f)),
                        )
                    },
                    onReset = { onCommit(limiter.copy(ceilingDb = -0.3f)) },
                    onDragStart = onEditStart,
                    onDragEnd = onEditEnd,
                    testTag = "limiter_ceiling_slider",
                    numericValue = limiter.ceilingDb,
                    numericMin = -6f,
                    numericMax = 0f,
                    numericDecimals = 1,
                    onNumericCommit = { v -> onCommit(limiter.copy(ceilingDb = v)) },
                )

                FxSlider(
                    label = "Release",
                    valueText = "%.0f ms".format(limiter.releaseMs),
                    position = eqRangeToPosition(limiter.releaseMs, 10f, 500f),
                    onPositionChange = { position ->
                        onLimiterChange(
                            limiter.copy(releaseMs = eqPositionToRange(position, 10f, 500f)),
                        )
                    },
                    onReset = { onCommit(limiter.copy(releaseMs = 80f)) },
                    onDragStart = onEditStart,
                    onDragEnd = onEditEnd,
                    testTag = "limiter_release_slider",
                    numericValue = limiter.releaseMs,
                    numericMin = 10f,
                    numericMax = 500f,
                    numericDecimals = 0,
                    onNumericCommit = { v -> onCommit(limiter.copy(releaseMs = v)) },
                )

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    StudioToolButton(
                        label = "Reset",
                        testTag = "limiter_reset",
                        onClick = { onCommit(MasterLimiterUi()) },
                    )
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.testTag("limiter_close")) {
                Text("Close", style = StudioText.MonoSmall)
            }
        },
    )
}

/**
 * Compact master reverb dialog (Spec 009, docs/UI_DESIGN.md section 5.4).
 *
 * Same gesture/undo contract as [MasterLimiterDialog]: drags bracket themselves through
 * [onEditStart] / [onEditEnd], toggles and Reset push their step via [onCommit].
 */
@Composable
fun MasterReverbDialog(
    reverb: MasterReverbUi,
    onReverbChange: (MasterReverbUi) -> Unit,
    onEditStart: () -> Unit,
    onEditEnd: () -> Unit,
    onCommit: (MasterReverbUi) -> Unit,
    onDismiss: () -> Unit,
    stylePresetName: String? = null,
) {
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = StudioColors.SurfaceElevated,
        title = {
            Text(
                text = "Master Reverb",
                style = StudioText.Mono,
                color = StudioColors.TextPrimary,
            )
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                if (stylePresetName != null) {
                    Text(
                        text = "Стиль: $stylePresetName",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                    )
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Text(
                        text = "Enabled",
                        style = StudioText.MonoSmall,
                        color = StudioColors.TextMuted,
                        modifier = Modifier.weight(1f),
                    )
                    FxToggle(
                        label = if (reverb.enabled) "On" else "Off",
                        checked = reverb.enabled,
                        testTag = "reverb_enabled_toggle",
                        onCheckedChange = { onCommit(reverb.copy(enabled = !reverb.enabled)) },
                    )
                }

                // Presets: one tap sets Room / Damping / Width / Return in a single
                // undo step (Spec 009).
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    StudioToolButton(
                        label = "Vocal Plate",
                        testTag = "reverb_preset_plate",
                        onClick = { onCommit(MasterReverbUi(enabled = true, roomSize = 0.52f, damping = 0.35f, width = 0.90f, returnGain = 0.45f)) },
                    )
                    StudioToolButton(
                        label = "Small Room",
                        testTag = "reverb_preset_room",
                        onClick = { onCommit(MasterReverbUi(enabled = true, roomSize = 0.30f, damping = 0.60f, width = 0.75f, returnGain = 0.35f)) },
                    )
                    StudioToolButton(
                        label = "Hall",
                        testTag = "reverb_preset_hall",
                        onClick = { onCommit(MasterReverbUi(enabled = true, roomSize = 0.80f, damping = 0.40f, width = 1.00f, returnGain = 0.55f)) },
                    )
                }

                FxSlider(
                    label = "Room",
                    valueText = "%.0f %%".format(reverb.roomSize * 100f),
                    position = reverb.roomSize.coerceIn(0f, 1f),
                    onPositionChange = { position ->
                        onReverbChange(reverb.copy(roomSize = position))
                    },
                    onReset = { onCommit(reverb.copy(roomSize = 0.55f)) },
                    onDragStart = onEditStart,
                    onDragEnd = onEditEnd,
                    testTag = "reverb_room_slider",
                    numericValue = reverb.roomSize,
                    numericMin = 0f,
                    numericMax = 1f,
                    numericDecimals = 2,
                    onNumericCommit = { v -> onCommit(reverb.copy(roomSize = v)) },
                )

                FxSlider(
                    label = "Damping",
                    valueText = "%.0f %%".format(reverb.damping * 100f),
                    position = reverb.damping.coerceIn(0f, 1f),
                    onPositionChange = { position ->
                        onReverbChange(reverb.copy(damping = position))
                    },
                    onReset = { onCommit(reverb.copy(damping = 0.45f)) },
                    onDragStart = onEditStart,
                    onDragEnd = onEditEnd,
                    testTag = "reverb_damping_slider",
                    numericValue = reverb.damping,
                    numericMin = 0f,
                    numericMax = 1f,
                    numericDecimals = 2,
                    onNumericCommit = { v -> onCommit(reverb.copy(damping = v)) },
                )

                FxSlider(
                    label = "Width",
                    valueText = "%.0f %%".format(reverb.width * 100f),
                    position = reverb.width.coerceIn(0f, 1f),
                    onPositionChange = { position ->
                        onReverbChange(reverb.copy(width = position))
                    },
                    onReset = { onCommit(reverb.copy(width = 1.0f)) },
                    onDragStart = onEditStart,
                    onDragEnd = onEditEnd,
                    testTag = "reverb_width_slider",
                    numericValue = reverb.width,
                    numericMin = 0f,
                    numericMax = 1f,
                    numericDecimals = 2,
                    onNumericCommit = { v -> onCommit(reverb.copy(width = v)) },
                )

                FxSlider(
                    label = "Return",
                    valueText = "%.0f %%".format(reverb.returnGain * 100f),
                    position = (reverb.returnGain / 1.5f).coerceIn(0f, 1f),
                    onPositionChange = { position ->
                        onReverbChange(reverb.copy(returnGain = position * 1.5f))
                    },
                    onReset = { onCommit(reverb.copy(returnGain = 0.50f)) },
                    onDragStart = onEditStart,
                    onDragEnd = onEditEnd,
                    testTag = "reverb_return_slider",
                    numericValue = reverb.returnGain,
                    numericMin = 0f,
                    numericMax = 1.5f,
                    numericDecimals = 2,
                    onNumericCommit = { v -> onCommit(reverb.copy(returnGain = v)) },
                )

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    StudioToolButton(
                        label = "Reset",
                        testTag = "reverb_reset",
                        onClick = { onCommit(MasterReverbUi()) },
                    )
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.testTag("reverb_close")) {
                Text("Close", style = StudioText.MonoSmall)
            }
        },
    )
}


/**
 * Transforms an LTAS spectrum (dB, size = fftSize/2 + 1) into [EqCurvePoints] curve points
 * on the [EqCurveFreqsHz] grid by nearest-bin lookup.
 */
fun spectrumBinsToCurvePoints(
    spectrum: FloatArray,
    sampleRate: Int,
    fftSize: Int,
): List<Float> {
    val bins = spectrum.size
    val binSpacing = if (fftSize > 0) sampleRate.toDouble() / fftSize.toDouble() else 1.0
    return List(EqCurvePoints) { i ->
        val freq = EqCurveFreqsHz[i]
        val idx = (freq / binSpacing).toInt().coerceIn(0, (bins - 1).coerceAtLeast(0))
        if (bins == 0) 0f else spectrum.getOrElse(idx) { 0f }
    }
}

/**
 * Y fraction of a spectrum point inside [ChannelEqCurveCanvas] (0 = top, 1 = bottom).
 *
 * The spectrum is dBFS (roughly -20…-100 dB for music) and therefore must not be drawn
 * on the EQ axis, which is clamped to ±15 dB: every bin would sit on the bottom edge.
 * Instead the curve auto-scales to its own range — the loudest bin touches the top and
 * [rangeDb] below it is the bottom.
 */
internal fun spectrumYFraction(db: Float, maxDb: Float, rangeDb: Float = 80f): Float {
    if (!db.isFinite() || !maxDb.isFinite() || rangeDb <= 0f) {
        return 1f
    }
    val floorDb = maxDb - rangeDb
    val normalized = (db.coerceIn(floorDb, maxDb) - floorDb) / rangeDb
    return (1f - normalized).coerceIn(0f, 1f)
}
