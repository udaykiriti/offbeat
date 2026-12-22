package io.github.udaykiriti.offbeat.remote

import kotlin.math.abs
import kotlin.math.pow
import kotlin.math.roundToInt

// The colours of docs/themes.md, shared with the desktop app, as ARGB ints and without Android types, so the
// roles, the contrast rule and the cover pick are tested on the JVM.

enum class ThemeMode(val key: String) { SYSTEM("system"), LIGHT("light"), DARK("dark"), BLACK("black") }

/** [dark] and [light]: the accent's exact colours. Wallpaper and Cover have none of their own. */
enum class Accent(val key: String, val dark: Int, val light: Int) {
    OFFBEAT("offbeat", 0xFFF2A65A.toInt(), 0xFF9A4C0C.toInt()),
    BLUE("blue", 0xFF8AB4F8.toInt(), 0xFF2F5FB3.toInt()),
    TEAL("teal", 0xFF5FD4C4.toInt(), 0xFF00706A.toInt()),
    GREEN("green", 0xFF86D48F.toInt(), 0xFF276F31.toInt()),
    AMBER("amber", 0xFFF2C84B.toInt(), 0xFF7F5D00.toInt()),
    ROSE("rose", 0xFFF48FA8.toInt(), 0xFFB02A55.toInt()),
    COVER("cover", OFFBEAT.dark, OFFBEAT.light),
    WALLPAPER("wallpaper", OFFBEAT.dark, OFFBEAT.light),
}

/** An unknown value counts as the default. */
fun themeModeOf(key: String?) = ThemeMode.entries.firstOrNull { it.key == key } ?: ThemeMode.SYSTEM
fun accentOf(key: String?) = Accent.entries.firstOrNull { it.key == key } ?: Accent.OFFBEAT

private fun ch(c: Int, shift: Int) = c shr shift and 255
private fun argb(r: Double, g: Double, b: Double) =
    (0xFF shl 24) or ((r * 255).roundToInt().coerceIn(0, 255) shl 16) or ((g * 255).roundToInt().coerceIn(0, 255) shl 8) or
        (b * 255).roundToInt().coerceIn(0, 255)

private fun lin(c: Int): Double { val v = c / 255.0; return if (v <= 0.04045) v / 12.92 else ((v + 0.055) / 1.055).pow(2.4) }

/** WCAG relative luminance, 0 to 1. */
fun luminance(c: Int) = 0.2126 * lin(ch(c, 16)) + 0.7152 * lin(ch(c, 8)) + 0.0722 * lin(ch(c, 0))

/** WCAG 2 contrast ratio, 1 to 21. */
fun contrast(a: Int, b: Int): Double {
    val x = luminance(a); val y = luminance(b)
    return (maxOf(x, y) + 0.05) / (minOf(x, y) + 0.05)
}

/** [a] moved [t] (0-1) of the way to [b]. */
fun mix(a: Int, b: Int, t: Double): Int = argb(
    (ch(a, 16) * (1 - t) + ch(b, 16) * t) / 255, (ch(a, 8) * (1 - t) + ch(b, 8) * t) / 255, (ch(a, 0) * (1 - t) + ch(b, 0) * t) / 255)

/** Hue in degrees, saturation and lightness 0-1. */
fun hsl(c: Int): Triple<Double, Double, Double> {
    val r = ch(c, 16) / 255.0; val g = ch(c, 8) / 255.0; val b = ch(c, 0) / 255.0
    val max = maxOf(r, g, b); val min = minOf(r, g, b); val l = (max + min) / 2; val d = max - min
    if (d == 0.0) return Triple(0.0, 0.0, l)
    val s = d / (1 - abs(2 * l - 1))
    val h = when (max) { r -> 60 * (((g - b) / d) % 6); g -> 60 * ((b - r) / d + 2); else -> 60 * ((r - g) / d + 4) }
    return Triple((h + 360) % 360, s, l)
}

fun fromHsl(h: Double, s: Double, l: Double): Int {
    val c = (1 - abs(2 * l - 1)) * s
    val x = c * (1 - abs((h / 60) % 2 - 1))
    val m = l - c / 2
    val (r, g, b) = when ((h / 60).toInt() % 6) {
        0 -> Triple(c, x, 0.0); 1 -> Triple(x, c, 0.0); 2 -> Triple(0.0, c, x)
        3 -> Triple(0.0, x, c); 4 -> Triple(x, 0.0, c); else -> Triple(c, 0.0, x)
    }
    return argb(r + m, g + m, b + m)
}

/** The roles of docs/themes.md "Roles", for one mode (never SYSTEM: the caller picks light or dark). */
data class Palette(
    val background: Int, val surface: Int, val surfaceVariant: Int, val divider: Int, val outline: Int,
    val text: Int, val textSecondary: Int, val faint: Int, val accent: Int, val onAccent: Int, val error: Int,
)

private val white = 0xFFFFFFFF.toInt()
private val black = 0xFF000000.toInt()

/** On-accent: dark and black, the accent mixed 80 % with black; light, white; the other one if under 4.5:1. */
fun onAccent(accent: Int, light: Boolean): Int {
    val dim = mix(accent, black, 0.8)
    val (first, other) = if (light) white to dim else dim to white
    return if (contrast(first, accent) >= 4.5) first else other
}

/** Every role but the accent's own, from the accent's hue. */
private fun roles(hue: Double, mode: ThemeMode): List<Int> {
    val t = when (mode) {
        ThemeMode.LIGHT -> listOf(.97 to .25, .935 to .20, .89 to .16, .845 to .14, .74 to .10, .10 to .08, .35 to .05, .60 to .04)
        ThemeMode.BLACK -> listOf(0.0 to 0.0, .06 to .10, .11 to .10, .15 to .10, .22 to .10, .91 to .12, .66 to .05, .44 to .05)
        else -> listOf(.08 to .12, .115 to .12, .16 to .11, .195 to .12, .26 to .12, .91 to .12, .66 to .05, .44 to .05)
    }
    return t.map { (l, s) -> fromHsl(hue, s, l) }
}

/** The palette for [accent] (ARGB) in [mode]; [mode] is LIGHT, DARK or BLACK. */
fun palette(accent: Int, mode: ThemeMode): Palette {
    val light = mode == ThemeMode.LIGHT
    val (h, s, _) = hsl(accent)
    val r = roles(if (s == 0.0) 0.0 else h, mode)
    return Palette(r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], accent, onAccent(accent, light),
        if (light) 0xFFB3261E.toInt() else 0xFFFFB4AB.toInt())
}

fun palette(accent: Accent, mode: ThemeMode) = palette(if (mode == ThemeMode.LIGHT) accent.light else accent.dark, mode)

/**
 * docs/themes.md "Cover colours", steps 1 to 4, for the 24 × 24 [pixels] (ARGB) of a cover. Null when fewer
 * than 5 % of the pixels have colour: then the accent is offbeat's. The result has 4.5:1 or more against the
 * background, surface and surface-variant of [mode]. (The spec names only the background; surface-variant
 * is the hardest of the three in dark mode, and the contrast rule asks for all three.)
 */
fun coverAccent(pixels: IntArray, mode: ThemeMode): Int? {
    val weight = DoubleArray(12); val r = DoubleArray(12); val g = DoubleArray(12); val b = DoubleArray(12)
    var kept = 0
    for (px in pixels) {
        val rr = ch(px, 16) / 255.0; val gg = ch(px, 8) / 255.0; val bb = ch(px, 0) / 255.0
        val v = maxOf(rr, gg, bb)
        val sat = if (v == 0.0) 0.0 else (v - minOf(rr, gg, bb)) / v
        if (sat < 0.3 || v < 0.25) continue
        kept++
        val bin = (hsl(px).first / 30).toInt().coerceIn(0, 11)
        val w = sat * v
        weight[bin] += w; r[bin] += rr * w; g[bin] += gg * w; b[bin] += bb * w
    }
    if (pixels.isEmpty() || kept * 20 < pixels.size) return null
    val i = weight.indices.maxBy { weight[it] }
    val avg = argb(r[i] / weight[i], g[i] / weight[i], b[i] / weight[i])
    var (h, s, l) = hsl(avg)
    s = maxOf(s, 0.45)
    val light = mode == ThemeMode.LIGHT
    val behind = roles(h, mode).take(3)
    var c = fromHsl(h, s, l)
    while (behind.any { contrast(c, it) < 4.5 } && l in 0.0..1.0) {
        l += if (light) -0.02 else 0.02
        c = fromHsl(h, s, l.coerceIn(0.0, 1.0))
    }
    return c
}
