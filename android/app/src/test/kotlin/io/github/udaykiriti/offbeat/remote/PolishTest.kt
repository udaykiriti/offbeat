package io.github.udaykiriti.offbeat.remote

import io.github.udaykiriti.offbeat.remote.player.PlayQueue
import io.github.udaykiriti.offbeat.remote.player.SavedQueue
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.ConnectException
import java.net.SocketTimeoutException

class PolishTest {
    private fun hex(c: Int) = "#%06x".format(c and 0xFFFFFF)

    // docs/themes.md "With offbeat", every cell.
    @Test fun offbeatRolesMatchTheSpec() {
        val want = mapOf(
            ThemeMode.DARK to listOf("#171412", "#211d1a", "#2d2924", "#38322c", "#4a423a", "#ebe8e5", "#ada8a4", "#76706b", "#f2a65a", "#302112", "#ffb4ab"),
            ThemeMode.BLACK to listOf("#000000", "#110f0e", "#1f1c19", "#2a2622", "#3e3832", "#ebe8e5", "#ada8a4", "#76706b", "#f2a65a", "#302112", "#ffb4ab"),
            ThemeMode.LIGHT to listOf("#f9f7f5", "#f2eeeb", "#e7e3de", "#ddd7d2", "#c3bcb6", "#1c1917", "#5e5955", "#9d9995", "#9a4c0c", "#ffffff", "#b3261e"),
        )
        for ((mode, cells) in want) {
            val p = palette(Accent.OFFBEAT, mode)
            val got = listOf(p.background, p.surface, p.surfaceVariant, p.divider, p.outline, p.text, p.textSecondary, p.faint,
                p.accent, p.onAccent, p.error).map(::hex)
            assertEquals("$mode", cells, got)
        }
    }

    // docs/themes.md "Contrast rule", for the six accents in every mode.
    @Test fun everyAccentKeepsContrast() {
        for (mode in listOf(ThemeMode.LIGHT, ThemeMode.DARK, ThemeMode.BLACK)) for (a in Accent.entries.take(6)) {
            val p = palette(a, mode)
            for (bg in listOf(p.background, p.surface, p.surfaceVariant)) for (fg in listOf(p.text, p.textSecondary, p.accent))
                assertTrue("$mode $a ${hex(fg)} on ${hex(bg)}", contrast(fg, bg) >= 4.5)
            assertTrue("$mode $a on-accent", contrast(p.onAccent, p.accent) >= 4.5)
            assertTrue("$mode $a error", contrast(p.error, p.background) >= 4.5)
        }
    }

    @Test fun unknownThemeValuesCountAsDefault() {
        assertEquals(ThemeMode.SYSTEM, themeModeOf("purple"))
        assertEquals(Accent.OFFBEAT, accentOf(null))
        assertEquals(Accent.ROSE, accentOf("rose"))
    }

    @Test fun coverAccentPicksTheLivelyHueAndKeepsContrast() {
        // Mostly grey with a quarter of blue and a little red: blue wins.
        val px = IntArray(576) { i -> when { i < 144 -> 0xFF2050D0.toInt(); i < 170 -> 0xFFE02020.toInt(); else -> 0xFF808080.toInt() } }
        for (mode in listOf(ThemeMode.LIGHT, ThemeMode.DARK, ThemeMode.BLACK)) {
            val c = coverAccent(px, mode)!!
            val h = hsl(c).first
            assertTrue("hue $h", h in 210.0..240.0)
            val p = palette(c, mode)
            for (bg in listOf(p.background, p.surface, p.surfaceVariant)) assertTrue("$mode ${hex(c)}", contrast(c, bg) >= 4.5)
            assertTrue(contrast(p.onAccent, c) >= 4.5)
        }
    }

    @Test fun greyCoverKeepsOffbeat() {
        val grey = IntArray(576) { i -> if (i < 20) 0xFFFF0000.toInt() else (0xFF000000.toInt() or (i % 256 * 0x010101)) }
        assertNull(coverAccent(grey, ThemeMode.DARK))  // 20 of 576 red pixels are under 5 %
        assertNull(coverAccent(IntArray(0), ThemeMode.DARK))
    }

    private class MapStore : Store {
        val map = HashMap<String, String>()
        override fun get(key: String) = map[key]
        override fun set(key: String, value: String?) { if (value == null) map.remove(key) else map[key] = value }
    }

    @Test fun settingsRoundTrip() {
        val s = MapStore()
        assertEquals(Settings(), Settings.read(s))
        val changed = Settings(ThemeMode.BLACK, Accent.COVER, syncLyrics = false, gapless = false, resume = false, animations = false, evenVolume = false,
            soundMode = io.github.udaykiriti.offbeat.remote.player.SoundMode.VOCAL, soundStrength = 40)
        changed.save(s)
        assertEquals("black", s.map["theme_mode"])
        assertEquals("cover", s.map["theme_accent"])
        assertEquals("vocal", s.map["sound_mode"])
        assertEquals(changed, Settings.read(s))
    }

    @Test fun onboardingShowsOnceAndNotAfterAnUpdate() {
        val s = MapStore()
        assertTrue(Settings.showOnboarding(s))
        Settings.onboarded(s)
        assertTrue(!Settings.showOnboarding(s))
        val paired = MapStore().apply { map["token"] = "t" }  // paired with 0.2, before onboarding existed
        assertTrue(!Settings.showOnboarding(paired))
    }

    @Test fun queueSaveAndRestore() {
        val q = SavedQueue(listOf(5, 9, 2), 1, 61000, true, PlayQueue.Repeat.ALL)
        assertEquals(q, SavedQueue.parse(q.text()))
        assertNull(SavedQueue.parse("offbeat-queue 1\nindex=3\nids=1,2\n"))  // index past the end
        assertNull(SavedQueue.parse("offbeat-queue 1\nindex=0\nids=1,x\n"))
        assertNull(SavedQueue.parse("offbeat-queue 1\nindex=0\npos=5"))      // cut short before the ids
        assertNull(SavedQueue.parse(""))
        val f = java.io.File.createTempFile("queue", ".txt")
        try { q.write(f); assertEquals(q, SavedQueue.read(f)) } finally { f.delete() }

        val byId = mapOf(5L to "a", 2L to "c")  // song 9 was deleted
        assertEquals(listOf("a", "c") to 1, SavedQueue.restore(q, byId))
        assertNull(SavedQueue.restore(q, emptyMap<Long, String>()))
    }

    @Test fun networkErrorsInPlainKinds() {
        assertEquals(NetProblem.OFF_WIFI, problemOf(OffWifiException()))
        assertEquals(NetProblem.NOT_PAIRED, problemOf(ApiException(401, "x")))
        assertEquals(NetProblem.TOO_MANY, problemOf(ApiException(429, "x")))
        assertEquals(NetProblem.REFUSED, problemOf(ApiException(500, "x")))
        assertEquals(NetProblem.SLOW, problemOf(SocketTimeoutException()))
        assertEquals(NetProblem.NO_ANSWER, problemOf(java.io.IOException("wrapped", ConnectException())))
        assertEquals(NetProblem.OTHER, problemOf(IllegalStateException()))
    }

    // The playing song's bars: never flat, never past the top, and the 1.8 s loop meets itself without a jump.
    @Test fun levelBarsStayInRangeAndLoop() {
        for (i in 0..2) {
            for (k in 0..100) assertTrue(level(k / 100f, i) in 0.3f..1.0001f)
            assertEquals(level(0f, i), level(1f, i), 1e-4f)
        }
    }
}
