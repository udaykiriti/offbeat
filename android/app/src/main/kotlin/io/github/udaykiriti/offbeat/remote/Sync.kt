package io.github.udaykiriti.offbeat.remote

import io.github.udaykiriti.offbeat.remote.player.writeWhole
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.security.MessageDigest
import java.util.Base64
import java.util.concurrent.CancellationException
import kotlin.random.Random

// Feature 12, Wi-Fi sync: the parts that need no Android, so JVM tests reach them.
// The layout under Music/ is the one USB sync (src/app/phone.cpp) writes, byte for byte.

/** [path] is relative to Music/, already made safe by offbeat. */
data class SyncSong(
    val id: Long, val path: String, val size: Long, val mtime: Long, val duration: Long,
    val title: String, val artist: String, val album: String,
    /** offbeat's measure of the song (EBU R128 integrated loudness, highest sample); null before offbeat analysed it. */
    val lufs: Double? = null, val peak: Double? = null,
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
        if (path.startsWith("/") || '\\' in path || path.any { it.code < 32 } || parts.any { it.isEmpty() || it == "." || it == ".." })
            throw IOException("bad song path from offbeat: $path")
        val id = s.getLong("id")
        songs[id] = SyncSong(id, path, s.getLong("size"), s.optLong("mtime"), s.optLong("duration"),
            s.optString("title"), s.optString("artist"), s.optString("album"),
            s.optDouble("lufs").takeIf { it.isFinite() }, s.optDouble("peak").takeIf { it.isFinite() })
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
    /** What was written so far, to check it with the rest. */
    fun read(): InputStream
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
    override fun read(): InputStream = part.inputStream()
    override fun open(append: Boolean): OutputStream {
        target.parentFile?.mkdirs()
        return FileOutputStream(part, append)
    }
    override fun publish() {
        FileOutputStream(part, true).use { it.fd.sync() }  // on the storage before the rename, so a power cut cannot leave it empty
        if (!part.renameTo(target)) throw IOException("could not rename ${part.name}")
    }
    override fun discard() { part.delete() }
}

/** Full jitter: a random wait up to 1 s, 2 s, 4 s... at most 30 s, so phones that lost offbeat together don't come back together. */
fun backoffMs(attempt: Int, random: Random = Random.Default): Long = random.nextLong(minOf(30_000L, 1000L shl minOf(attempt, 5)) + 1)

/** "sha-256=:<base64>:", as offbeat's Repr-Digest header writes it. */
fun sha256Field(digest: ByteArray) = "sha-256=:" + Base64.getEncoder().encodeToString(digest) + ":"

/**
 * Downloads [song] into [sink], resuming with Range after a broken connection, up to [tries] times with [backoff] in
 * between. Publishes only the whole song: its size, and its SHA-256 when offbeat sends one (Repr-Digest).
 * A part left by an earlier run is resumed when it was for this version of the song ([partEtag]), else written anew.
 * On cancel, off Wi-Fi or a connection that keeps breaking the part stays, to go on from next time; a song offbeat
 * no longer has (404) loses it. Wrong bytes are never published: the song starts over.
 */
fun download(client: Client, song: SyncSong, sink: Sink, cancelled: () -> Boolean,
             progress: (Long) -> Unit = {}, tries: Int = 5, partEtag: String? = song.etag, backoff: (Int) -> Long = ::backoffMs) {
    var have = sink.written.takeIf { it < song.size && partEtag == song.etag } ?: 0L
    var last: Exception? = null
    for (attempt in 1..tries) {
        if (attempt > 1) Thread.sleep(backoff(attempt - 1))
        if (cancelled()) throw CancellationException()
        try {
            var digest: String? = null
            val sha = MessageDigest.getInstance("SHA-256")
            client.songBytes(song.id, have, song.etag) { resumed, d, input ->
                digest = d
                if (!resumed) have = 0
                val buf = ByteArray(64 shl 10)
                if (have > 0) sink.read().use { old ->  // the part from before counts for the hash too
                    var left = have
                    while (left > 0) {
                        val n = old.read(buf, 0, minOf(left, buf.size.toLong()).toInt())
                        if (n < 0) throw IOException("the part on the phone is shorter than it was")
                        sha.update(buf, 0, n)
                        left -= n
                    }
                }
                sink.open(append = have > 0).use { out ->
                    while (true) {
                        if (cancelled()) throw CancellationException()
                        val n = input.read(buf)
                        if (n < 0) break
                        if (have + n > song.size) throw IOException("more bytes than the song has")
                        out.write(buf, 0, n)
                        sha.update(buf, 0, n)
                        have += n
                        progress(have)
                    }
                }
            }
            if (have == song.size) {
                if (digest == null || digest == sha256Field(sha.digest())) return sink.publish()
                have = 0  // whole but wrong: written anew on the next try
                last = IOException("song ${song.id} arrived damaged")
            } else last = IOException("connection dropped after $have of ${song.size} bytes")
        } catch (e: OffWifiException) {
            throw e  // the part stays for next time
        } catch (e: IOException) {
            if (e is ApiException && e.status == 404) sink.discard()  // gone from offbeat since the catalog
            if (e is ApiException && e.status != 416 && e.status < 500) throw e // 401, 404: trying again won't help
            if (have >= song.size || (e as? ApiException)?.status == 416) have = 0
            last = e
        }
    }
    throw last ?: IOException("download failed")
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
        if (!keep.writeWhole(got.second)) throw IOException("could not write ${keep.name}")
        found++
    }
    return found
}

/** A strip's colours as ARGB, one a slice from the song's start to its end; null unless whole RGB triples. */
fun stripColors(rgb: ByteArray): IntArray? {
    if (rgb.isEmpty() || rgb.size % 3 != 0) return null
    return IntArray(rgb.size / 3) { i ->
        (0xFF shl 24) or ((rgb[3 * i].toInt() and 0xFF) shl 16) or ((rgb[3 * i + 1].toInt() and 0xFF) shl 8) or (rgb[3 * i + 2].toInt() and 0xFF)
    }
}

/** Song [id]'s colour strip in [dir], as Wi-Fi sync keeps them: <id>.rgb, its ETag in <id>.etag. */
fun stripFile(dir: File, id: Long) = File(dir, "$id.rgb")

/**
 * Fetches the colour strips of [ids] into [dir] (app-private), asking with the ETag of the one there, so an unchanged
 * strip is not sent again; a song offbeat has none for loses its old one. Stops quietly when [cancelled].
 * Returns how many songs have a strip.
 */
fun fetchStrips(client: Client, ids: Collection<Long>, dir: File, cancelled: () -> Boolean): Int {
    dir.mkdirs()
    var found = 0
    for (id in ids) {
        if (cancelled()) break
        val rgb = stripFile(dir, id)
        val tag = File(dir, "$id.etag")
        val got = client.strip(id, tag.takeIf { rgb.isFile && it.isFile }?.readText())
        if (got == null || (got.first.isNotEmpty() && stripColors(got.first) == null)) { rgb.delete(); tag.delete(); continue }
        if (got.first.isNotEmpty()) {
            if (!rgb.writeWhole(got.first)) throw IOException("could not write ${rgb.name}")
            if (got.second == null) tag.delete() else tag.writeText(got.second!!)
        }
        found++
    }
    return found
}
