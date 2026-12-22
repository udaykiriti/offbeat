package io.github.udaykiriti.offbeat.remote

import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.OutputStream
import java.util.concurrent.CancellationException

// Feature 12, Wi-Fi sync: the parts that need no Android, so JVM tests reach them.
// The layout under Music/ is the one USB sync (src/app/phone.cpp) writes, byte for byte.

/** [path] is relative to Music/, already made safe by offbeat. */
data class SyncSong(
    val id: Long, val path: String, val size: Long, val mtime: Long, val duration: Long,
    val title: String, val artist: String, val album: String,
) {
    val etag get() = "$size-$mtime"
    val folder get() = path.substringBeforeLast('/', "")
    val fileName get() = path.substringAfterLast('/')
}

data class SyncList(val name: String, val ids: List<Long>)

/** [lists] starts with "Liked songs", then offbeat's playlists. */
data class Catalog(val lists: List<SyncList>, val songs: Map<Long, SyncSong>)

const val LIKED = "Liked songs"

internal fun JSONArray?.ids() = if (this == null) emptyList() else (0 until length()).map { getLong(it) }

fun parseCatalog(o: JSONObject): Catalog {
    val songs = mutableMapOf<Long, SyncSong>()
    val a = o.optJSONArray("songs") ?: JSONArray()
    for (i in 0 until a.length()) {
        val s = a.getJSONObject(i)
        val path = s.getString("path")
        // offbeat makes paths safe; still never let one climb out of Music/ or be absolute.
        val parts = path.split('/')
        if (path.startsWith("/") || '\\' in path || parts.any { it.isEmpty() || it == "." || it == ".." })
            throw IOException("bad song path from offbeat: $path")
        val id = s.getLong("id")
        songs[id] = SyncSong(id, path, s.getLong("size"), s.optLong("mtime"), s.optLong("duration"),
            s.optString("title"), s.optString("artist"), s.optString("album"))
    }
    val lists = mutableListOf(SyncList(LIKED, o.optJSONArray("liked").ids()))
    val p = o.optJSONArray("playlists") ?: JSONArray()
    for (i in 0 until p.length()) p.getJSONObject(i).let { lists += SyncList(it.getString("name"), it.optJSONArray("ids").ids()) }
    return Catalog(lists, songs)
}

/** offbeat's safe_name: names FAT and MTP accept, at most 240 bytes of UTF-8 with the extension kept. */
fun safeName(name: String): String {
    var b = name.map { if (it.code < 32 || it in ":?*\"<>|\\/") '_' else it }.joinToString("").toByteArray(Charsets.UTF_8)
    // File systems take 255 bytes a name; this leaves room for ".part" and " (2)".
    if (b.size > 240) {
        val dot = b.lastIndexOf('.'.code.toByte())
        val ext = if (dot >= 0 && b.size - dot <= 16) b.copyOfRange(dot, b.size) else ByteArray(0)
        var cut = 240 - ext.size
        while (cut > 0 && (b[cut].toInt() and 0xC0) == 0x80) cut--  // not inside a UTF-8 character
        b = b.copyOfRange(0, cut) + ext
    }
    return String(b, Charsets.UTF_8).trimEnd('.', ' ').ifEmpty { "_" }
}

/** Every playlist file offbeat writes starts so; only such a file may be replaced on the next run. */
const val PLAYLIST_MARK = "#EXTM3U\n# offbeat\n"

/** One playlist file as USB sync writes it: the mark, #EXTINF lines, paths relative to Music/, UTF-8. */
fun m3u8(songs: List<SyncSong>): String = buildString {
    append(PLAYLIST_MARK)
    for (s in songs) {
        val about = ((if (s.artist.isEmpty()) "" else s.artist + " - ") + s.title).replace('\n', ' ').replace('\r', ' ')
        append("#EXTINF:").append(s.duration).append(',').append(about).append('\n').append(s.path).append('\n')
    }
}

/** [fetch] each song once, in list order; [lists] are (file name in Music/, text); [ids]: file name -> the list's songs. */
data class SyncPlan(val fetch: List<SyncSong>, val skipped: Int, val lists: List<Pair<String, String>>, val ids: Map<String, List<Long>>)

/** [isThere] says a song is already on the phone with the same size. */
fun planSync(catalog: Catalog, chosen: Collection<String>, isThere: (SyncSong) -> Boolean): SyncPlan {
    val seen = mutableSetOf<Long>()
    val fetch = mutableListOf<SyncSong>()
    var skipped = 0
    val taken = mutableSetOf<String>()
    val lists = mutableListOf<Pair<String, String>>()
    val ids = mutableMapOf<String, List<Long>>()
    for (l in catalog.lists.filter { it.name in chosen }) {
        val songs = l.ids.mapNotNull { catalog.songs[it] }
        for (s in songs) if (seen.add(s.id)) if (isThere(s)) skipped++ else fetch += s
        // free_name in phone.cpp: "name (2).m3u8" when the name is taken, compared without case.
        val base = safeName(l.name)
        var name = "$base.m3u8"
        var n = 2
        while (!taken.add(name.lowercase())) name = "$base (${n++}).m3u8"
        lists += name to m3u8(songs)
        ids[name] = songs.map { it.id }
    }
    return SyncPlan(fetch, skipped, lists, ids)
}

/** Where one song goes while it downloads: a pending MediaStore item or a .part file. */
interface Sink {
    /** Bytes already there from an earlier try, to resume after. */
    val written: Long
    fun open(append: Boolean): OutputStream
    /** Makes the whole file visible under its real name. */
    fun publish()
    /** Removes whatever was written. */
    fun discard()
}

/** Android 8 and 9: Music/<path>.part, renamed when whole. Also what the tests use. */
class FileSink(private val target: File) : Sink {
    private val part = File(target.path + ".part")
    override val written get() = part.length()
    override fun open(append: Boolean): OutputStream {
        target.parentFile?.mkdirs()
        return FileOutputStream(part, append)
    }
    override fun publish() {
        if (!part.renameTo(target)) throw IOException("could not rename ${part.name}")
    }
    override fun discard() { part.delete() }
}

/**
 * Downloads [song] into [sink], resuming with Range after a broken connection, up to [tries] times.
 * Publishes only when the byte count is the song's size; otherwise, and on cancel, discards it.
 */
fun download(client: Client, song: SyncSong, sink: Sink, cancelled: () -> Boolean,
             progress: (Long) -> Unit = {}, tries: Int = 3, pauseMs: Long = 2000) {
    var have = sink.written.takeIf { it < song.size } ?: 0L
    var last: Exception? = null
    var done = false
    try {
        for (attempt in 1..tries) {
            if (attempt > 1) Thread.sleep(pauseMs)
            if (cancelled()) throw CancellationException()
            try {
                client.songBytes(song.id, have, song.etag) { resumed, input ->
                    if (!resumed) have = 0
                    sink.open(append = have > 0).use { out ->
                        val buf = ByteArray(64 shl 10)
                        while (true) {
                            if (cancelled()) throw CancellationException()
                            val n = input.read(buf)
                            if (n < 0) break
                            if (have + n > song.size) throw IOException("more bytes than the song has")
                            out.write(buf, 0, n)
                            have += n
                            progress(have)
                        }
                    }
                }
                if (have == song.size) {
                    sink.publish()
                    done = true
                    return
                }
                last = IOException("connection dropped after $have of ${song.size} bytes")
            } catch (e: IOException) {
                if (e is ApiException && e.status != 416 && e.status < 500) throw e // 401, 404: trying again won't help
                if (have >= song.size || (e as? ApiException)?.status == 416) have = 0
                last = e
            }
        }
        throw last ?: IOException("download failed")
    } finally {
        if (!done) sink.discard()
    }
}

/** Song [id]'s lyrics in [dir]: <id>.lrc when timed, <id>.txt when plain; null when there are none. */
fun lyricsFile(dir: File, id: Long): File? = listOf("lrc", "txt").map { File(dir, "$id.$it") }.firstOrNull { it.isFile }

/**
 * Fetches the lyrics of [ids] into [dir] (app-private), replacing what was there; a song offbeat has none for
 * loses its old file. Stops quietly when [cancelled]. Returns how many songs have lyrics.
 */
fun fetchLyrics(client: Client, ids: Collection<Long>, dir: File, cancelled: () -> Boolean): Int {
    dir.mkdirs()
    var found = 0
    for (id in ids) {
        if (cancelled()) break
        val got = client.lyrics(id)
        val keep = got?.let { File(dir, "$id." + if (it.first) "lrc" else "txt") }
        for (ext in listOf("lrc", "txt")) File(dir, "$id.$ext").takeIf { it != keep }?.delete()
        if (got == null || keep == null) continue
        val tmp = File(dir, "$id.tmp")
        tmp.writeText(got.second, Charsets.UTF_8)
        if (!tmp.renameTo(keep)) throw IOException("could not write ${keep.name}")
        found++
    }
    return found
}
