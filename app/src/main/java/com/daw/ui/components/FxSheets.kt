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
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.daw.ui.studio.ChannelEqUi
import com.daw.ui.studio.StyleBand
import com.daw.ui.studio.StyleUnmaskBand
import com.daw.ui.studio.DefaultChannelEq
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
    onStyleBypassChange: ((Boolean) -> Unit)? = null,
    spectrumReader: (suspend () -> List<Float>)? = null,
    dynamicReductionReader: (suspend () -> List<Float>)? = null,
    unmaskReductionReader: (suspend () -> List<Float>)? = null,
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    var curveDb by remember { mutableStateOf<FloatArray?>(null) }
    var spectrumEnabled by remember { mutableStateOf(true) }
    // Spec 014: the full-screen graph mode (the sheet stays open underneath).
    var fullscreen by remember { mutableStateOf(false) }
    var spectrumPoints by remember { mutableStateOf<List<Float>>(emptyList()) }
    var lastSpectrumFrameStamp by remember { mutableStateOf(0L) }
    var liveDynamicReductions by remember { mutableStateOf(dynamicEqReductions) }
    var liveUnmaskReductions by remember { mutableStateOf(unmaskReductions) }
    // Spec 014: true when the reduction publication counter has not advanced for >1 s
    // while the transport runs. A frozen value must not be shown as a live 0,0 dB.
    var reductionsStale by remember { mutableStateOf(false) }

    // The curve re-samples on every parameter change (64 analytic magnitude evaluations
    // through the JNI bridge - microseconds of work, safe even at drag rate).
    LaunchedEffect(eq) {
        curveDb = runCatching { sampleCurve(eq) }.getOrNull()
    }

    LaunchedEffect(spectrumEnabled, transportActive, spectrumReader, spectrumFrameStampReader) {
        while (isActive && spectrumEnabled) {
            if (transportActive && spectrumReader != null) {
                val stamp = spectrumFrameStampReader?.invoke() ?: 0L
                val sr = if (sampleRate > 0) sampleRate else 48000
                val ageMs = if (stamp > 0L && transportPlayheadFrames >= stamp) {
                    (transportPlayheadFrames - stamp) * 1000.0 / sr.toDouble()
                } else 0.0
                val fresh = stamp <= 0L || ageMs <= 200.0
                val newer = stamp <= 0L || stamp >= lastSpectrumFrameStamp
                if (fresh && newer) {
                    spectrumPoints = spectrumReader()
                    if (stamp > 0L) lastSpectrumFrameStamp = stamp
                } else {
                    spectrumPoints = emptyList()
                }
            } else {
                spectrumPoints = emptyList()
                lastSpectrumFrameStamp = 0L
            }
            delay(34)
        }
        spectrumPoints = emptyList()
    }

    LaunchedEffect(transportActive, dynamicReductionReader, unmaskReductionReader) {
        while (isActive) {
            if (transportActive) {
                dynamicReductionReader?.let { liveDynamicReductions = it() }
                unmaskReductionReader?.let { liveUnmaskReductions = it() }
            }
            delay(34)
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
                Text(
                    text = trackName,
                    style = StudioText.Mono,
                    color = StudioColors.TextPrimary,
                    modifier = Modifier.weight(1f),
                )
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
                if (onStyleBypassChange != null) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        FxToggle(
                            label = if (styleBypass) "A/B: стиль выкл" else "A/B: стиль вкл",
                            checked = styleBypass,
                            testTag = "eq_bypass_toggle",
                            onCheckedChange = { onStyleBypassChange(!styleBypass) },
                        )
                        Text(
                            text = if (styleBypass) {
                                "Стиль приглушён, остальная цепочка работает"
                            } else {
                                "Нажми для сравнения со стилем"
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
                dynamicEqReductions = liveDynamicReductions,
                unmaskBands = unmaskBands,
                unmaskReductions = liveUnmaskReductions,
                formantFreqs = formantFreqs,
                spectrumEnabled = spectrumEnabled,
                spectrumPoints = if (spectrumEnabled) spectrumPoints else emptyList(),
                unmaskingMode = unmaskingMode,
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
                        val reduction = liveDynamicReductions.getOrElse(index) { 0f }
                        Text(
                            text = if (reductionsStale) {
                                "${band.frequencyHz.toInt()} Гц: нет данных"
                            } else {
                                "${band.frequencyHz.toInt()} Гц: %.1f dB".format(reduction)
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
            if (unmaskBands.isNotEmpty() && unmaskingMode == "sidechain_dynamic") {
                Column(modifier = Modifier.fillMaxWidth()) {
                    unmaskBands.forEachIndexed { index, band ->
                        val reduction = liveUnmaskReductions.getOrElse(index) { 0f }
                        Text(
                            text = if (reductionsStale) {
                                "${band.frequencyHz.toInt()} Гц: нет данных"
                            } else {
                                "${band.frequencyHz.toInt()} Гц: %.1f dB".format(reduction)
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
                    Text(
                        text = "$trackName · EQ",
                        style = StudioText.Mono,
                        color = StudioColors.TextPrimary,
                        modifier = Modifier.weight(1f),
                    )
                    StudioToolButton(
                        label = "✕",
                        testTag = "eq_fullscreen_close",
                        onClick = { fullscreen = false },
                    )
                }
                ChannelEqCurveCanvas(
                    curveDb = curveDb,
                    enabled = eq.enabled,
                    height = 320.dp,
                    dynamicEqBands = dynamicEqBands,
                    dynamicEqReductions = liveDynamicReductions,
                    unmaskBands = unmaskBands,
                    unmaskReductions = liveUnmaskReductions,
                    formantFreqs = formantFreqs,
                    spectrumEnabled = spectrumEnabled,
                    spectrumPoints = if (spectrumEnabled) spectrumPoints else emptyList(),
                    unmaskingMode = unmaskingMode,
                )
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
                            val reduction = liveDynamicReductions.getOrElse(index) { 0f }
                            Text(
                                text = "Dynamic %.0f Гц · Q %.1f · порог %.0f дБ · ratio %.1f · " +
                                    "до %.1f дБ · сейчас %.1f дБ".format(
                                    band.frequencyHz,
                                    band.q,
                                    band.thresholdDb,
                                    band.ratio,
                                    band.depthDb,
                                    reduction,
                                ),
                                style = StudioText.MonoSmall,
                                color = StudioColors.StatusWarning,
                                modifier = Modifier.testTag("eq_fullscreen_dynamic_$index"),
                            )
                        }
                    }
                }
                if (unmaskBands.isNotEmpty() && unmaskingMode == "sidechain_dynamic") {
                    Column(modifier = Modifier.fillMaxWidth()) {
                        unmaskBands.forEachIndexed { index, band ->
                            val reduction = liveUnmaskReductions.getOrElse(index) { 0f }
                            Text(
                                text = "Keys %.0f Гц · Q %.1f · порог %.0f дБ · ratio %.1f · " +
                                    "до %.1f дБ · сейчас %.1f дБ".format(
                                    band.frequencyHz,
                                    band.q,
                                    band.thresholdDb,
                                    band.ratio,
                                    band.maxReductionDb,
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
 * Live magnitude-response canvas of the channel EQ: log-frequency axis 20 Hz – 20 kHz,
 * amplitude axis -15 .. +15 dB, grid lines at 100 Hz / 1 kHz / 10 kHz and
 * +12 / +6 / 0 / -6 / -12 dB (Spec 008).
 */
@Composable
private fun ChannelEqCurveCanvas(
    curveDb: FloatArray?,
    enabled: Boolean,
    modifier: Modifier = Modifier,
    height: Dp = 130.dp,
    dynamicEqBands: List<StyleBand> = emptyList(),
    dynamicEqReductions: List<Float> = emptyList(),
    unmaskBands: List<StyleUnmaskBand> = emptyList(),
    unmaskReductions: List<Float> = emptyList(),
    formantFreqs: List<Int> = emptyList(),
    spectrumEnabled: Boolean = true,
    spectrumPoints: List<Float> = emptyList(),
    unmaskingMode: String = "sidechain_dynamic",
) {
    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .height(height)
            .background(StudioColors.Surface, RoundedCornerShape(6.dp))
            .testTag("eq_curve_canvas"),
    ) {
        val topDb = 15f
        val dbRange = 30f

        fun xForFreq(freq: Double): Float {
            val lo = ln(20.0)
            val hi = ln(20000.0)
            return ((ln(freq.coerceIn(20.0, 20000.0)) - lo) / (hi - lo)).toFloat() * size.width
        }

        fun yForDb(db: Float): Float =
            size.height * (1f - ((db.coerceIn(-topDb, topDb) + topDb) / dbRange))

        // Vertical grid: 100 Hz, 1 kHz, 10 kHz.
        listOf(100.0, 1000.0, 10000.0).forEach { freq ->
            val x = xForFreq(freq)
            drawLine(
                color = StudioColors.Border,
                start = Offset(x, 0f),
                end = Offset(x, size.height),
                strokeWidth = 1.dp.toPx(),
            )
        }

        // Horizontal grid: ±12 / ±6 / -12 ... dB; the 0 dB line is slightly brighter.
        listOf(12f, 6f, 0f, -6f, -12f).forEach { db ->
            val y = yForDb(db)
            drawLine(
                color = if (db == 0f) StudioColors.BarLine else StudioColors.Border,
                start = Offset(0f, y),
                end = Offset(size.width, y),
                strokeWidth = if (db == 0f) 1.5F else 1.dp.toPx(),
            )
        }

        // Spec 014: overlay Dynamic EQ / unmasking bands from the applied style preset.
        dynamicEqBands.forEach { band ->
            val x = xForFreq(band.frequencyHz.toDouble())
            drawLine(
                color = StudioColors.StatusWarning.copy(alpha = 0.7f),
                start = Offset(x, 0f),
                end = Offset(x, size.height),
                strokeWidth = 1.5.dp.toPx(),
            )
        }
        unmaskBands.forEach { band ->
            val x = xForFreq(band.frequencyHz.toDouble())
            drawLine(
                color = StudioColors.Solo.copy(alpha = 0.7f),
                start = Offset(x, 0f),
                end = Offset(x, size.height),
                strokeWidth = 1.5.dp.toPx(),
            )
        }

        // Spec 014: spectrum of the track signal. It is dBFS, so it gets its own
        // auto-scaled vertical mapping instead of the ±15 dB EQ axis.
        if (spectrumEnabled && spectrumPoints.isNotEmpty()) {
            val spectrumMax = spectrumPoints.maxOrNull() ?: -120f
            if (spectrumMax.isFinite() && spectrumMax > -110f) {
                val path = Path()
                var started = false
                spectrumPoints.forEachIndexed { index, db ->
                    val freq = EqCurveFreqsHz.getOrElse(index) { 1000.0 }
                    val x = xForFreq(freq)
                    val y = size.height * spectrumYFraction(db, spectrumMax)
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

        // Spec 014: mask curve (current reduction per band) in a separate color.
        if (dynamicEqBands.isNotEmpty() || unmaskBands.isNotEmpty()) {
            val maskPath = Path()
            var startedMask = false
            EqCurveFreqsHz.forEachIndexed { index, freq ->
                val x = xForFreq(freq)
                var db = 0f
                dynamicEqBands.forEachIndexed { bi, band ->
                    val r = dynamicEqReductions.getOrElse(bi) { 0f }
                    val dist = (ln(freq) - ln(band.frequencyHz.toDouble()))
                    db += (r * kotlin.math.exp(-(dist * dist) / (2.0 * 0.5 * 0.5))).toFloat()
                }
                unmaskBands.forEachIndexed { bi, band ->
                    val r = if (unmaskingMode == "sidechain_dynamic") {
                        unmaskReductions.getOrElse(bi) { 0f }
                    } else {
                        band.maxReductionDb
                    }
                    val dist = (ln(freq) - ln(band.frequencyHz.toDouble()))
                    db += (r * kotlin.math.exp(-(dist * dist) / (2.0 * 0.5 * 0.5))).toFloat()
                }
                val y = yForDb(db)
                if (!startedMask) {
                    maskPath.moveTo(x, y)
                    startedMask = true
                } else {
                    maskPath.lineTo(x, y)
                }
            }
            drawPath(maskPath, StudioColors.Solo, style = Stroke(width = 2.dp.toPx()))
        }

        // Spec 014: formant frequencies on Keys as thin vertical lines with labels.
        formantFreqs.forEach { freq ->
            val x = xForFreq(freq.toDouble())
            drawLine(
                color = StudioColors.TextMuted.copy(alpha = 0.6f),
                start = Offset(x, 0f),
                end = Offset(x, size.height),
                strokeWidth = 1.dp.toPx(),
            )
        }

        val curve = curveDb ?: return@Canvas
        if (!enabled || curve.size != EqCurvePoints) {
            return@Canvas
        }

        val path = Path()
        val fillPath = Path()
        var started = false
        curve.forEachIndexed { index, db ->
            val x = xForFreq(EqCurveFreqsHz[index])
            val y = yForDb(db)
            if (!started) {
                path.moveTo(x, y)
                fillPath.moveTo(x, yForDb(0f))
                fillPath.lineTo(x, y)
                started = true
            } else {
                path.lineTo(x, y)
                fillPath.lineTo(x, y)
            }
        }
        // Fill from the curve down/up to the 0 dB line (Spec 008: translucent accent).
        fillPath.lineTo(size.width, yForDb(0f))
        fillPath.close()
        drawPath(fillPath, StudioColors.Selection.copy(alpha = 0.16F))
        drawPath(path, StudioColors.Selection, style = Stroke(width = 2.dp.toPx()))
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
