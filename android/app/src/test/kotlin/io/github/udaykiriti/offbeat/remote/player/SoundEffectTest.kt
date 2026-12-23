package io.github.udaykiriti.offbeat.remote.player

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.ln
import kotlin.math.log10
import kotlin.math.pow

class SoundEffectTest {
    @Test fun vocalCurveCutsMudAndLiftsPresence() {
        assertEquals(-4.0, soundCurveDb(SoundMode.VOCAL, 1f, 300.0), 0.2)
        assertEquals(5.0, soundCurveDb(SoundMode.VOCAL, 1f, 3200.0), 0.2)
        assertTrue(soundCurveDb(SoundMode.VOCAL, 1f, 12000.0) > 1.5)  // air
        assertEquals(0.0, soundCurveDb(SoundMode.VOCAL, 1f, 50.0), 0.1)  // the bass is left alone
        assertTrue(soundCurveDb(SoundMode.VOCAL, 1f, 2500.0) > 3 && soundCurveDb(SoundMode.VOCAL, 1f, 4500.0) > 3)
    }

    @Test fun strengthScalesEverything() {
        for (hz in listOf(100.0, 300.0, 1000.0, 3200.0, 10000.0)) {
            assertEquals(soundCurveDb(SoundMode.VOCAL, 1f, hz) / 2, soundCurveDb(SoundMode.VOCAL, 0.5f, hz), 1e-9)
            assertEquals(0.0, soundCurveDb(SoundMode.VOCAL, 0f, hz), 0.0)
            assertEquals(0.0, soundCurveDb(SoundMode.OFF, 1f, hz), 0.0)
        }
        assertEquals(soundCurveDb(SoundMode.VOCAL, 1f, 3200.0), soundCurveDb(SoundMode.VOCAL, 7f, 3200.0), 0.0)  // clamped
        assertEquals(2.5f, squeeze(SoundMode.VOCAL, 1f).ratio, 1e-6f)
        assertEquals(1.75f, squeeze(SoundMode.VOCAL, 0.5f).ratio, 1e-6f)
        assertEquals(1f, squeeze(SoundMode.VOCAL, 0f).ratio, 0f)
        assertEquals(0f, squeeze(SoundMode.NIGHT, 0f).makeup, 0f)
    }

    // The input gain keeps every band at or under 0 dB; the gain after it brings music with as much in every octave
    // back to where it was.
    @Test fun preEqIsHeadroomSafeAndLevelMatched() {
        for (s in listOf(0.3f, 1f)) for (mode in SoundMode.entries) {
            val g = preEqGains(mode, s)
            val (input, back) = preEqLevels(g)
            assertTrue(g.all { it + input <= 1e-6f })
            var sum = 0.0
            var width = 0.0
            for (i in g.indices) {
                val oct = ln(PRE_EQ_CUTOFFS[i] / (if (i == 0) 20f else PRE_EQ_CUTOFFS[i - 1]).toDouble()) / ln(2.0)
                sum += 10.0.pow((g[i] + input + back) / 10.0) * oct
                width += oct
            }
            assertEquals(0.0, 10 * log10(sum / width), 1e-4)
        }
        assertEquals(0f to 0f, preEqLevels(preEqGains(SoundMode.OFF, 1f)))
    }

    @Test fun oldPhonesGetTheNearestEqualizerBands() {
        val centres = intArrayOf(60_000, 230_000, 910_000, 3_600_000, 14_000_000)  // a common five-band Equalizer, mHz
        val l = equalizerLevels(SoundMode.VOCAL, 1f, centres, -1500, 1500)
        assertEquals(0, l[3].toInt())  // presence is the top, so nothing goes over
        assertTrue(l.all { it <= 0 } && l[1] < l[0] && l[1] < l[2])  // mud cut most
        assertTrue(equalizerLevels(SoundMode.VOCAL, 1f, centres, -300, 300).all { it >= -300 })
        assertTrue(equalizerLevels(SoundMode.OFF, 1f, centres, -1500, 1500).all { it.toInt() == 0 })
    }

    @Test fun nightNeedsAndroid9() {
        assertFalse(SoundMode.NIGHT in SoundMode.available(26))
        assertTrue(SoundMode.NIGHT in SoundMode.available(28))
        assertEquals(SoundMode.OFF, SoundMode.of("loud"))
        assertEquals(SoundMode.VOCAL, SoundMode.of("vocal"))
    }
}
