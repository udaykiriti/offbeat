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

    /** The MediaStore row of a content:// location; null for a file path (Android 8 and 9). */
    fun rowOf(location: String): Long? =
        if (location.startsWith("content://")) location.substringAfterLast('/').toLongOrNull() else null

    /** The playlists Wi-Fi sync wrote: name (the .m3u8 file name without ".m3u8") -> offbeat ids, in order. */
    fun listsFile(context: Context) = File(context.filesDir, "synced-lists.json")

    @Synchronized
    fun readLists(file: File): Map<String, List<Long>> = try {
        val o = JSONObject(file.readText())
        o.keys().asSequence().associateWith { o.getJSONArray(it).ids() }
    } catch (e: Exception) {
        emptyMap()
    }

    /** Adds or replaces lists by name; the rest stay. */
    @Synchronized
    fun putLists(file: File, lists: Map<String, List<Long>>) {
        if (lists.isEmpty()) return
        val o = JSONObject()
        for ((name, ids) in readLists(file) + lists) o.put(name, org.json.JSONArray(ids))
        val tmp = File(file.path + ".tmp")
        tmp.writeText(o.toString())
        if (!tmp.renameTo(file)) throw java.io.IOException("could not write ${file.name}")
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
