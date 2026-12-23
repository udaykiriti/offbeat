package io.github.udaykiriti.offbeat.remote.player

import android.content.ContentUris
import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import io.github.udaykiriti.offbeat.remote.SyncIndex
import java.io.File

// rel: the path under the shared storage root, like "Music/Artist/Album/Song.flac".
data class Song(val id: Long, val uri: Uri, val title: String, val artist: String, val album: String,
                val durationMs: Long, val rel: String)

data class Playlist(val name: String, val songs: List<Song>)

// Songs and .m3u8 playlists under Music/, as MediaStore sees them. Reads only; never writes a file.
object Library {
    private val modern = Build.VERSION.SDK_INT >= 29
    private val root = Environment.getExternalStorageDirectory().path + "/"

    fun songs(ctx: Context): List<Song> {
        val a = MediaStore.Audio.Media.EXTERNAL_CONTENT_URI
        val where = if (modern) "${MediaStore.MediaColumns.RELATIVE_PATH} LIKE 'Music/%'" else "${MediaStore.MediaColumns.DATA} LIKE ?"
        val args = if (modern) null else arrayOf("${root}Music/%")
        val cols = arrayOf(MediaStore.Audio.Media._ID, MediaStore.Audio.Media.TITLE, MediaStore.Audio.Media.ARTIST,
            MediaStore.Audio.Media.ALBUM, MediaStore.Audio.Media.DURATION, *pathColumns())
        val out = ArrayList<Song>()
        ctx.contentResolver.query(a, cols, "${MediaStore.Audio.Media.IS_MUSIC} != 0 AND $where", args,
            "${MediaStore.Audio.Media.ARTIST}, ${MediaStore.Audio.Media.ALBUM}, ${MediaStore.Audio.Media.TRACK}, ${MediaStore.Audio.Media.TITLE}")
            ?.use { c ->
                while (c.moveToNext()) {
                    val id = c.getLong(0)
                    val rel = rel(c.getString(5), c.getString(6))
                    out += Song(id, ContentUris.withAppendedId(a, id), tidyTitle(c.getString(1) ?: "", rel.substringAfterLast('/')),
                        unknown(c.getString(2)), tidyFolder(unknown(c.getString(3)), rel), c.getLong(4), rel)
                }
            }
        return out
    }

    /** offbeat id -> the song among [songs] that Wi-Fi sync put there; null when it is not on this phone. Reads a file. */
    fun synced(ctx: Context, songs: List<Song>): (Long) -> Song? {
        val where = SyncIndex.read(SyncIndex.file(ctx))
        val byRow = songs.associateBy { it.id }
        val byPath = songs.associateBy { root + it.rel }
        return { id: Long -> where[id]?.let { at -> SyncIndex.rowOf(at)?.let(byRow::get) ?: byPath[at] } }
    }

    /** The other way: a song here -> its offbeat id; null for songs that did not come from offbeat. Reads a file. */
    fun offbeatIds(ctx: Context): (Song) -> Long? {
        val where = SyncIndex.read(SyncIndex.file(ctx))
        val byRow = where.entries.mapNotNull { (id, at) -> SyncIndex.rowOf(at)?.let { it to id } }.toMap()
        val byPath = where.entries.associate { (id, at) -> at to id }
        return { s: Song -> byRow[s.id] ?: byPath[root + s.rel] }
    }

    // The lists Wi-Fi sync saved, then .m3u8 files of other names (copied over USB, or older Android).
    fun playlists(ctx: Context, songs: List<Song>): List<Playlist> {
        val song = synced(ctx, songs)
        return mergeLists(SyncIndex.readLists(SyncIndex.listsFile(ctx)), song, m3u8s(ctx, songs).map { it.name to it.songs })
            .map { Playlist(it.first, it.second) }
    }

    private fun m3u8s(ctx: Context, songs: List<Song>): List<Playlist> {
        val files = MediaStore.Files.getContentUri("external")
        val byPath = songs.associateBy { "/" + it.rel }
        val out = ArrayList<Playlist>()
        ctx.contentResolver.query(files, arrayOf(MediaStore.MediaColumns._ID, *pathColumns()),
            "${MediaStore.MediaColumns.DISPLAY_NAME} LIKE '%.m3u8'", null,
            MediaStore.MediaColumns.DISPLAY_NAME)?.use { c ->
            while (c.moveToNext()) {
                val rel = rel(c.getString(1), c.getString(2))
                if (!rel.startsWith("Music/") || !rel.endsWith(".m3u8", true)) continue
                val text = runCatching {
                    ctx.contentResolver.openInputStream(ContentUris.withAppendedId(files, c.getLong(0)))!!
                        .use { it.readBytes().toString(Charsets.UTF_8) }
                }.getOrNull() ?: continue
                // shortcut: absolute paths written on another device do not match; only relative ones (as offbeat writes) do.
                val list = M3u.parse(text, File("/" + rel).parentFile!!).mapNotNull { byPath[it.path] }
                out += Playlist(File(rel).nameWithoutExtension, list)
            }
        }
        return out
    }

    private fun pathColumns() = if (modern) arrayOf(MediaStore.MediaColumns.RELATIVE_PATH, MediaStore.MediaColumns.DISPLAY_NAME)
        else arrayOf(MediaStore.MediaColumns.DATA, MediaStore.MediaColumns.DATA)

    private fun rel(a: String?, b: String?) = if (modern) (a ?: "") + (b ?: "") else (a ?: "").removePrefix(root)

    // Without an album tag MediaStore gives the folder's name.
    private fun tidyFolder(album: String, rel: String) =
        if (album == rel.substringBeforeLast('/', "").substringAfterLast('/')) album.replace('_', ' ').trim() else album

    private fun unknown(s: String?) = if (s == null || s == MediaStore.UNKNOWN_STRING) "" else s
}
