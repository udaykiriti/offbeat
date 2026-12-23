package io.github.udaykiriti.offbeat.remote.player

import kotlin.math.pow

/** Settings → Even volume brings songs from the computer towards this loudness, EBU R128's streaming level. */
const val EVEN_TARGET_LUFS = -14.0

/**
 * The MediaPlayer volume (0 to 1) for a song offbeat measured at [lufs] with its highest sample [peak] (1 = full scale):
 * louder than the target, it is turned down by the difference; quieter, it stays at 1, since a boost could clip.
 * A decoded peak past full scale (lossy files have them) is turned down below it too. Without a measure: 1, as it is.
 */
fun evenGain(lufs: Double?, peak: Double?): Float {
    if (lufs == null || !lufs.isFinite()) return 1f
    val cut = 10.0.pow(minOf(0.0, EVEN_TARGET_LUFS - lufs) / 20)
    val headroom = if (peak != null && peak > 1) 1 / peak else 1.0
    return minOf(cut, headroom).toFloat()
}

/** What MediaPlayer.setVolume gets: even volume times the sleep timer's fade, times the 20 % kept while a notification ducks. */
fun playerVolume(even: Float, fade: Float, ducked: Boolean): Float = even * fade * if (ducked) 0.2f else 1f
