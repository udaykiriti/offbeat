package io.github.udaykiriti.offbeat.remote.player

import org.junit.Assert.assertEquals
import org.junit.Test
import kotlin.math.log10

class LoudnessTest {
    private fun db(g: Float) = 20 * log10(g.toDouble())

    @Test
    fun loudSongsAreCutToTheTarget() {
        assertEquals(-4.0, db(evenGain(-10.0, 0.9)), 1e-4)
        assertEquals(-0.5, db(evenGain(-13.5, 1.0)), 1e-4)
    }

    @Test
    fun quietSongsAreNeverBoosted() {
        assertEquals(1f, evenGain(-14.0, 0.5))
        assertEquals(1f, evenGain(-23.0, 0.1))
        assertEquals(1f, evenGain(-70.0, 0.0))  // silence
    }

    @Test
    fun aPeakPastFullScaleIsBroughtUnderIt() {
        assertEquals(1 / 1.25f, evenGain(-16.0, 1.25), 1e-6f)  // quiet, but its decoded peak would clip
        assertEquals(10.0.let { Math.pow(it, -6.0 / 20) }.toFloat(), evenGain(-8.0, 1.1), 1e-6f)  // the cut is already deeper
        assertEquals(1f, evenGain(-16.0, 1.0))
    }

    @Test
    fun withoutAMeasureASongPlaysAsItIs() {
        assertEquals(1f, evenGain(null, null))
        assertEquals(1f, evenGain(null, 2.0))
        assertEquals(1f, evenGain(Double.NaN, 0.5))
        assertEquals(0.5f, evenGain(-14 + 20 * log10(2.0), null), 1e-6f)
    }

    @Test
    fun evenVolumeMultipliesWithTheFadeAndDucking() {
        val even = evenGain(-8.0, 0.9)
        assertEquals(even, playerVolume(even, 1f, false))
        assertEquals(even * 0.5f, playerVolume(even, 0.5f, false), 1e-6f)  // half way through the sleep fade
        assertEquals(even * 0.5f * 0.2f, playerVolume(even, 0.5f, true), 1e-6f)
        assertEquals(0f, playerVolume(even, 0f, false))  // the fade's end is silent whatever the song
        assertEquals(1f, playerVolume(1f, 1f, false))
    }
}
