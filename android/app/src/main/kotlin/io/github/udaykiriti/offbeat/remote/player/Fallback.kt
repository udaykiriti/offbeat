package io.github.udaykiriti.offbeat.remote.player

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Shader
import java.security.MessageDigest
import kotlin.math.sin

// What a song without tags or a cover shows instead. The files themselves are never changed.

private val videoId = Regex("""\s*\[(?=[^\]]*[\d_-])[\w-]{11}]$""")  // yt-dlp's "Name [dQw4w9WgXcQ]"
private val junk = Regex("""[(\[][^()\[\]]*\b(?:\d{2,3} ?kbps|official|lyrics?|lyrical|full (?:video|song|audio)|(?:audio|video) song|hd|4k)\b[^()\[\]]*[)\]]""",
    RegexOption.IGNORE_CASE)
private val rate = Regex("""\b\d{2,3} ?kbps\b""", RegexOption.IGNORE_CASE)
private val site = Regex("""\b(?:www\.[\w-]+(?:\.\w+)+|[\w-]+\.(?:com|net|org|info|mobi))\b""", RegexOption.IGNORE_CASE)
private val trackNo = Regex("""^(?:0\d{1,2}[ .)-]+|\d{1,3}(?:[.)] | - ))\s*(?=\S)""")  // "02 Name", "12 - Name"; not "99 Problems"
private val spaces = Regex("""\s+""")

/** [title] as it is, unless it is only the name of [file] (no tag): then without underscores, track number and download-site clutter. */
fun tidyTitle(title: String, file: String): String {
    if (title != file.substringBeforeLast('.')) return title
    val s = title.replace(videoId, "").replace('_', ' ').replace(junk, " ").replace(rate, " ").replace(site, " ")
        .replace(spaces, " ").trim(' ', '-', '.')
    return s.replace(trackNo, "").ifEmpty { title }
}

// The same eight palettes and five drawings as generated_cover() in the computer's src/app/covers.cpp, so that a tagged
// album without a cover looks alike on both.
private val palettes = arrayOf(
    intArrayOf(0x27455c, 0x13212e, 0x8fc1d9), intArrayOf(0x5a3348, 0x26151f, 0xe59aa9), intArrayOf(0x2d5248, 0x13251f, 0x93cdb1),
    intArrayOf(0x5c4426, 0x281c0f, 0xeabd7c), intArrayOf(0x3c3b66, 0x19182e, 0xaba9e6), intArrayOf(0x623a2c, 0x291611, 0xf0a587),
    intArrayOf(0x3f4d2a, 0x1a2110, 0xc3d089), intArrayOf(0x35505f, 0x2a1a2c, 0xf2cfa0),
)

/** The album names the drawing, or the title when there are no tags: then the "album" is only the folder, the same for all in it. */
fun generatedCover(s: Song, px: Int) = generatedCover(if (s.artist.isEmpty()) s.title else s.album.ifEmpty { s.title }, px)

private fun generatedCover(name: String, px: Int): Bitmap {
    val h = MessageDigest.getInstance("MD5").digest(name.toByteArray())
    fun at(i: Int) = h[i].toInt() and 0xFF
    val (from, to, ink) = palettes[at(0) % palettes.size]
    val out = Bitmap.createBitmap(px, px, Bitmap.Config.ARGB_8888)
    val c = Canvas(out)
    c.scale(px / 100f, px / 100f)
    val p = Paint(Paint.ANTI_ALIAS_FLAG)
    p.shader = LinearGradient(0f, 0f, (at(1) % 100).toFloat(), 100f, from or OPAQUE, to or OPAQUE, Shader.TileMode.CLAMP)
    c.drawRect(0f, 0f, 100f, 100f, p)
    p.shader = null
    fun ink(alpha: Float) { p.color = ink or ((alpha * 255).toInt() shl 24) }
    fun line(width: Float) { p.style = Paint.Style.STROKE; p.strokeWidth = width }
    val x = 25f + at(2) % 50
    val y = 25f + at(3) % 50
    when (at(4) % 5) {
        0 -> {  // rings
            line(2f)
            for (r in 8 until 110 step 9) { ink(maxOf(0.12f, 0.75f - r / 130f)); c.drawCircle(x, y, r.toFloat(), p) }
        }
        1 -> {  // a sun over waves
            ink(0.9f)
            c.drawCircle(x, 42f, 17f, p)
            val hsv = FloatArray(3)
            for (i in 0 until 4) {
                val wave = Path().apply {
                    moveTo(0f, 100f)
                    for (w in 0..100 step 4) lineTo(w.toFloat(), 52 + i * 12 + 4 * sin((w + at(5 + i)) / 14f))
                    lineTo(100f, 100f)
                }
                Color.colorToHSV(to or OPAQUE, hsv)
                hsv[2] = minOf(1f, hsv[2] * (1 + 0.22f * (4 - i)))
                p.color = Color.HSVToColor(hsv)
                c.drawPath(wave, p)
            }
        }
        2 -> for (i in 0 until 9) {  // bars
            val bar = 14f + at(5 + i) % 62
            ink(0.35f + 0.06f * i)
            c.drawRoundRect(11f + i * 9, 88 - bar, 17f + i * 9, 88f, 3f, 3f, p)
        }
        3 -> {  // two discs
            ink(0.55f)
            c.drawCircle(x, 50f, 27f, p)
            p.color = Color.argb(45, 255, 255, 255)
            c.drawCircle(100 - x, 50 + y / 4 - 12, 24f, p)
        }
        else -> {  // slanting lines
            c.translate(50f, 50f)
            c.rotate(25f + at(5) % 40)
            p.strokeCap = Paint.Cap.ROUND
            for (i in -8..8) {
                val a = at(6 + (i + 8) % 9)
                line(2f + at(7 + (i + 8) % 8) % 4)
                ink(0.2f + a / 400f)
                c.drawLine(i * 9f, -45f + a % 60, i * 9f, 80f, p)
            }
        }
    }
    return out
}

private const val OPAQUE = 0xFF shl 24
