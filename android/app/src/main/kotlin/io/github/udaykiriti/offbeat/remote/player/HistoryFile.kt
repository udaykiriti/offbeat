package io.github.udaykiriti.offbeat.remote.player

import android.content.Context
import org.json.JSONObject
import java.io.File

// Plays and like changes waiting for offbeat: one JSON object a line, in the app's private files.
class HistoryFile(ctx: Context) : HistoryStore {
    private val file = File(ctx.filesDir, "history.jsonl")

    fun add(e: PlayEvent) = synchronized(lock) { file.appendText(e.json() + "\n") }

    override fun oldest(n: Int): List<PlayEvent> = synchronized(lock) {
        if (!file.exists()) return emptyList()
        file.useLines { lines -> lines.filter { it.isNotBlank() }.take(n).mapNotNull { parse(it) }.toList() }
    }

    override fun remove(eventIds: Set<String>) = synchronized(lock) {
        val keep = file.readLines().filter { it.isNotBlank() && parse(it)?.eventId !in eventIds }
        val tmp = File(file.path + ".tmp")
        tmp.writeText(keep.joinToString("") { it + "\n" })
        check(tmp.renameTo(file)) // atomic, so a crash never loses entries offbeat has not taken
    }

    private fun parse(line: String) = runCatching {
        val o = JSONObject(line)
        PlayEvent(o.getString("event_id"), if (o.isNull("id")) null else o.getLong("id"), o.getString("title"),
            o.getString("artist"), o.getString("album"), o.getLong("duration_ms"), o.getLong("played_at"),
            o.getLong("ms_played"), o.getString("end"), o.getBoolean("chosen"),
            if (o.isNull("liked_change")) null else o.getString("liked_change"))
    }.getOrNull()

    companion object { private val lock = Any() }
}
