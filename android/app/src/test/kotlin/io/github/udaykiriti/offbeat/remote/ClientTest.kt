package io.github.udaykiriti.offbeat.remote

import com.sun.net.httpserver.HttpServer
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Test
import java.net.InetSocketAddress

class ClientTest {
    private lateinit var server: HttpServer
    private val seen = mutableListOf<String>() // "METHOD uri auth body"
    private val ports = mutableSetOf<Int>() // the phone's side of each connection

    private val state = """{"rev":7,"playing":true,"position_ms":61000,"duration_ms":215000,"volume":0.5,
        "shuffle":true,"repeat":"all","track":{"id":17,"title":"Song","artist":"Band","album":"LP"},
        "queue":[{"id":18,"title":"Next","artist":"Other"}]}"""

    @Before
    fun startServer() {
        server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/") { ex ->
            val body = ex.requestBody.readBytes().toString(Charsets.UTF_8)
            val auth = ex.requestHeaders.getFirst("Authorization") ?: "-"
            seen += "${ex.requestMethod} ${ex.requestURI} $auth $body"
            ports += ex.remoteAddress.port
            val (code, answer) = when {
                ex.requestURI.path == "/api/hello" -> 200 to """{"app":"offbeat","version":"0.1.0","api":1}"""
                auth != "Bearer secret" && ex.requestURI.path != "/api/pair" -> 401 to """{"error":"pair again"}"""
                ex.requestURI.path == "/api/pair" ->
                    if (JSONObject(body).getString("code") == "123456") 200 to """{"token":"secret","host_name":"desk"}"""
                    else 429 to """{"error":"wait"}"""
                ex.requestURI.path == "/api/remote/state" && ex.requestURI.query?.startsWith("since=7") == true -> 200 to """{"changed":false}"""
                ex.requestURI.path == "/api/remote/state" -> 200 to state
                ex.requestURI.path == "/api/remote/cmd" -> 200 to """{"ok":true}"""
                ex.requestURI.path == "/api/unpair" -> 200 to """{"ok":true}"""
                ex.requestURI.path == "/api/handoff" && ex.requestMethod == "GET" ->
                    200 to """{"queue":[17,18],"index":0,"position_ms":61000,"playing":true,"shuffle":false,"repeat":"all"}"""
                ex.requestURI.path == "/api/handoff" -> 200 to """{"ok":true,"index":0,"skipped":0}"""
                ex.requestURI.path == "/api/remote/search" -> 200 to """{"results":[{"id":3,"title":"Found","artist":"A"}]}"""
                ex.requestURI.toString() == "/api/cover?id=17&size=256" -> 200 to "JPEG"
                else -> 404 to """{"error":"no such song"}"""
            }
            val bytes = answer.toByteArray()
            ex.sendResponseHeaders(code, bytes.size.toLong())
            ex.responseBody.use { it.write(bytes) }
        }
        server.start()
    }

    @After
    fun stopServer() = server.stop(0)

    private fun client(token: String? = "secret") = Client("http://127.0.0.1:${server.address.port}", token)

    @Test
    fun helloAndPair() {
        assertEquals("offbeat", client(null).hello().getString("app"))
        val r = client(null).pair("123456", "Phone")
        assertEquals("secret", r.getString("token"))
        assertEquals("desk", r.getString("host_name"))
        assertEquals(JSONObject("""{"code":"123456","device":"Phone"}""").toString(),
            JSONObject(seen.last().substringAfter("- ")).toString())
    }

    @Test
    fun lockoutIs429() {
        try {
            client(null).pair("000000", "Phone"); fail()
        } catch (e: ApiException) {
            assertEquals(429, e.status)
            assertEquals("wait", e.message)
            assertFalse(e.needsPairing)
        }
    }

    @Test
    fun handoffBothWays() {
        assertEquals(Handoff(listOf(17L, 18L), 0, 61000, shuffle = false, repeat = "all", playing = true), client().handoff())
        client().handoff(Handoff(listOf(18L), 0, 1500, shuffle = true, repeat = "one"))
        assertTrue(seen.last().startsWith("POST /api/handoff Bearer secret "))
        assertEquals(JSONObject("""{"queue":[18],"index":0,"position_ms":1500,"shuffle":true,"repeat":"one"}""").toString(),
            JSONObject(seen.last().substringAfter("secret ")).toString())
        try {
            client("old").handoff(); fail()
        } catch (e: ApiException) {
            assertTrue(e.needsPairing)
        }
    }

    @Test
    fun stateAndUnchanged() {
        val s = client().state()!!
        assertEquals(7L, s.rev)
        assertTrue(s.playing)
        assertEquals(61000L, s.positionMs)
        assertEquals(0.5, s.volume, 1e-9)
        assertEquals("all", s.repeat)
        assertEquals(Track(17, "Song", "Band", "LP"), s.track)
        assertEquals(listOf(Track(18, "Next", "Other", "")), s.queue)
        assertNull(client().state(7))
        assertNull(client().state(7, waitS = 25))  // an offbeat without long poll answers at once, the same way
        assertEquals("GET /api/remote/state?since=7&wait=25 Bearer secret ", seen.last())
    }

    @Test
    fun callsShareOneConnection() {
        val c = client()
        repeat(5) { c.hello() }
        c.cmd("toggle")
        try { c.cmd("fly") } catch (e: ApiException) {}  // an error answer, read out, keeps the connection too
        c.search("x")
        assertEquals(1, ports.size)
    }

    @Test
    fun parseStateWithoutTrack() {
        val s = parseState(JSONObject("""{"rev":1,"playing":false,"track":null,"queue":[]}"""))!!
        assertNull(s.track)
        assertTrue(s.queue.isEmpty())
    }

    @Test
    fun commandsCarryTokenAndValue() {
        client().cmd("toggle")
        client().cmd("seek", 5000L)
        client().cmd("queue_move", JSONObject().put("from", 2).put("to", 0))
        assertEquals("POST /api/remote/cmd Bearer secret {\"cmd\":\"toggle\"}", seen[0])
        assertEquals(5000L, JSONObject(seen[1].substringAfter("secret ")).getLong("value"))
        assertEquals(0, JSONObject(seen[2].substringAfter("secret ")).getJSONObject("value").getInt("to"))
    }

    @Test
    fun shuffleAndRepeat() {
        client().cmd("shuffle", true)
        client().cmd("repeat", "one")
        assertEquals("POST /api/remote/cmd Bearer secret {\"cmd\":\"shuffle\",\"value\":true}", seen[0])
        assertEquals("POST /api/remote/cmd Bearer secret {\"cmd\":\"repeat\",\"value\":\"one\"}", seen[1])
    }

    @Test
    fun unpair() {
        client().unpair()
        assertEquals("POST /api/unpair Bearer secret {}", seen.last())
        try {
            client("stale").unpair(); fail()
        } catch (e: ApiException) {
            assertTrue(e.needsPairing)
        }
    }

    @Test
    fun searchEncodesQuery() {
        assertEquals(listOf(Track(3, "Found", "A", "")), client().search("a&b c"))
        assertTrue(seen.last(), seen.last().startsWith("GET /api/remote/search?q=a%26b+c "))
    }

    @Test
    fun cover() {
        assertEquals("JPEG", String(client().cover(17)!!))
        assertNull(client().cover(99))
    }

    @Test
    fun unknownTokenNeedsPairing() {
        try {
            client("stale").state(); fail()
        } catch (e: ApiException) {
            assertTrue(e.needsPairing)
            assertEquals("pair again", e.message)
        }
    }

    @Test
    fun nothingLeavesOffTheHomeNetwork() {
        onHomeNetwork = { false }  // say the phone fell back to mobile data
        try {
            client().state(); fail()
        } catch (e: java.io.IOException) {
            assertFalse(e is ApiException)
        } finally {
            onHomeNetwork = { true }
        }
        assertTrue(seen.isEmpty())
    }
}
