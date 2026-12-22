package io.github.udaykiriti.offbeat.remote.player

import org.junit.Assert.*
import org.junit.Test

class SleepTimerTest {
    private var t = 1_000_000L
    private val timer = SleepTimer { t }

    @Test fun countsDownAndIsDueAtTheEnd() {
        assertFalse(timer.on); assertNull(timer.leftMs()); assertFalse(timer.due())
        timer.set(15)
        assertTrue(timer.on)
        assertEquals(15 * 60_000L, timer.leftMs())
        t += 14 * 60_000L
        assertEquals(60_000L, timer.leftMs()); assertFalse(timer.due())
        t += 60_000L
        assertEquals(0L, timer.leftMs()); assertTrue(timer.due())
        t += 5_000L
        assertEquals(0L, timer.leftMs())  // never below 0
        timer.set(30)  // a new choice starts again from now
        assertEquals(30 * 60_000L, timer.leftMs()); assertFalse(timer.due())
    }

    @Test fun fadesOverTheLastTenSeconds() {
        timer.set(60)
        assertEquals(1f, timer.volume(), 0f)
        t += 60 * 60_000L - 10_000L
        assertEquals(1f, timer.volume(), 0f)
        t += 5_000L
        assertEquals(0.5f, timer.volume(), 1e-6f)
        t += 4_000L
        assertEquals(0.1f, timer.volume(), 1e-6f)
        t += 1_000L
        assertEquals(0f, timer.volume(), 0f)
    }

    @Test fun endOfSongStopsOnceWithoutAClock() {
        timer.set(45)
        timer.setEndOfSong()  // replaces the timed stop
        assertTrue(timer.on); assertTrue(timer.endOfSong)
        assertNull(timer.leftMs()); assertEquals(1f, timer.volume(), 0f)
        t += 3 * 3_600_000L
        assertFalse(timer.due())
        assertTrue(timer.stopsAtSongEnd())
        assertFalse(timer.on)
        assertFalse(timer.stopsAtSongEnd())  // the next song plays on
    }

    @Test fun cancelAndOffStopNothing() {
        timer.set(15); t += 14 * 60_000L + 55_000L
        assertTrue(timer.volume() < 1f)
        timer.cancel()
        assertFalse(timer.on); assertFalse(timer.due()); assertEquals(1f, timer.volume(), 0f)
        timer.setEndOfSong(); timer.cancel()
        assertFalse(timer.stopsAtSongEnd())
        timer.set(15); timer.set(0)  // Off in the sheet
        assertFalse(timer.on); assertNull(timer.leftMs())
    }
}
