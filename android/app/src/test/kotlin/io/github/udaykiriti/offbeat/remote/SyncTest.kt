package io.github.udaykiriti.offbeat.remote

import com.sun.net.httpserver.HttpServer
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Test
import java.io.File
import java.io.IOException
import java.net.InetSocketAddress
import java.nio.file.Files
import java.util.concurrent.CancellationException

class SyncTest {
    private lateinit var server: HttpServer
    private lateinit var dir: File
    private val song = ByteArray(300_000) { (it * 31 % 251).toByte() }
    private val ranges = mutableListOf<String>() // Range header of each file request, "-" for none
    private var drops = 0 // how many answers still break off half way
    private var etag = "\"300000-1700000000\""

    private val catalog = """{
        "playlists":[{"name":"Road: trip","ids":[1,2,99]},{"name":"Road? trip","ids":[2]}],
        "liked":[3,1],
        "songs":[
          {"id":1,"path":"AC_DC/Live_/a.wav","size":300000,"mtime":1700000000,"duration":1,"title":"a","artist":"AC/DC","album":"Live?"},
          {"id":2,"path":"Unknown artist/Unknown album/b.wav","size":5,"mtime":1,"duration":200,"title":"b","artist":""},
          {"id":3,"path":"AC_DC/Live_/a (2).wav","size":7,"mtime":1,"duration":1,"title":"a","artist":"AC/DC"}]}"""

    @Before
    fun start() {
        dir = Files.createTempDirectory("sync").toFile()
        server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/api/sync/file") { ex ->
            val range = ex.requestHeaders.getFirst("Range")
            ranges += range ?: "-"
            if (ex.requestURI.query != "id=1") {
                ex.sendResponseHeaders(404, -1)
                return@createContext ex.close()
            }
            val ifRange = ex.requestHeaders.getFirst("If-Range")
            val from = if (range != null && (ifRange == null || ifRange == etag)) range.removePrefix("bytes=").removeSuffix("-").toInt() else 0
            if (from > 0) ex.responseHeaders.add("Content-Range", "bytes $from-${song.size - 1}/${song.size}")
            ex.sendResponseHeaders(if (from > 0) 206 else 200, (song.size - from).toLong())
            val out = ex.responseBody
            if (drops > 0) {
                drops--
                out.write(song, from, 50_000)
                out.flush()
                ex.close() // short of Content-Length: the connection just ends
                return@createContext
            }
            out.write(song, from, song.size - from)
            out.close()
        }
        server.createContext("/api/sync/lyrics") { ex ->
            val (status, kind, text) = when (ex.requestURI.query) {
                "id=1" -> Triple(200, "timed", "[00:01.00]Héé\n")
                "id=2" -> Triple(200, "plain", "Just words\n")
                else -> Triple(404, "", "{\"error\":\"No lyrics\"}")
            }
            val b = text.toByteArray(Charsets.UTF_8)
            if (kind.isNotEmpty()) ex.responseHeaders.add("X-Lyrics", kind)
            ex.sendResponseHeaders(status, b.size.toLong())
            ex.responseBody.use { it.write(b) }
        }
        server.createContext("/api/likes") { ex ->
            val b = "{\"ids\":[3,1]}".toByteArray()
            ex.sendResponseHeaders(200, b.size.toLong())
            ex.responseBody.use { it.write(b) }
        }
        server.createContext("/api/sync/catalog") { ex ->
            val b = catalog.toByteArray()
            ex.sendResponseHeaders(200, b.size.toLong())
            ex.responseBody.use { it.write(b) }
        }
        server.start()
    }

    @After
    fun stop() {
        server.stop(0)
        dir.deleteRecursively()
    }

    private fun client() = Client("http://127.0.0.1:${server.address.port}", "secret")
    private val a get() = client().syncCatalog().songs.getValue(1)

    @Test
    fun parsesCatalog() {
        val c = client().syncCatalog()
        assertEquals(listOf(LIKED, "Road: trip", "Road? trip"), c.lists.map { it.name })
        assertEquals(listOf(3L, 1L), c.lists[0].ids)
        assertEquals(SyncSong(1, "AC_DC/Live_/a.wav", 300000, 1700000000, 1, "a", "AC/DC", "Live?"), c.songs[1])
        assertEquals("AC_DC/Live_", c.songs.getValue(1).folder)
        assertEquals("300000-1700000000", c.songs.getValue(1).etag)
        for (bad in listOf("../x.mp3", "/etc/x", "a//b.mp3", "a/./b.mp3", "a\\b.mp3"))
            try {
                parseCatalog(JSONObject("""{"songs":[{"id":1,"path":"$bad","size":1}]}""".replace("\\", "\\\\")))
                fail(bad)
            } catch (e: IOException) {
            }
    }

    @Test
    fun plansWhatToFetch() {
        val c = client().syncCatalog()
        val plan = planSync(c, setOf("Road: trip", LIKED, "Road? trip")) { it.id == 2L }
        assertEquals(listOf(3L, 1L), plan.fetch.map { it.id }) // each once, liked first, unknown id 99 dropped
        assertEquals(1, plan.skipped)
        assertEquals(listOf("Liked songs.m3u8", "Road_ trip.m3u8", "Road_ trip (2).m3u8"), plan.lists.map { it.first })
        assertTrue(planSync(c, setOf("nothing")) { false }.fetch.isEmpty())
    }

    @Test
    fun playlistsAreWhatUsbSyncWrites() {
        // Same strings as test_phone in tests/app_test.cpp.
        assertEquals("AC_DC_ Live_ _1_ _x_ ___", safeName("AC/DC: Live? <1> \"x\" *|\\ ..  "))
        assertEquals("_", safeName("..."))
        assertEquals("a_b", safeName("a\tb"))
        // As phone.cpp's safe_name: at most 240 bytes of UTF-8, the extension kept, no character split.
        val long = "x".repeat(247) + ".flac"                                // 252 bytes
        assertEquals("x".repeat(235) + ".flac", safeName(long))
        val utf = "é".repeat(150)                                           // 300 bytes, no extension
        assertEquals("é".repeat(120), safeName(utf))
        val odd = "a" + "é".repeat(150) + ".mp3"                            // the cut falls inside an é
        assertEquals("a" + "é".repeat(117) + ".mp3", safeName(odd))
        assertEquals(240, safeName("y".repeat(300)).toByteArray().size)
        assertEquals("a".repeat(240), safeName("a".repeat(240)))
        val c = client().syncCatalog()
        val liked = planSync(c, setOf(LIKED)) { false }.lists.single().second
        assertEquals("#EXTM3U\n# offbeat\n#EXTINF:1,AC/DC - a\nAC_DC/Live_/a (2).wav\n#EXTINF:1,AC/DC - a\nAC_DC/Live_/a.wav\n", liked)
        assertTrue(m3u8(listOf(c.songs.getValue(2).copy(title = "b\r\nc"))).endsWith("#EXTINF:200,b  c\nUnknown artist/Unknown album/b.wav\n"))
    }

    @Test
    fun downloadsWhole() {
        val f = File(dir, a.path)
        download(client(), a, FileSink(f), { false })
        assertArrayEquals(song, f.readBytes())
        assertFalse(File(f.path + ".part").exists())
        assertEquals(listOf("-"), ranges)
    }

    @Test
    fun resumesWithRange() {
        drops = 2
        val f = File(dir, a.path)
        var last = 0L
        download(client(), a, FileSink(f), { false }, { last = it }, pauseMs = 0)
        assertArrayEquals(song, f.readBytes())
        assertEquals(listOf("-", "bytes=50000-", "bytes=100000-"), ranges)
        assertEquals(300000L, last)
    }

    @Test
    fun resumesALeftoverPart() {
        val f = File(dir, a.path)
        f.parentFile!!.mkdirs()
        File(f.path + ".part").writeBytes(song.copyOf(1234)) // from a run that was killed
        download(client(), a, FileSink(f), { false })
        assertArrayEquals(song, f.readBytes())
        assertEquals(listOf("bytes=1234-"), ranges)
    }

    @Test
    fun startsOverWhenTheSongChanged() {
        etag = "\"other\""
        val f = File(dir, a.path)
        f.parentFile!!.mkdirs()
        File(f.path + ".part").writeBytes(ByteArray(1234) { 7 })
        download(client(), a, FileSink(f), { false })
        assertArrayEquals(song, f.readBytes())
    }

    @Test
    fun dropsThePartialWhenTheConnectionKeepsBreaking() {
        drops = 3
        val f = File(dir, a.path)
        try {
            download(client(), a, FileSink(f), { false }, pauseMs = 0)
            fail()
        } catch (e: IOException) {
        }
        assertEquals(3, ranges.size)
        assertFalse(f.exists())
        assertFalse(File(f.path + ".part").exists())
    }

    @Test
    fun dropsThePartialOnCancel() {
        val f = File(dir, a.path)
        var calls = 0
        try {
            download(client(), a, FileSink(f), { ++calls > 2 })
            fail()
        } catch (e: CancellationException) {
        }
        assertFalse(f.exists())
        assertFalse(File(f.path + ".part").exists())
    }

    @Test
    fun noRetryForAnUnknownSong() {
        val f = File(dir, a.path)
        try {
            download(client(), a.copy(id = 99), FileSink(f), { false }, pauseMs = 0)
            fail()
        } catch (e: ApiException) {
            assertEquals(404, e.status)
        }
        assertEquals(1, ranges.size) // trying again would not help
        assertFalse(File(f.path + ".part").exists())
    }

    @Test
    fun indexMapsIdsToPlaces() {
        val f = File(dir, "sync-index.json")
        assertTrue(SyncIndex.read(f).isEmpty())
        SyncIndex.put(f, mapOf(1L to "content://media/external/audio/media/5"))
        SyncIndex.put(f, mapOf(2L to "/sdcard/Music/b.wav", 1L to "content://media/external/audio/media/6"))
        assertEquals(mapOf(1L to "content://media/external/audio/media/6", 2L to "/sdcard/Music/b.wav"), SyncIndex.read(f))
        assertEquals(2L, SyncIndex.idOf(f, "/sdcard/Music/b.wav"))
        assertNull(SyncIndex.idOf(f, "/sdcard/Music/c.wav"))
        f.writeText("not json")
        assertTrue(SyncIndex.read(f).isEmpty())
    }

    @Test
    fun lyricsGoToPrivateFiles() {
        val lyrics = File(dir, "lyrics")
        lyrics.mkdirs()
        File(lyrics, "1.txt").writeText("old")    // was plain, now timed
        File(lyrics, "3.lrc").writeText("[00:01.00]old")  // offbeat has none any more
        assertEquals(2, fetchLyrics(client(), listOf(1L, 2L, 3L), lyrics) { false })
        assertEquals("[00:01.00]Héé\n", lyricsFile(lyrics, 1)!!.readText())
        assertEquals("1.lrc", lyricsFile(lyrics, 1)!!.name)
        assertEquals("2.txt", lyricsFile(lyrics, 2)!!.name)
        assertNull(lyricsFile(lyrics, 3))
        assertEquals(setOf("1.lrc", "2.txt"), lyrics.list()!!.toSet())
        assertEquals(0, fetchLyrics(client(), listOf(1L), lyrics) { true })  // cancelled: stops, keeps what is there
        assertEquals(setOf(3L, 1L), client().likes())
    }

    @Test
    fun syncedListsAreKept() {
        val c = client().syncCatalog()
        assertEquals(mapOf("Road_ trip.m3u8" to listOf(1L, 2L)), planSync(c, setOf("Road: trip")) { false }.ids)
        val f = File(dir, "synced-lists.json")
        assertTrue(SyncIndex.readLists(f).isEmpty())
        SyncIndex.putLists(f, mapOf("Road_ trip" to listOf(1L, 2L), "Liked songs" to listOf(3L)))
        SyncIndex.putLists(f, mapOf("Road_ trip" to listOf(2L, 1L)))
        assertEquals(mapOf("Road_ trip" to listOf(2L, 1L), "Liked songs" to listOf(3L)), SyncIndex.readLists(f))
        assertEquals(6L, SyncIndex.rowOf("content://media/external_primary/audio/media/6"))
        assertNull(SyncIndex.rowOf("/sdcard/Music/b.wav"))
    }
}
