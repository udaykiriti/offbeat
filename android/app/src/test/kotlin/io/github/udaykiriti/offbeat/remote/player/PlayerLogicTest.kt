package io.github.udaykiriti.offbeat.remote.player

import com.sun.net.httpserver.HttpServer
import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.net.InetSocketAddress
import kotlin.random.Random

class PlayerLogicTest {
    @Test fun historyFileSurvivesAHalfWrittenLine() {
        val f = File.createTempFile("history", ".jsonl").apply { deleteOnExit() }
        fun play(t: String) = PlayEvent(id = null, title = t, artist = "a", album = "b", durationMs = 1000, playedAt = 1,
            msPlayed = 900, end = "finished", chosen = false, likedChange = null)
        f.writeText("{\"event_id\":\"half")  // a crash in the middle of a write
        val h = HistoryFile(f)
        h.add(play("one"))
        h.add(play("two"))
        val waiting = h.oldest(10)
        assertEquals(listOf("one", "two"), waiting.map { it.title })
        h.remove(setOf(waiting[0].eventId))
        assertEquals(listOf("two"), h.oldest(10).map { it.title })
        assertFalse(f.readText().contains("half"))  // the broken line went with the first removal
    }

    @Test fun countsHeardTimeWithoutPausesOrSeeks() {
        val c = PlayCounter(0, 200_000)
        assertFalse(c.counts)
        c.poll(10_000); c.poll(10_000)          // paused: no progress
        c.seek(100_000); c.poll(105_000)        // seeked ahead: the jump is not heard
        c.seek(50_000); c.poll(52_000)          // seeked back
        assertEquals(17_000, c.heardMs)
        assertTrue(c.counts)
        val d = PlayCounter(0, 200_000); d.poll(199_500); d.finish()
        assertEquals(200_000, d.heardMs)
        val e = PlayCounter(0, 200_000); e.poll(150_000); e.finish()  // the file stopped early: at most 1 s more
        assertEquals(151_000, e.heardMs)
    }

    @Test fun m3uRelativePathsUtf8Comments() {
        val dir = File("/sdcard/Music")
        val text = "\uFEFF#EXTM3U\n#EXTINF:215,Björk - Jóga\nBjörk/Homogenic/Jóga.flac\r\n\n  # note\n" +
            "..\\Other\\a b.mp3\nfile:///sdcard/Music/x%20y.ogg\n/abs/100%.mp3\n"
        assertEquals(
            listOf("/sdcard/Music/Björk/Homogenic/Jóga.flac", "/sdcard/Other/a b.mp3", "/sdcard/Music/x y.ogg", "/abs/100%.mp3"),
            M3u.parse(text, dir).map { it.path })
    }

    @Test fun m3uReadsFileAsUtf8() {
        val f = File.createTempFile("list", ".m3u8"); f.deleteOnExit()
        f.writeText("Ärtist/Song.mp3\n", Charsets.UTF_8)
        assertEquals(File(f.parentFile, "Ärtist/Song.mp3"), M3u.read(f).single())
    }

    @Test fun queueRepeatAndShuffle() {
        val q = PlayQueue<String>(Random(1))
        q.set(listOf("a", "b", "c"), 1)
        assertEquals("b", q.current)
        assertEquals("c", q.next()); assertNull(q.next())        // repeat off: stops at the end
        q.repeat = PlayQueue.Repeat.ALL
        assertEquals("a", q.next())                               // wraps
        assertEquals("c", q.previous())                           // wraps back
        q.repeat = PlayQueue.Repeat.ONE
        assertEquals("c", q.next()); assertEquals("a", q.next(user = true))
        q.repeat = PlayQueue.Repeat.OFF
        q.setShuffle(true)
        assertEquals("a", q.current)                              // the playing song stays
        val seen = mutableListOf(q.current!!)
        while (true) seen += q.next() ?: break
        assertEquals(setOf("a", "b", "c"), seen.toSet()); assertEquals(3, seen.size)
        q.setShuffle(false)
        assertEquals(seen.last(), q.current)
        assertNull(PlayQueue<String>().apply { set(emptyList(), 0) }.next())
    }

    @Test fun historyBatchesAndRetries() {
        val store = object : HistoryStore {
            val list = (1..1200).map { PlayEvent(id = null, title = "t\"$it", artist = "a", album = "b", durationMs = 1,
                playedAt = it.toLong(), msPlayed = 1, end = "finished", chosen = true, likedChange = null) }.toMutableList()
            override fun oldest(n: Int) = list.take(n)
            override fun remove(eventIds: Set<String>) { list.removeAll { it.eventId in eventIds } }
        }
        val sizes = mutableListOf<Int>()
        var calls = 0
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/api/history") { x ->
            val body = x.requestBody.readBytes().decodeToString()
            val n = Regex("\"event_id\"").findAll(body).count()
            val ok = ++calls != 2 && x.requestHeaders.getFirst("Authorization") == "Bearer tok"
            if (ok) sizes += n
            val answer = (if (ok) "{\"accepted\":$n,\"duplicate\":0}" else "busy").toByteArray()
            x.sendResponseHeaders(if (ok) 200 else 503, answer.size.toLong())
            x.responseBody.use { it.write(answer) }
        }
        server.start()
        try {
            val sender = HistorySender("http://127.0.0.1:${server.address.port}", "tok", store)
            assertFalse(sender.sendAll())                       // second batch fails
            assertEquals(700, store.list.size)                  // only the accepted batch is gone
            assertTrue(sender.sendAll())                        // the retry resends it
            assertEquals(listOf(500, 500, 200), sizes)
            assertTrue(store.list.isEmpty())
        } finally { server.stop(0) }
        val like = PlayEvent(eventId = "e1", id = 7, title = "a\"b\\c\n", artist = "", album = "", durationMs = 0,
            playedAt = 0, msPlayed = 0, end = "stopped", chosen = false, likedChange = "like")
        store.list += like
        assertFalse(HistorySender("http://127.0.0.1:1", "tok", store).sendAll())  // nobody listening: kept
        assertEquals(listOf(like), store.list)
        assertTrue(like.json().contains("\"title\":\"a\\\"b\\\\c\\u000a\""))
        assertTrue(like.json().contains("\"id\":7,") && like.json().endsWith("\"liked_change\":\"like\"}"))
    }

    @Test fun lrcTimesOffsetAndWordTimes() {
        val l = Lrc.parse("\uFEFF[ar:Band]\n[offset:+500]\n[00:01.50][01:02]La <00:02.00>la\n\n[00:10.25]Two\n[bad line\n")
        assertTrue(l.timed)
        assertEquals(listOf(Lrc.Line(1000, "La la"), Lrc.Line(9750, "Two"), Lrc.Line(61500, "La la")), l.lines)
        assertEquals(-1, l.lineAt(999)); assertEquals(0, l.lineAt(1000)); assertEquals(1, l.lineAt(60_000)); assertEquals(2, l.lineAt(99_000))
        assertEquals(400, Lrc.parse("[offset:-300]\n[00:00.10]Two").lines.single().ms)
        val plain = Lrc.parse("\n[Chorus]\nWords here\n\n")
        assertFalse(plain.timed)
        assertEquals(listOf("[Chorus]", "Words here"), plain.lines.map { it.text })
        assertEquals(-1, plain.lineAt(5000))
        assertEquals(listOf("[ar:x]", "", "b"), Lrc.plain("[ar:x]\n\nb\n\n").lines.map { it.text })
    }

    @Test fun syncedPlaylistsWinByName() {
        val songs = mapOf(1L to "one", 2L to "two")
        val merged = mergeLists(mapOf("Road" to listOf(2L, 9L, 1L)), songs::get,
            listOf("road" to listOf("usb"), "Other" to listOf("x")))
        assertEquals(listOf("Road" to listOf("two", "one"), "Other" to listOf("x")), merged)
        assertEquals(listOf("Other" to listOf("x")), mergeLists(emptyMap(), songs::get, listOf("Other" to listOf("x"))))
    }

    @Test fun likesNewestChangeWins() {
        // offbeat ids 1..4 synced to rows 11..14; offbeat likes 1 and 2; the phone changed 12 and 14 after asking.
        val rows = mapOf(1L to 11L, 2L to 12L, 3L to 13L, 4L to 14L)
        val changed = mapOf(12L to 2000L, 13L to 500L, 14L to 1000L)
        assertEquals(mapOf(11L to true, 13L to false),
            mergeLikes(setOf(1L, 2L, 7L), rows, { changed[it] ?: 0 }, asked = 1000))
    }

    private fun events(n: Int, title: String) = (1..n).map { PlayEvent(id = null, title = title, artist = "a", album = "b",
        durationMs = 1, playedAt = it.toLong(), msPlayed = 1, end = "finished", chosen = true, likedChange = null) }.toMutableList()

    private fun storeOf(list: MutableList<PlayEvent>) = object : HistoryStore {
        override fun oldest(n: Int) = list.take(n)
        override fun remove(eventIds: Set<String>) { list.removeAll { it.eventId in eventIds } }
    }

    @Test fun historyBatchesStayUnder256KiB() {
        // offbeat answers 413 to a body over 256 KiB; 500 entries with long titles are bigger than that.
        val list = events(500, "é".repeat(400))
        list.add(1, events(1, "x".repeat(300 shl 10)).single())  // one entry no request can ever carry
        val bodies = mutableListOf<Int>()
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/api/history") { x ->
            val size = x.requestBody.readBytes().size
            val ok = size <= 256 shl 10
            if (ok) bodies += size
            val answer = (if (ok) "{\"accepted\":1,\"duplicate\":0}" else "{\"error\":\"Body too large\"}").toByteArray()
            x.sendResponseHeaders(if (ok) 200 else 413, answer.size.toLong())
            x.responseBody.use { it.write(answer) }
        }
        server.start()
        try {
            assertTrue(HistorySender("http://127.0.0.1:${server.address.port}", "tok", storeOf(list)).sendAll())
            assertTrue(list.isEmpty())
            assertTrue(bodies.size >= 2)
        } finally { server.stop(0) }
    }

    @Test fun historyNeverFollowsRedirects() {
        val list = events(3, "t")
        var elsewhere = 0
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/api/history") { x ->
            x.requestBody.readBytes()
            x.responseHeaders.add("Location", "http://127.0.0.1:${server.address.port}/elsewhere")
            x.sendResponseHeaders(302, -1); x.close()
        }
        server.createContext("/elsewhere") { x ->
            elsewhere++
            val answer = "{}".toByteArray()
            x.sendResponseHeaders(200, answer.size.toLong()); x.responseBody.use { it.write(answer) }
        }
        server.start()
        try {
            assertFalse(HistorySender("http://127.0.0.1:${server.address.port}", "tok", storeOf(list)).sendAll())
            assertEquals(0, elsewhere)    // the token went nowhere else
            assertEquals(3, list.size)    // and nothing was taken for sent
        } finally { server.stop(0) }
    }

    @Test fun historyStaysOffTheHomeNetwork() {
        val list = events(2, "t")
        var calls = 0
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/api/history") { x ->
            calls++
            val answer = "{\"accepted\":2,\"duplicate\":0}".toByteArray()
            x.sendResponseHeaders(200, answer.size.toLong()); x.responseBody.use { it.write(answer) }
        }
        server.start()
        io.github.udaykiriti.offbeat.remote.onHomeNetwork = { false }
        try {
            assertFalse(HistorySender("http://127.0.0.1:${server.address.port}", "tok", storeOf(list)).sendAll())
        } finally { io.github.udaykiriti.offbeat.remote.onHomeNetwork = { true }; server.stop(0) }
        assertEquals(0, calls)
        assertEquals(2, list.size)
    }

    @Test fun playStatsKeepCountsAndOrder() {
        val f = File.createTempFile("plays", ".txt").apply { deleteOnExit() }
        f.writeText("broken line\n")
        val p = PlayStats(f)
        p.record(1, 100); p.record(2, 300); p.record(1, 200); p.record(3, 50)
        val s = p.read()
        assertEquals(2, s[1]!!.count); assertEquals(200L, s[1]!!.last)
        assertEquals(listOf(2L, 1L, 3L), PlayStats.recent(s, 10))
        assertEquals(listOf(1L, 2L), PlayStats.most(s, 2))
        assertEquals(emptyMap<Long, PlayStats.Entry>(), PlayStats.parse("1 x 2\n\n3 4"))
    }

    @Test fun playStatsFadeAndWeigh() {
        val day = 86_400_000L
        // A file from before the score: the count stands in.
        assertEquals(PlayStats.Entry(4, 9, 4.0), PlayStats.parse("7 4 9\n")[7])
        assertEquals(emptyMap<Long, PlayStats.Entry>(), PlayStats.parse("7 4 9 x\n7 4 9 -1\n7 4 9 NaN"))
        val f = File.createTempFile("plays", ".txt").apply { deleteOnExit() }
        val p = PlayStats(f)
        repeat(10) { p.record(1, 1000 * day + it) }                          // loved four months ago
        repeat(3) { p.record(2, 1120 * day + it) }                           // played now
        repeat(5) { p.record(3, 1120 * day + it, heardMs = 5_000, finished = false) }  // skipped at once
        p.record(4, 1120 * day, heardMs = 60_000, finished = false)          // half heard
        assertEquals(listOf(2L, 1L, 4L, 3L), PlayStats.most(p.read(), 4))
        assertEquals(4, p.read().size)
    }

    @Test fun balancedShuffleSpreadsArtists() {
        // 300 songs: artist k has about 60 / (k + 1); album = artist and a number.
        val rnd = Random(4)
        val weights = (0 until 40).map { 1.0 / (it + 1) }
        val songs = (0 until 300).map { i ->
            var x = rnd.nextDouble() * weights.sum(); var a = 0
            while (x > weights[a]) { x -= weights[a]; a++ }
            "a$a" to "a$a.${i % 3}"
        }
        fun score(order: List<Int>): Double {  // per artist: smallest gap over the even gap, averaged
            val at = order.indices.groupBy { songs[order[it]].first }.values.filter { it.size > 1 }
            return at.sumOf { p -> minOf(1.0, p.zipWithNext { x, y -> y - x }.min() * p.size / order.size.toDouble()) } / at.size
        }
        var plain = 0.0; var spread = 0.0; var clumps = 0
        for (seed in 0 until 20) {
            val o = PlayQueue.balanced(songs, Random(seed), { it.first }, { it.second })
            assertEquals(songs.indices.toList(), o.sorted())
            assertEquals(o, PlayQueue.balanced(songs, Random(seed), { it.first }, { it.second }))
            clumps += o.zipWithNext().count { (x, y) -> songs[x].first == songs[y].first }
            spread += score(o) / 20; plain += score(songs.indices.shuffled(Random(seed))) / 20
        }
        println("balanced shuffle: spread $spread, plain shuffle $plain, clumps $clumps in 20 lists")
        assertTrue(spread > 2 * plain && clumps <= 20)
        // The queue keeps the current song first and shuffles the rest the same way.
        val q = PlayQueue<Pair<String, String>>(Random(1), { it.first }, { it.second })
        q.set(songs, 5); q.setShuffle(true)
        assertEquals(songs[5], q.current); assertEquals(299, q.upcoming().size)
    }

    @Test fun queueUpcomingAndJump() {
        val q = PlayQueue<String>()
        q.set(listOf("a", "b", "c", "d"), 1)
        assertEquals(listOf("c", "d"), q.upcoming())
        assertEquals("d", q.jump(1))
        assertEquals(emptyList<String>(), q.upcoming())
        assertNull(q.jump(0))
        assertEquals("d", q.current)
    }

    @Test fun rewindAfterTheEndStartsFromTheFirstSong() {
        val q = PlayQueue<String>().apply { set(listOf("a", "b", "c"), 2) }
        assertEquals(null, q.next())
        q.rewind()
        assertEquals("a", q.current)
        assertEquals("b", q.next())
    }

    @Test fun previousRestartsPastThreeSecondsOrOnTheFirstSong() {
        val q = PlayQueue<String>().apply { set(listOf("a", "b", "c"), 1) }
        assertEquals(true, q.restartsOnPrevious(3001))
        assertEquals(false, q.restartsOnPrevious(3000))
        q.previous()
        assertEquals("a", q.current)
        assertEquals(true, q.restartsOnPrevious(0))
        q.repeat = PlayQueue.Repeat.ALL
        assertEquals(false, q.restartsOnPrevious(0))
    }

    @Test fun tidiesOnlyNamesThatAreTheFilesOwn() {
        fun of(stem: String) = tidyTitle(stem, "$stem.mp3")
        assertEquals("Lantern Light Frost Line", of("Lantern_Light___Frost_Line"))
        assertEquals("Window Seat", of("02 Window Seat"))
        assertEquals("Window Seat", of("12 - Window_Seat_(Official_Video)_320kbps"))
        assertEquals("Thaw", of("Thaw [320 Kbps] - www.example.com"))
        assertEquals("Thaw", of("Thaw [a1B2c3D4e5_]"))
        // Names that only look like clutter stay.
        for (keep in listOf("99 Problems", "1979", "7-11", "02", "Thaw [Performance]", "Thaw (Live)", "Mr. Blue", "www.example.com"))
            assertEquals(keep, of(keep))
        assertEquals("02_a tag", tidyTitle("02_a tag", "other.mp3"))  // a real tag is never touched
    }
}
