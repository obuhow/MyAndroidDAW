package com.daw.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp

/**
 * Studio Minimalism palette (docs/UI_DESIGN.md, section 2.2).
 *
 * The tokens are used verbatim: no intermediate shades are introduced, and the accent
 * colours are reserved for functional states only (Rec/Arm, Solo, Mute, Clipping,
 * Selection).
 */
object StudioColors {
    val Canvas = Color(0xFF121316)
    val Surface = Color(0xFF1B1D22)
    val SurfaceElevated = Color(0xFF252830)
    val Border = Color(0xFF2E323C)
    val BarLine = Color(0xFF434957)
    val TextPrimary = Color(0xFFE8EAED)
    val TextMuted = Color(0xFF8E94A0)
    val Rec = Color(0xFFFF453A)
    val Solo = Color(0xFFFFD60A)
    val Mute = Color(0xFF4C8DF6)
    val Waveform = Color(0xFFC4C9D4)
    val Selection = Color(0xFF8AB4F8)

    /** Status dot of the USB pill: the input stream is open and routed. */
    val StatusConnected = Color(0xFF30D158)

    /** Status dot of the USB pill: no input stream, the device has to be reconnected. */
    val StatusWarning = Color(0xFFFF9F0A)
}

private val StudioColorScheme = darkColorScheme(
    primary = StudioColors.Selection,
    onPrimary = StudioColors.Canvas,
    secondary = StudioColors.TextMuted,
    onSecondary = StudioColors.Canvas,
    background = StudioColors.Canvas,
    onBackground = StudioColors.TextPrimary,
    surface = StudioColors.Surface,
    onSurface = StudioColors.TextPrimary,
    surfaceContainer = StudioColors.SurfaceElevated,
    surfaceContainerHigh = StudioColors.SurfaceElevated,
    onSurfaceVariant = StudioColors.TextMuted,
    outline = StudioColors.Border,
    outlineVariant = StudioColors.Border,
    error = StudioColors.Rec,
)

private val StudioTypography = Typography(
    titleSmall = TextStyle(
        fontFamily = FontFamily.Default,
        fontSize = 14.sp,
        fontWeight = FontWeight.Medium,
        color = StudioColors.TextPrimary,
    ),
    bodySmall = TextStyle(
        fontFamily = FontFamily.Default,
        fontSize = 12.sp,
        color = StudioColors.TextPrimary,
    ),
    labelSmall = TextStyle(
        fontFamily = FontFamily.Default,
        fontSize = 11.sp,
        color = StudioColors.TextMuted,
    ),
)

/** Monospace styles: stable glyph widths for the timecode, BPM and dB readouts. */
object StudioText {
    val Mono = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontSize = 13.sp,
        color = StudioColors.TextPrimary,
    )
    val MonoSmall = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontSize = 11.sp,
        color = StudioColors.TextMuted,
    )
    val MonoLarge = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontSize = 18.sp,
        fontWeight = FontWeight.Medium,
        color = StudioColors.TextPrimary,
    )

    /** Glyph of the transport buttons: big enough to hit with a finger. */
    val Transport = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontSize = 20.sp,
        color = StudioColors.TextPrimary,
    )
}

@Composable
fun StudioTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = StudioColorScheme,
        typography = StudioTypography,
        content = content,
    )
}
