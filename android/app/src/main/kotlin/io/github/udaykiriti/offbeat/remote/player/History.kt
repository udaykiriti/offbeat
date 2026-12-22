package io.github.udaykiriti.offbeat.remote.player

import java.net.HttpURLConnection
import java.net.URL
import java.util.UUID

// One play or like change, in the shape of POST /api/history (docs/protocol.md).
data class PlayEvent(
    val eventId: String = UUID.randomUUID().toString(),
    val id: Long?, val title: String, val artist: String, val album: String, val durationMs: Long,
    val playedAt: Long, val msPlayed: Long, val end: String, val chosen: Boolean, val likedChange: String?,
) {
    fun json(): String = "{\"event_id\":${q(eventId)},\"id\":${id ?: "null"},\"title\":${q(title)},\"artist\":${q(artist)}," +
        "\"album\":${q(album)},\"duration_ms\":$durationMs,\"played_at\":$playedAt,\"ms_played\":$msPlayed," +
        "\"end\":${q(end)},\"chosen\":$chosen,\"liked_change\":${likedChange?.let(::q) ?: "null"}}"

    companion object {
        // Hand-written so it runs in JVM tests, where android.jar's org.json is only a stub.
        fun q(s: String): String = buildString {
            append('"')
            for (c in s) when {
                c == '"' -> append("\\\"")
                c == '\\' -> append("\\\\")
                c < ' ' -> append("\\u%04x".format(c.code))
                else -> append(c)
            }
            append('"')
        }
    }
}

interface HistoryStore {
    fun oldest(n: Int): List<PlayEvent>
    fun remove(eventIds: Set<String>)
}

// Sends the store to offbeat in batches; an entry leaves the store only after offbeat answered 200.
class HistorySender(private val baseUrl: String, private val token: String, private val store: HistoryStore) {
    companion object { const val BATCH = 500; const val MAX_BYTES = 256 shl 10 }

    // True when everything went; false at the first failure, leaving the rest for the next try.
    fun sendAll(): Boolean {
        while (true) {
            val oldest = store.oldest(BATCH)
            if (oldest.isEmpty()) return true
            // offbeat takes at most 256 KiB a request: long tags make 500 entries bigger than that.
            var bytes = "{\"sent_at\":1766400000000,\"entries\":[]}".length
            val batch = oldest.takeWhile { bytes += it.json().toByteArray().size + 1; bytes <= MAX_BYTES }
            // An entry no request can carry would hold back every later one; it could never be taken.
            if (batch.isEmpty()) { store.remove(setOf(oldest[0].eventId)); continue }
            if (!post(batch)) return false
            store.remove(batch.map { it.eventId }.toSet())
        }
    }

    private fun post(batch: List<PlayEvent>): Boolean = try {
        if (!io.github.udaykiriti.offbeat.remote.onHomeNetwork()) throw io.github.udaykiriti.offbeat.remote.OffWifiException()
        val c = URL("$baseUrl/api/history").openConnection() as HttpURLConnection
        c.connectTimeout = 5000; c.readTimeout = 15000
        c.instanceFollowRedirects = false  // a redirect must not carry the token, or the entries, elsewhere
        c.requestMethod = "POST"; c.doOutput = true
        c.setRequestProperty("Authorization", "Bearer $token")
        c.setRequestProperty("Content-Type", "application/json")
        // sent_at: offbeat moves the plays by the difference when this phone's clock is off by minutes.
        c.outputStream.use { it.write(batch.joinToString(",", "{\"sent_at\":${System.currentTimeMillis()},\"entries\":[", "]}") { e -> e.json() }.toByteArray()) }
        val ok = c.responseCode == 200
        (if (ok) c.inputStream else c.errorStream)?.close()
        c.disconnect()
        ok
    } catch (_: java.io.IOException) { false }
}
