package io.github.udaykiriti.offbeat.remote

import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.File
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
class Client(@Volatile var baseUrl: String, var token: String? = null) {

    fun hello(): JSONObject = request("GET", "/api/hello")

    fun pair(code: String, device: String): JSONObject =
        request("POST", "/api/pair", JSONObject().put("code", code).put("device", device))

    /**
     * The player's state; null when it is still [since]. With [waitS] offbeat holds the answer until something changes
     * or that many seconds passed (long poll); an older offbeat answers at once.
     */
    fun state(since: Long? = null, waitS: Int = 0): State? =
        parseState(request("GET", "/api/remote/state" + (since?.let { "?since=$it" + if (waitS > 0) "&wait=$waitS" else "" } ?: ""),
            readMs = 10_000 + waitS * 1000))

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

    /** JPEG bytes, or null when the song has no cover. Through the app's HTTP cache, which asks with If-None-Match. */
    fun cover(id: Long, size: Int = 256): ByteArray? = try {
        fetch("GET", "/api/cover?id=$id&size=$size", null, 4 shl 20, cache = true)
    } catch (e: ApiException) {
        if (e.status == 404) null else throw e
    }

    /**
     * Feature 12, see docs/protocol.md "Sync". A big library's catalog is several MB (gzipped on the way when offbeat
     * can). With [cache] (a file of its own) the last one is kept with its ETag, and an unchanged catalog is not sent again.
     */
    fun syncCatalog(cache: File? = null): Catalog {
        val etag = cache?.let { File(it.path + ".etag") }
        val c = open("GET", "/api/sync/catalog")
        try {
            if (cache != null && etag != null && cache.isFile && etag.isFile) c.setRequestProperty("If-None-Match", etag.readText())
            val body = when (val status = c.responseCode) {
                304 -> cache!!.readBytes().also { runCatching { c.inputStream.close() } }
                200 -> c.inputStream.use { readAtMost(it, 64 shl 20) }
                else -> throw ApiException(status, "HTTP $status")
            }
            val catalog = parseCatalog(JSONObject(String(body, Charsets.UTF_8)))
            val tag = c.getHeaderField("ETag")
            if (cache != null && etag != null && c.responseCode == 200) {
                if (tag == null) etag.delete() else {
                    cache.writeBytes(body)
                    etag.writeText(tag)
                }
            }
            return catalog
        } catch (e: IOException) {
            c.disconnect()
            throw e
        }
    }

    /** (timed, text) of song [id]'s lyrics as offbeat's own lyrics view finds them; null when it has none. */
    fun lyrics(id: Long): Pair<Boolean, String>? {
        val c = open("GET", "/api/sync/lyrics?id=$id")
        try {
            val status = c.responseCode
            if (status == 404) {
                c.errorStream?.use { readAtMost(it, 4096) }  // read out, so that the connection is used again
                return null
            }
            if (status != 200) throw ApiException(status, "HTTP $status")
            return (c.getHeaderField("X-Lyrics") == "timed") to String(c.inputStream.use { readAtMost(it, 1 shl 20) }, Charsets.UTF_8)
        } catch (e: IOException) {
            c.disconnect()
            throw e
        }
    }

    /**
     * Song [id]'s colour strip (docs/protocol-sync.md) and its ETag; null when offbeat has none (404). When [seen] is the
     * ETag of the strip the phone has, an unchanged one comes back as no bytes with that tag (304).
     */
    fun strip(id: Long, seen: String? = null): Pair<ByteArray, String?>? {
        val c = open("GET", "/api/sync/strip?id=$id")
        try {
            if (seen != null) c.setRequestProperty("If-None-Match", seen)
            when (val status = c.responseCode) {
                304 -> return ByteArray(0) to seen
                404 -> { c.errorStream?.use { readAtMost(it, 4096) }; return null }
                200 -> return c.inputStream.use { readAtMost(it, 64 shl 10) } to c.getHeaderField("ETag")
                else -> throw ApiException(status, "HTTP $status")
            }
        } catch (e: IOException) {
            c.disconnect()
            throw e
        }
    }

    /** Handoff (docs/protocol-handoff.md): offbeat's queue by id, its place in it and in the song. */
    fun handoff(): Handoff = parseHandoff(request("GET", "/api/handoff"))

    /** Handoff the other way: [h] replaces offbeat's queue and plays from its place. */
    fun handoff(h: Handoff) {
        request("POST", "/api/handoff", handoffJson(h))
    }

    /** offbeat's liked songs, by offbeat id. */
    fun likes(): Set<Long> = request("GET", "/api/likes").optJSONArray("ids").ids().toSet()

    /**
     * Streams song [id] from byte [from] on. [read] gets true when offbeat resumed at [from] (206) and
     * false when it sends the whole file (200), for instance because the song changed since [etag];
     * and the whole song's "sha-256=:…:" when offbeat sends it (Repr-Digest), else null.
     */
    fun <T> songBytes(id: Long, from: Long, etag: String, read: (resumed: Boolean, digest: String?, InputStream) -> T): T {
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
            return c.inputStream.use { read(status == 206 && from > 0, c.getHeaderField("Repr-Digest"), it) }
        } finally {
            c.disconnect()  // offbeat closes after a song anyway
        }
    }

    private fun request(method: String, path: String, body: JSONObject? = null, limit: Int = 1 shl 20, readMs: Int = 10_000) =
        JSONObject(String(fetch(method, path, body?.toString(), limit, readMs = readMs), Charsets.UTF_8))

    private fun open(method: String, path: String): HttpURLConnection {
        if (!onHomeNetwork()) throw OffWifiException()
        val c = URL(baseUrl + path).openConnection() as HttpURLConnection
        c.requestMethod = method
        c.connectTimeout = 3000
        c.readTimeout = 10000
        c.instanceFollowRedirects = false // a redirect must not carry the token elsewhere
        c.useCaches = false
        token?.let { c.setRequestProperty("Authorization", "Bearer $it") }
        return c
    }

    // No disconnect() after a whole answer: the connection goes back to the pool and the next call skips the handshake.
    private fun fetch(method: String, path: String, body: String?, limit: Int, cache: Boolean = false, readMs: Int = 10_000): ByteArray {
        val c = open(method, path)
        c.useCaches = cache
        c.readTimeout = readMs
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
        } catch (e: IOException) {
            if (e !is ApiException) c.disconnect()
            throw e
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
