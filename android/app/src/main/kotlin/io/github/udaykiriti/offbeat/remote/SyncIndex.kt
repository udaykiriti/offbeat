package io.github.udaykiriti.offbeat.remote

import android.content.Context
import org.json.JSONObject
import java.io.File

/**
 * Where each song from offbeat is on this phone: offbeat id -> location, a content:// uri on Android 10
 * and later, a file path on 8 and 9. Kept in sync-index.json in app-private storage. Wi-Fi sync writes it;
 * the phone player reads it to tell offbeat what it played, by id.
 */
object SyncIndex {
    fun file(context: Context) = File(context.filesDir, "sync-index.json")

    /** offbeat id -> location. Empty when nothing was synced yet or the file is unreadable. */
    @Synchronized
    fun read(file: File): Map<Long, String> = try {
        val o = JSONObject(file.readText()).getJSONObject("songs")
        o.keys().asSequence().associate { it.toLong() to o.getString(it) }
    } catch (e: Exception) {
        emptyMap()
    }

    /** The offbeat id of the song at [location], or null when Wi-Fi sync did not put it there. */
    fun idOf(file: File, location: String): Long? = read(file).entries.firstOrNull { it.value == location }?.key

    /** Adds or moves entries; the rest stay. */
    @Synchronized
    fun put(file: File, entries: Map<Long, String>) {
        if (entries.isEmpty()) return
        val songs = JSONObject()
        for ((id, at) in read(file) + entries) songs.put(id.toString(), at)
        val tmp = File(file.path + ".tmp")
        tmp.writeText(JSONObject().put("songs", songs).toString())
        if (!tmp.renameTo(file)) throw java.io.IOException("could not write ${file.name}")
    }
}
