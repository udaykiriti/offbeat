package io.github.udaykiriti.offbeat.remote

import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.addPathNodes
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp

// The orange of offbeat's icon, for phones without wallpaper colours (before Android 12).
private val light = lightColorScheme(
    primary = Color(0xFF9A4A14), onPrimary = Color.White, primaryContainer = Color(0xFFFFDBC8), onPrimaryContainer = Color(0xFF341100),
    secondary = Color(0xFF765849), onSecondary = Color.White, secondaryContainer = Color(0xFFFFDBC8), onSecondaryContainer = Color(0xFF2B160A),
    tertiary = Color(0xFF645F30), tertiaryContainer = Color(0xFFEBE3A9), onTertiaryContainer = Color(0xFF1F1C00),
    background = Color(0xFFFFF8F5), onBackground = Color(0xFF221A15), surface = Color(0xFFFFF8F5), onSurface = Color(0xFF221A15),
    surfaceVariant = Color(0xFFF4DED4), onSurfaceVariant = Color(0xFF52443C), outline = Color(0xFF85746B), outlineVariant = Color(0xFFD7C2B9),
    surfaceContainerLowest = Color.White, surfaceContainerLow = Color(0xFFFFF1EB), surfaceContainer = Color(0xFFFCEBE3),
    surfaceContainerHigh = Color(0xFFF6E5DD), surfaceContainerHighest = Color(0xFFF0DFD8),
)
private val dark = darkColorScheme(
    primary = Color(0xFFFFB68B), onPrimary = Color(0xFF562000), primaryContainer = Color(0xFF7B3400), onPrimaryContainer = Color(0xFFFFDBC8),
    secondary = Color(0xFFE6BEAB), onSecondary = Color(0xFF432B1E), secondaryContainer = Color(0xFF5C4033), onSecondaryContainer = Color(0xFFFFDBC8),
    tertiary = Color(0xFFCFC890), tertiaryContainer = Color(0xFF4C4719), onTertiaryContainer = Color(0xFFEBE3A9),
    background = Color(0xFF1A120D), onBackground = Color(0xFFF0DFD8), surface = Color(0xFF1A120D), onSurface = Color(0xFFF0DFD8),
    surfaceVariant = Color(0xFF52443C), onSurfaceVariant = Color(0xFFD7C2B9), outline = Color(0xFFA08D84), outlineVariant = Color(0xFF52443C),
    surfaceContainerLowest = Color(0xFF140D08), surfaceContainerLow = Color(0xFF221A15), surfaceContainer = Color(0xFF271E19),
    surfaceContainerHigh = Color(0xFF322823), surfaceContainerHighest = Color(0xFF3D332D),
)

@Composable
fun OffbeatTheme(content: @Composable () -> Unit) {
    val darkMode = isSystemInDarkTheme()
    val colors = if (Build.VERSION.SDK_INT >= 31) {
        val ctx = LocalContext.current
        if (darkMode) dynamicDarkColorScheme(ctx) else dynamicLightColorScheme(ctx)
    } else if (darkMode) dark else light
    MaterialTheme(colorScheme = colors, content = content)
}

/** Material icons that material-icons-core lacks, as path data, instead of the large extended set. */
object Ic {
    val Pause = icon("M6 19h4V5H6v14zm8-14v14h4V5h-4z")
    val Next = icon("M6 18l8.5-6L6 6v12zM16 6v12h2V6h-2z")
    val Previous = icon("M6 6h2v12H6zm3.5 6l8.5 6V6z")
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
    val Computer = icon("M20 18c1.1 0 1.99-.9 1.99-2L22 6c0-1.1-.9-2-2-2H4c-1.1 0-2 .9-2 2v10c0 1.1.9 2 2 2H0v2h24v-2h-4zM4 6h16v10H4V6z")

    private fun icon(d: String) = ImageVector.Builder(defaultWidth = 24.dp, defaultHeight = 24.dp, viewportWidth = 24f, viewportHeight = 24f)
        .addPath(addPathNodes(d), fill = SolidColor(Color.Black)).build()
}
