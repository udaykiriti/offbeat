package io.github.udaykiriti.offbeat.remote.player

import android.media.audiofx.AudioEffect
import android.media.audiofx.DynamicsProcessing
import android.media.audiofx.Equalizer
import android.os.Build
import android.util.Log
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sqrt

/**
 * The computer's sound modes (src/player/modes.h), as near as android.media.audiofx gets. Its effects see left and
 * right only, so there is no mid and side here: the sides are not turned down and Wide is not offered.
 * Night needs a compressor, which only DynamicsProcessing has (Android 9 and later).
 */
enum class SoundMode(val key: String) {
    OFF("off"), VOCAL("vocal"), NIGHT("night");

    companion object {
        fun of(key: String?) = entries.firstOrNull { it.key == key } ?: OFF
        fun available(sdk: Int = Build.VERSION.SDK_INT) = if (sdk >= 28) entries else listOf(OFF, VOCAL)
    }
}

/** The clarity curve in dB at [hz] for [strength] 0..1: bumps on a log-frequency axis, as wide as the computer's filters. */
fun soundCurveDb(mode: SoundMode, strength: Float, hz: Double): Double {
    fun bump(centre: Double, db: Double, octaves: Double): Double {
        val x = ln(hz / centre) / ln(2.0) / (octaves / 2.355)  // octaves: the width at half the gain
        return db * exp(-x * x / 2)
    }
    fun shelf(corner: Double, db: Double) = db / (1 + (corner / hz).pow(4))
    val s = strength.coerceIn(0f, 1f).toDouble()
    return s * when (mode) {
        SoundMode.OFF -> 0.0
        SoundMode.VOCAL -> bump(300.0, -4.0, 1.4) + bump(3200.0, 5.0, 1.8) + shelf(8000.0, 2.0)
        SoundMode.NIGHT -> bump(3200.0, 1.0, 1.8)
    }
}

/** The compressor of a mode at a strength: ratio, threshold dB, knee dB, attack and release ms, make-up dB. */
data class Squeeze(val ratio: Float, val threshold: Float, val knee: Float, val attackMs: Float, val releaseMs: Float, val makeup: Float)

fun squeeze(mode: SoundMode, strength: Float): Squeeze {
    val s = strength.coerceIn(0f, 1f)
    return when (mode) {
        SoundMode.OFF -> Squeeze(1f, 0f, 0f, 10f, 150f, 0f)
        SoundMode.VOCAL -> Squeeze(1 + 1.5f * s, -20f, 6f, 10f, 150f, 2f * s)
        SoundMode.NIGHT -> Squeeze(1 + 2f * s, -30f, 6f, 10f, 150f, 5f * s)
    }
}

/** DynamicsProcessing's pre-EQ: each band reaches up to its cutoff, Hz. */
val PRE_EQ_CUTOFFS = floatArrayOf(120f, 220f, 400f, 700f, 1200f, 2000f, 3000f, 4500f, 7000f, 11000f, 20000f)

/** The gain of each band, taken at its middle (geometric), dB. */
fun preEqGains(mode: SoundMode, strength: Float, cutoffs: FloatArray = PRE_EQ_CUTOFFS): FloatArray =
    FloatArray(cutoffs.size) { i -> soundCurveDb(mode, strength, sqrt((if (i == 0) 20f else cutoffs[i - 1]) * cutoffs[i].toDouble())).toFloat() }

/**
 * The input gain that keeps the loudest band from going over (minus the largest boost), and the gain after it that
 * brings the loudness back: the average change on music that is as loud in every octave, which is what most music
 * roughly is. The limiter behind it catches what that gives back too much.
 */
fun preEqLevels(gains: FloatArray, cutoffs: FloatArray = PRE_EQ_CUTOFFS): Pair<Float, Float> {
    var sum = 0.0
    var width = 0.0
    for (i in gains.indices) {
        val octaves = ln(cutoffs[i] / (if (i == 0) 20f else cutoffs[i - 1]).toDouble()) / ln(2.0)
        sum += 10.0.pow(gains[i] / 10.0) * octaves
        width += octaves
    }
    val top = max(0f, gains.maxOrNull() ?: 0f)
    val average = (10 * kotlin.math.log10(sum / width)).toFloat()
    return (0f - top) to (top - average)
}

/** Android 8 and 8.1: Equalizer's own bands ([centres] in mHz), its levels in mB, all lowered by the largest boost. */
fun equalizerLevels(mode: SoundMode, strength: Float, centres: IntArray, min: Short, max: Short): ShortArray {
    val db = centres.map { soundCurveDb(mode, strength, it / 1000.0) }
    val top = max(0.0, db.maxOrNull() ?: 0.0)
    return ShortArray(centres.size) { ((db[it] - top) * 100).roundToInt().coerceIn(min.toInt(), max.toInt()).toShort() }
}

/** The mode's effect on one audio session, which both the playing and the gapless next player use. */
class SoundEffect(private val session: Int) {
    private var effect: AudioEffect? = null
    private var shown: Pair<SoundMode, Float>? = null

    /** Off releases it. A failure leaves the music as it is and says why in the log. */
    fun set(mode: SoundMode, strength: Float) {
        if (shown == mode to strength) return
        shown = mode to strength
        if (mode == SoundMode.OFF) return release()
        try {
            if (Build.VERSION.SDK_INT >= 28) dynamics(mode, strength) else equalizer(mode, strength)
            Log.i(TAG, "sound mode ${mode.key} at ${(strength * 100).roundToInt()} % on session $session")
        } catch (e: RuntimeException) {  // UnsupportedOperationException, IllegalStateException, IllegalArgumentException
            Log.w(TAG, "sound mode ${mode.key} could not start", e)
            release()
        }
    }

    fun release() {
        effect?.release()
        effect = null
        if (shown?.first != SoundMode.OFF) shown = null
    }

    @androidx.annotation.RequiresApi(28)
    private fun dynamics(mode: SoundMode, strength: Float) {
        val dp = effect as? DynamicsProcessing ?: DynamicsProcessing(0, session, DynamicsProcessing.Config.Builder(
            DynamicsProcessing.VARIANT_FAVOR_FREQUENCY_RESOLUTION, 2, true, PRE_EQ_CUTOFFS.size, true, 1, false, 0, true).build())
            .also { effect?.release(); effect = it }
        val gains = preEqGains(mode, strength)
        val (input, back) = preEqLevels(gains)
        val c = squeeze(mode, strength)
        dp.setInputGainAllChannelsTo(input)
        for (i in gains.indices) dp.setPreEqBandAllChannelsTo(i, DynamicsProcessing.EqBand(true, PRE_EQ_CUTOFFS[i], gains[i]))
        dp.setMbcBandAllChannelsTo(0, DynamicsProcessing.MbcBand(c.ratio > 1, 20000f, c.attackMs, c.releaseMs, c.ratio, c.threshold, c.knee,
            -90f, 1f, 0f, back + c.makeup))
        dp.setLimiterAllChannelsTo(DynamicsProcessing.Limiter(true, true, 0, 1f, 60f, 10f, -1f, 0f))  // -1 dBFS
        dp.enabled = true
    }

    private fun equalizer(mode: SoundMode, strength: Float) {
        val eq = effect as? Equalizer ?: Equalizer(0, session).also { effect?.release(); effect = it }
        val (min, max) = eq.bandLevelRange.let { it[0] to it[1] }
        val levels = equalizerLevels(mode, strength, IntArray(eq.numberOfBands.toInt()) { eq.getCenterFreq(it.toShort()) }, min, max)
        for (b in levels.indices) eq.setBandLevel(b.toShort(), levels[b])
        eq.enabled = true
    }

    companion object { const val TAG = "offbeat" }
}
