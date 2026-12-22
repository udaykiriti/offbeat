package io.github.udaykiriti.offbeat.remote.player

import com.sun.net.httpserver.HttpServer
import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.net.InetSocketAddress
import kotlin.random.Random

class PlayerLogicTest {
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
}
