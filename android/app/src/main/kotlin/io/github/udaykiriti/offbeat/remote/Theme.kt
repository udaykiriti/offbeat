package io.github.udaykiriti.offbeat.remote

import android.os.Build
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.FiniteAnimationSpec
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.addPathNodes
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp

/** The faint role of docs/themes.md (lyric lines away from the one sung), which Material has no name for. */
val LocalFaint = staticCompositionLocalOf { Color.Gray }

/** The mode Settings asks for, for screens that pick colours of their own (cover tints). */
val LocalMode = staticCompositionLocalOf { ThemeMode.SYSTEM }

/** False when the system's "Remove animations" or the app's own Animations setting is off: then every change is instant. */
val LocalMotion = staticCompositionLocalOf { true }

/** [spec], or an instant change when animations are off. */
@Composable
fun <T> motion(spec: FiniteAnimationSpec<T>): FiniteAnimationSpec<T> = if (LocalMotion.current) spec else snap()

private fun c(argb: Int) = Color(argb)

/** docs/themes.md roles as a Material 3 scheme. Containers are the accent faded into the background, text on them. */
private fun schemeOf(p: Palette, dark: Boolean, inverseAccent: Int): ColorScheme {
    val accentSoft = mix(p.background, p.accent, if (dark) 0.28 else 0.18)
    val accentFaint = mix(p.background, p.accent, if (dark) 0.16 else 0.10)
    val base = if (dark) darkColorScheme() else lightColorScheme()
    return base.copy(
        primary = c(p.accent), onPrimary = c(p.onAccent), primaryContainer = c(accentSoft), onPrimaryContainer = c(p.text),
        inversePrimary = c(inverseAccent),
        secondary = c(p.accent), onSecondary = c(p.onAccent), secondaryContainer = c(accentFaint), onSecondaryContainer = c(p.text),
        tertiary = c(p.accent), onTertiary = c(p.onAccent), tertiaryContainer = c(accentSoft), onTertiaryContainer = c(p.text),
        background = c(p.background), onBackground = c(p.text), surface = c(p.background), onSurface = c(p.text),
        surfaceVariant = c(p.surfaceVariant), onSurfaceVariant = c(p.textSecondary), surfaceTint = c(p.accent),
        inverseSurface = c(p.text), inverseOnSurface = c(p.background),
        error = c(p.error), onError = c(p.background), errorContainer = c(mix(p.background, p.error, 0.2)), onErrorContainer = c(p.text),
        outline = c(p.outline), outlineVariant = c(p.divider), scrim = Color.Black,
        surfaceBright = c(p.surfaceVariant), surfaceDim = c(p.background),
        surfaceContainerLowest = c(p.background), surfaceContainerLow = c(mix(p.background, p.surface, 0.5)),
        surfaceContainer = c(p.surface), surfaceContainerHigh = c(p.surfaceVariant), surfaceContainerHighest = c(p.divider),
    )
}

/** Whether [mode] draws dark right now. */
@Composable
fun isDark(mode: ThemeMode) = when (mode) { ThemeMode.SYSTEM -> isSystemInDarkTheme(); ThemeMode.LIGHT -> false; else -> true }

/** The mode a palette is made for: SYSTEM resolved to light or dark. */
@Composable
fun resolvedMode(mode: ThemeMode) = if (!isDark(mode)) ThemeMode.LIGHT else if (mode == ThemeMode.BLACK) ThemeMode.BLACK else ThemeMode.DARK

/**
 * Light, dark or black with an accent, as Settings says (docs/themes.md). [cover] is the accent of the playing
 * song's cover, for Cover colours; it moves to a new one in 300 ms. The system bars' icons follow light and dark.
 */
@Composable
fun OffbeatTheme(settings: Settings, cover: Int?, content: @Composable () -> Unit) {
    val mode = resolvedMode(settings.mode)
    val dark = mode != ThemeMode.LIGHT
    val ctx = LocalContext.current
    val wanted = when (settings.accent) {
        Accent.COVER -> cover ?: if (dark) Accent.OFFBEAT.dark else Accent.OFFBEAT.light
        else -> if (dark) settings.accent.dark else settings.accent.light
    }
    val motion = remember(ctx, settings.animations) {
        settings.animations &&
            android.provider.Settings.Global.getFloat(ctx.contentResolver, android.provider.Settings.Global.ANIMATOR_DURATION_SCALE, 1f) != 0f
    }
    val accent by animateColorAsState(Color(wanted), if (motion) tween(300, easing = FastOutSlowInEasing) else snap(), label = "accent")
    val p = palette(accent.toArgb(), mode)
    val colors = if (settings.accent == Accent.WALLPAPER && Build.VERSION.SDK_INT >= 31) {
        val d = if (dark) dynamicDarkColorScheme(ctx) else dynamicLightColorScheme(ctx)
        if (mode == ThemeMode.BLACK) d.copy(background = Color.Black, surface = Color.Black, surfaceContainerLowest = Color.Black,
            surfaceContainerLow = Color(0xFF0F0F0F), surfaceContainer = Color(0xFF0F0F0F), surfaceDim = Color.Black) else d
    } else schemeOf(p, dark, if (dark) settings.accent.light else settings.accent.dark)

    val activity = ctx as? ComponentActivity
    DisposableEffect(dark, activity) {
        val bar = if (dark) SystemBarStyle.dark(android.graphics.Color.TRANSPARENT)
        else SystemBarStyle.light(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT)
        activity?.enableEdgeToEdge(bar, bar)
        onDispose {}
    }
    CompositionLocalProvider(LocalFaint provides c(p.faint), LocalMotion provides motion, LocalMode provides settings.mode) {
        MaterialTheme(colorScheme = colors, typography = typography, content = content)
    }
}

/** One type scale: Material's sizes, with firmer weights for titles so lists and headers read at a glance. */
private val typography = Typography().run {
    copy(
        displaySmall = displaySmall.copy(fontWeight = FontWeight.Bold),
        headlineLarge = headlineLarge.copy(fontWeight = FontWeight.Bold),
        headlineMedium = headlineMedium.copy(fontWeight = FontWeight.Bold),
        headlineSmall = headlineSmall.copy(fontWeight = FontWeight.SemiBold),
        titleLarge = titleLarge.copy(fontWeight = FontWeight.SemiBold),
        titleMedium = titleMedium.copy(fontWeight = FontWeight.Medium),
        labelLarge = labelLarge.copy(fontWeight = FontWeight.SemiBold),
    )
}

/** Material icons that material-icons-core lacks, as path data, instead of the large extended set. */
object Ic {
    val Pause = icon("M6 19h4V5H6v14zm8-14v14h4V5h-4z")
    val Next = icon("M6 18l8.5-6L6 6v12zM16 6v12h2V6h-2z")
    val Previous = icon("M6 6h2v12H6zM9.5 12l8.5 6V6z")
    val Shuffle = icon("M10.59 9.17L5.41 4 4 5.41l5.17 5.17 1.42-1.41zM14.5 4l2.04 2.04L4 18.59 5.41 20 17.96 7.46 20 9.5V4h-5.5zm.33 9.41l-1.41 1.41 3.13 3.13L14.5 20H20v-5.5l-2.04 2.04-3.13-3.13z")
    val Repeat = icon("M7 7h10v3l4-4-4-4v3H5v6h2V7zm10 10H7v-3l-4 4 4 4v-3h12v-6h-2v4z")
    val RepeatOne = icon("M7 7h10v3l4-4-4-4v3H5v6h2V7zm10 10H7v-3l-4 4 4 4v-3h12v-6h-2v4zm-4-2V9h-1l-2 1v1h1.5v4H13z")
    val Note = icon("M12 3v10.55c-.59-.34-1.27-.55-2-.55-2.21 0-4 1.79-4 4s1.79 4 4 4 4-1.79 4-4V7h4V3h-6z")
    val QueueMusic = icon("M15 6H3v2h12V6zm0 4H3v2h12v-2zM3 16h8v-2H3v2zM17 6v8.18c-.31-.11-.65-.18-1-.18-1.66 0-3 1.34-3 3s1.34 3 3 3 3-1.34 3-3V8h3V6h-5z")
    val PlaylistAdd = icon("M14 10H2v2h12v-2zm0-4H2v2h12V6zm4 8v-4h-2v4h-4v2h4v4h2v-4h4v-2h-4zM2 16h8v-2H2v2z")
    val Sync = icon("M12 4V1L8 5l4 4V6c3.31 0 6 2.69 6 6 0 1.01-.25 1.97-.7 2.8l1.46 1.46C19.54 15.03 20 13.57 20 12c0-4.42-3.58-8-8-8zm0 14c-3.31 0-6-2.69-6-6 0-1.01.25-1.97.7-2.8L5.24 7.74C4.46 8.97 4 10.43 4 12c0 4.42 3.58 8 8 8v3l4-4-4-4v3z")
    val Remote = icon("M15 9H9c-.55 0-1 .45-1 1v12c0 .55.45 1 1 1h6c.55 0 1-.45 1-1V10c0-.55-.45-1-1-1zm-3 6c-1.1 0-2-.9-2-2s.9-2 2-2 2 .9 2 2-.9 2-2 2zM7.05 6.05l1.41 1.41C9.37 6.56 10.62 6 12 6s2.63.56 3.54 1.46l1.41-1.41C15.68 4.78 13.93 4 12 4s-3.68.78-4.95 2.05zM12 0C8.96 0 6.21 1.23 4.22 3.22l1.41 1.41C7.26 3.01 9.51 2 12 2s4.74 1.01 6.36 2.64l1.41-1.41C17.79 1.23 15.04 0 12 0z")
    val Volume = icon("M3 9v6h4l5 5V4L7 9H3zm13.5 3c0-1.77-1.02-3.29-2.5-4.03v8.05c1.48-.73 2.5-2.25 2.5-4.02zM14 3.23v2.06c2.89.86 5 3.54 5 6.71s-2.11 5.85-5 6.71v2.06c4.01-.91 7-4.49 7-8.77s-2.99-7.86-7-8.77z")
    val Lyrics = icon("M14 17H4v2h10v-2zm6-8H4v2h16V9zM4 15h16v-2H4v2zM4 5v2h16V5H4z")
    val WifiOff = icon("M23.64 7c-.45-.34-4.93-4-11.64-4-1.5 0-2.89.19-4.15.48L18.18 13.8 23.64 7zm-6.6 8.22L3.27 1.44 2 2.72l2.05 2.06C1.91 5.76.59 6.82.36 7l11.63 14.49.01.01.01-.01 3.9-4.86 3.32 3.32 1.27-1.27-3.46-3.46z")
    val Palette = icon("M12 3c-4.97 0-9 4.03-9 9s4.03 9 9 9c.83 0 1.5-.67 1.5-1.5 0-.39-.15-.74-.39-1.01-.23-.26-.38-.61-.38-.99 0-.83.67-1.5 1.5-1.5H16c2.76 0 5-2.24 5-5 0-4.42-4.03-8-9-8zm-5.5 9c-.83 0-1.5-.67-1.5-1.5S5.67 9 6.5 9 8 9.67 8 10.5 7.33 12 6.5 12zm3-4C8.67 8 8 7.33 8 6.5S8.67 5 9.5 5s1.5.67 1.5 1.5S10.33 8 9.5 8zm5 0c-.83 0-1.5-.67-1.5-1.5S13.67 5 14.5 5s1.5.67 1.5 1.5S15.33 8 14.5 8zm3 4c-.83 0-1.5-.67-1.5-1.5S16.67 9 17.5 9s1.5.67 1.5 1.5-.67 1.5-1.5 1.5z")
    val Storage = icon("M2 20h20v-4H2v4zm2-3h2v2H4v-2zM2 4v4h20V4H2zm4 3H4V5h2v2zm-4 7h20v-4H2v4zm2-3h2v2H4v-2z")
    val Shield = icon("M12 1L3 5v6c0 5.55 3.84 10.74 9 12 5.16-1.26 9-6.45 9-12V5l-9-4z")
    val Library = icon("M20 2H8c-1.1 0-2 .9-2 2v12c0 1.1.9 2 2 2h12c1.1 0 2-.9 2-2V4c0-1.1-.9-2-2-2zm-2 5h-3v5.5c0 1.38-1.12 2.5-2.5 2.5S10 13.88 10 12.5s1.12-2.5 2.5-2.5c.57 0 1.08.19 1.5.51V5h4v2zM4 6H2v14c0 1.1.9 2 2 2h14v-2H4V6z")
    val Done = icon("M12 2C6.48 2 2 6.48 2 12s4.48 10 10 10 10-4.48 10-10S17.52 2 12 2zm-2 15l-5-5 1.41-1.41L10 14.17l7.59-7.59L19 8l-9 9z")
    val Moon = icon("M12 3c-4.97 0-9 4.03-9 9s4.03 9 9 9 9-4.03 9-9c0-.46-.04-.92-.1-1.36-.98 1.37-2.58 2.26-4.4 2.26-2.98 0-5.4-2.42-5.4-5.4 0-1.81.89-3.42 2.26-4.4-.44-.06-.9-.1-1.36-.1z")
    val Mic = icon("M12 14c1.66 0 2.99-1.34 2.99-3L15 5c0-1.66-1.34-3-3-3S9 3.34 9 5v6c0 1.66 1.34 3 3 3zm5.3-3c0 3-2.54 5.1-5.3 5.1S6.7 14 6.7 11H5c0 3.41 2.72 6.23 6 6.72V21h2v-3.28c3.28-.48 6-3.3 6-6.72h-1.7z")
    val Computer = icon("M20 18c1.1 0 1.99-.9 1.99-2L22 6c0-1.1-.9-2-2-2H4c-1.1 0-2 .9-2 2v10c0 1.1.9 2 2 2H0v2h24v-2h-4zM4 6h16v10H4V6z")
    val Phone = icon("M16 1H8C6.34 1 5 2.34 5 4v16c0 1.66 1.34 3 3 3h8c1.66 0 3-1.34 3-3V4c0-1.66-1.34-3-3-3zm-2 20h-4v-1h4v1zm3.25-3H6.75V4h10.5v14z")

    private fun icon(d: String) = ImageVector.Builder(defaultWidth = 24.dp, defaultHeight = 24.dp, viewportWidth = 24f, viewportHeight = 24f)
        .addPath(addPathNodes(d), fill = SolidColor(Color.Black)).build()
}
