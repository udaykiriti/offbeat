package io.github.udaykiriti.offbeat.remote

import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

/** An HTTP error from offbeat, see docs/protocol.md. */
class ApiException(val status: Int, message: String) : IOException(message) {
    val needsPairing get() = status == 401
}

data class Track(val id: Long, val title: String, val artist: String, val album: String)

data class State(
    val rev: Long,
    val playing: Boolean,
    val positionMs: Long,
    val durationMs: Long,
    val volume: Double,
    val shuffle: Boolean,
    val repeat: String,
    val track: Track?,
    val queue: List<Track>,
)

private val addressPattern = Regex("""(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3}):(\d{1,5})""")

/**
 * "192.168.1.20:8765" -> "http://192.168.1.20:8765". Null unless it is an IPv4 address in
 * 10/8, 172.16/12 or 192.168/16 with a port: the token must never travel past the home network.
 * Names are refused too, so DNS cannot point the app somewhere else.
 */
fun baseUrlFor(address: String): String? {
    val m = addressPattern.matchEntire(address.trim()) ?: return null
    val o = m.groupValues.subList(1, 5).map { it.toInt() }
    val port = m.groupValues[5].toInt()
    if (o.any { it > 255 } || port !in 1..65535) return null
    val private = o[0] == 10 || (o[0] == 172 && o[1] in 16..31) || (o[0] == 192 && o[1] == 168)
    return if (private) "http://${o.joinToString(".")}:$port" else null
}

fun parseTrack(o: JSONObject) =
    Track(o.getLong("id"), o.optString("title"), o.optString("artist"), o.optString("album"))

private fun JSONArray?.tracks(): List<Track> =
    if (this == null) emptyList() else (0 until length()).map { parseTrack(getJSONObject(it)) }

/** Null when offbeat answered {"changed":false}. */
fun parseState(o: JSONObject): State? {
    if (!o.optBoolean("changed", true)) return null
    return State(
        rev = o.getLong("rev"),
        playing = o.optBoolean("playing"),
        positionMs = o.optLong("position_ms"),
        durationMs = o.optLong("duration_ms"),
        volume = o.optDouble("volume", 1.0),
        shuffle = o.optBoolean("shuffle"),
        repeat = o.optString("repeat", "off"),
        track = o.optJSONObject("track")?.let(::parseTrack),
        queue = o.optJSONArray("queue").tracks(),
    )
}

/**
 * Whether the phone is on Wi-Fi (or cable) right now; set by the app. A private address reached over mobile data
 * is the carrier's network, not home, so no request leaves then, token or not.
 */
@Volatile var onHomeNetwork: () -> Boolean = { true }

/** Blocking calls to offbeat's LAN server; run them off the main thread. */
class Client(private val baseUrl: String, var token: String? = null) {

    fun hello(): JSONObject = request("GET", "/api/hello")

    fun pair(code: String, device: String): JSONObject =
        request("POST", "/api/pair", JSONObject().put("code", code).put("device", device))

    fun state(since: Long? = null): State? =
        parseState(request("GET", "/api/remote/state" + (since?.let { "?since=$it" } ?: "")))

    fun cmd(cmd: String, value: Any? = null) {
        val body = JSONObject().put("cmd", cmd)
        if (value != null) body.put("value", value)
        request("POST", "/api/remote/cmd", body)
    }

    /** Removes this phone from offbeat's paired devices; its token stops working. */
    fun unpair() {
        request("POST", "/api/unpair", JSONObject())
    }

    fun search(q: String): List<Track> =
        request("GET", "/api/remote/search?q=" + URLEncoder.encode(q, "UTF-8"))
            .optJSONArray("results").tracks()

    /** JPEG bytes, or null when the song has no cover. */
    fun cover(id: Long, size: Int = 256): ByteArray? = try {
        fetch("GET", "/api/cover?id=$id&size=$size", null, 4 shl 20)
    } catch (e: ApiException) {
        if (e.status == 404) null else throw e
    }

    /** Feature 12, see docs/protocol.md "Sync". A big library's catalog is several MB. */
    fun syncCatalog(): Catalog = parseCatalog(request("GET", "/api/sync/catalog", limit = 64 shl 20))

    /** (timed, text) of song [id]'s lyrics as offbeat's own lyrics view finds them; null when it has none. */
    fun lyrics(id: Long): Pair<Boolean, String>? {
        val c = open("GET", "/api/sync/lyrics?id=$id")
        try {
            val status = c.responseCode
            if (status == 404) return null
            if (status != 200) throw ApiException(status, "HTTP $status")
            return (c.getHeaderField("X-Lyrics") == "timed") to String(c.inputStream.use { readAtMost(it, 1 shl 20) }, Charsets.UTF_8)
        } finally {
            c.disconnect()
        }
    }

    /** offbeat's liked songs, by offbeat id. */
    fun likes(): Set<Long> = request("GET", "/api/likes").optJSONArray("ids").ids().toSet()

    /**
     * Streams song [id] from byte [from] on. [read] gets true when offbeat resumed at [from] (206) and
     * false when it sends the whole file (200), for instance because the song changed since [etag].
     */
    fun <T> songBytes(id: Long, from: Long, etag: String, read: (resumed: Boolean, InputStream) -> T): T {
        val c = open("GET", "/api/sync/file?id=$id")
        try {
            c.readTimeout = 30000
            c.setRequestProperty("Accept-Encoding", "identity") // byte counts must match the file
            if (from > 0) {
                c.setRequestProperty("Range", "bytes=$from-")
                c.setRequestProperty("If-Range", "\"$etag\"")
            }
            val status = c.responseCode
            if (status != 200 && status != 206) throw ApiException(status, "HTTP $status")
            return c.inputStream.use { read(status == 206 && from > 0, it) }
        } finally {
            c.disconnect()
        }
    }

    private fun request(method: String, path: String, body: JSONObject? = null, limit: Int = 1 shl 20) =
        JSONObject(String(fetch(method, path, body?.toString(), limit), Charsets.UTF_8))

    private fun open(method: String, path: String): HttpURLConnection {
        if (!onHomeNetwork()) throw IOException("not on Wi-Fi")
        val c = URL(baseUrl + path).openConnection() as HttpURLConnection
        c.requestMethod = method
        c.connectTimeout = 3000
        c.readTimeout = 10000
        c.instanceFollowRedirects = false // a redirect must not carry the token elsewhere
        c.useCaches = false
        token?.let { c.setRequestProperty("Authorization", "Bearer $it") }
        return c
    }

    private fun fetch(method: String, path: String, body: String?, limit: Int): ByteArray {
        val c = open(method, path)
        try {
            if (body != null) {
                val bytes = body.toByteArray(Charsets.UTF_8)
                c.doOutput = true
                c.setRequestProperty("Content-Type", "application/json")
                c.setFixedLengthStreamingMode(bytes.size)
                c.outputStream.use { it.write(bytes) }
            }
            val status = c.responseCode
            if (status != 200) {
                val text = c.errorStream?.use {
                    runCatching { JSONObject(String(readAtMost(it, 4096), Charsets.UTF_8)).optString("error") }.getOrNull()
                }
                throw ApiException(status, if (text.isNullOrEmpty()) "HTTP $status" else text)
            }
            return c.inputStream.use { readAtMost(it, limit) }
        } finally {
            c.disconnect()
        }
    }
}

internal fun readAtMost(input: InputStream, limit: Int): ByteArray {
    val out = ByteArrayOutputStream()
    val buf = ByteArray(8192)
    while (true) {
        val n = input.read(buf)
        if (n < 0) return out.toByteArray()
        if (out.size() + n > limit) throw IOException("answer too big")
        out.write(buf, 0, n)
    }
}
