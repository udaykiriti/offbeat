package io.github.udaykiriti.offbeat.remote

import android.annotation.TargetApi
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.ContentResolver
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.MediaScannerConnection
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.StatFs
import android.provider.MediaStore
import android.webkit.MimeTypeMap
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.util.concurrent.CancellationException

/** Feature 12: copies the chosen lists from offbeat into Music/, in the foreground, over Wi-Fi only. */
class SyncService : Service() {
    companion object {
        const val LISTS = "lists"
        const val CANCEL = "cancel"
        private const val CHANNEL = "sync"
        private const val ID = 12

        /** What the Sync tab shows; changed on the main thread only. */
        var running = false
            private set
        var line = ""
            private set
        /** 0 to 1 while songs are copied, null while it cannot tell. */
        var progress: Float? = null
            private set
        var onChange: (() -> Unit)? = null

        fun onWifi(context: Context): Boolean {
            val cm = context.getSystemService(ConnectivityManager::class.java)
            val caps = cm.getNetworkCapabilities(cm.activeNetwork) ?: return false
            return caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
        }
    }

    private val main = Handler(Looper.getMainLooper())
    @Volatile private var cancel = false
    private var worker: Thread? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        val app = applicationContext
        onHomeNetwork = { onWifi(app) }  // also when the app's screen never ran in this process
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == CANCEL) {
            if (worker == null) stopSelf() else {
                cancel = true
                show(getString(R.string.sync_stopping))
            }
            return START_NOT_STICKY
        }
        getSystemService(NotificationManager::class.java)
            .createNotificationChannel(NotificationChannel(CHANNEL, getString(R.string.channel_sync), NotificationManager.IMPORTANCE_LOW))
        val n = notification(getString(R.string.sync_getting_ready), 0, 0)
        if (Build.VERSION.SDK_INT >= 29) startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        else startForeground(ID, n)
        if (worker != null) return START_NOT_STICKY
        val chosen = intent?.getStringArrayExtra(LISTS)?.toSet().orEmpty()
        cancel = false
        running = true
        worker = Thread {
            val end = try {
                sync(chosen)
            } catch (e: CancellationException) {
                getString(R.string.sync_cancelled)
            } catch (e: Exception) {
                val p = problemOf(e)
                // A write that failed on the phone is not offbeat's fault; say so in its own words.
                if (p == NetProblem.OTHER && e is IOException) getString(R.string.sync_stopped_phone)
                else getString(R.string.sync_stopped, getString(p.words()))
            }
            main.post { finish(end) }
        }.apply { start() }
        return START_NOT_STICKY
    }

    // Android 15 and later stop dataSync services after 6 hours a day, and crash the app unless it stops within
    // seconds; the worker may sit in a read for 30 s, so the service stops now and the worker winds down on its own.
    override fun onTimeout(startId: Int, fgsType: Int) {
        cancel = true
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    private fun sync(chosen: Set<String>): String {
        val prefs = applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
        val url = baseUrlFor(prefs.getString("address", "") ?: "") // home network addresses only
        val token = prefs.getString("token", null)
        if (url == null || token == null) return getString(R.string.sync_pair_first)
        if (!onWifi(this)) return getString(R.string.sync_wifi_only_nothing)
        val client = Client(url, token)
        show(getString(R.string.sync_reading))
        val kept = File(cacheDir, "catalog.json")  // with its ETag: an unchanged catalog is not sent again
        val catalog = try {
            client.syncCatalog(kept)
        } catch (e: IOException) {
            // No answer: maybe the computer got a new address (DHCP); look for it once.
            if (problemOf(e) != NetProblem.NO_ANSWER && problemOf(e) != NetProblem.SLOW) throw e
            client.baseUrl = rediscover(this) ?: throw e
            client.syncCatalog(kept)
        }
        val store: Music = if (Build.VERSION.SDK_INT >= 29) MediaMusic(contentResolver)
        else FileMusic(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_MUSIC))
        val index = SyncIndex.file(this)
        val found = mutableMapOf<Long, String>()
        val plan = planSync(catalog, chosen) { s ->
            val (at, size) = store.find(s) ?: return@planSync false
            if (size == s.size) found[s.id] = at
            size == s.size
        }
        SyncIndex.put(index, found)
        // For Settings → Even volume; from an older offbeat, or before it analysed a song, there is none.
        SyncIndex.putLoudness(SyncIndex.loudnessFile(this), catalog.songs.values
            .mapNotNull { s -> s.lufs?.let { l -> s.peak?.let { s.id to (l to it) } } }.toMap())

        val need = plan.fetch.sumOf { it.size }
        val free = StatFs(Environment.getExternalStorageDirectory().path).availableBytes
        if (need > free) return getString(R.string.sync_no_space, android.text.format.Formatter.formatShortFileSize(this, need),
            android.text.format.Formatter.formatShortFileSize(this, free))

        var copied = 0
        var leftAlone = 0
        var gone = 0
        val scan = mutableListOf<String>()
        for ((i, song) in plan.fetch.withIndex()) {
            if (cancel) throw CancellationException()
            if (!onWifi(this)) throw OffWifiException()
            val title = if (song.artist.isEmpty()) song.title else getString(R.string.song_by, song.title, song.artist)
            val target = store.sink(song)
            if (target == null) {
                leftAlone++
                continue
            }
            val (sink, at) = target
            var shown = 0L
            // A part from a run that stopped is resumed only for the same version of the song.
            val part = "part:$at"
            val partEtag = prefs.getString(part, null)
            prefs.edit().putString(part, song.etag).apply()
            try {
                download(client, song, sink, { cancel || !onWifi(this) }, { have ->
                    // Android drops notifications sent too often.
                    if (have - shown > 2 shl 20 || have == song.size) {
                        shown = have
                        show(getString(R.string.sync_copying, i + 1, plan.fetch.size, title), plan.fetch.size * 100, i * 100 + (have * 100 / song.size.coerceAtLeast(1)).toInt())
                    }
                }, partEtag = partEtag ?: song.etag.takeIf { sink.written == 0L })
            } catch (e: ApiException) {
                if (e.status != 404) throw e
                prefs.edit().remove(part).apply()
                gone++  // deleted on the computer since the catalog: the others still come
                continue
            } catch (e: CancellationException) {
                if (!onWifi(this)) throw OffWifiException()  // left home: stop, and say why
                throw e
            }
            prefs.edit().remove(part).apply()
            SyncIndex.put(index, mapOf(song.id to at))
            scan += at
            copied++
        }

        show(getString(R.string.sync_writing_lists))
        val owned = prefs.getStringSet("synced_lists", emptySet())!!.associate { it.substringBefore('\t') to it.substringAfter('\t') }
        val mine = owned.toMutableMap()
        var listsLeft = 0
        val written = mutableMapOf<String, List<Long>>()
        for ((name, text) in plan.lists) {
            val at = store.writeList(name, text, owned[name])
            if (at == null) listsLeft++ else { mine[name] = at; scan += at; written[name.removeSuffix(".m3u8")] = plan.ids.getValue(name) }
        }
        prefs.edit().putStringSet("synced_lists", mine.map { "${it.key}\t${it.value}" }.toSet()).apply()
        // Android 13 and later may hide .m3u8 files from the player; it reads the lists from here as well.
        SyncIndex.putLists(SyncIndex.listsFile(this), written)

        // Android 11 and later do not let the app read .lrc files next to songs, so lyrics go to app-private storage.
        val ids = catalog.lists.filter { it.name in chosen }.flatMap { it.ids }.filter { it in catalog.songs }.distinct()
        val lyrics = if (!Settings.read(PrefsStore(prefs)).syncLyrics) "" else try {  // Settings → Sync lyrics
            show(getString(R.string.sync_lyrics))
            val n = fetchLyrics(client, ids, File(filesDir, "lyrics")) { cancel }
            resources.getQuantityString(R.plurals.sync_with_lyrics, n, n)
        } catch (e: IOException) {
            getString(R.string.sync_lyrics_stopped, getString(problemOf(e).words()))
        }
        // The seek bar's colours, from an offbeat that makes them; small, so for every song, quietly.
        try {
            val features = client.hello().optJSONArray("features")
            if (features != null && (0 until features.length()).any { features.optString(it) == "strip" }) fetchStrips(client, ids, File(filesDir, "strips")) { cancel }
        } catch (e: IOException) {  // only colours: the bar stays plain
        }
        if (Build.VERSION.SDK_INT < 29 && scan.isNotEmpty()) MediaScannerConnection.scanFile(this, scan.toTypedArray(), null, null)

        io.github.udaykiriti.offbeat.remote.player.HistoryUpload.sendSoon(this)  // on Wi-Fi and paired just now, so a good moment to hand over plays
        val r = resources
        return listOfNotNull(
            r.getQuantityString(R.plurals.sync_done, copied, copied, plan.skipped),
            if (leftAlone > 0) r.getQuantityString(R.plurals.sync_left_alone, leftAlone, leftAlone) else null,
            if (gone > 0) r.getQuantityString(R.plurals.sync_gone, gone, gone) else null,
            if (listsLeft > 0) r.getQuantityString(R.plurals.sync_lists_left_alone, listsLeft, listsLeft) else null,
            lyrics.ifEmpty { null },
        ).joinToString(" ")
    }

    private fun show(text: String, max: Int = 0, value: Int = 0) {
        getSystemService(NotificationManager::class.java).notify(ID, notification(text, max, value))
        main.post { line = text; progress = if (max > 0) value.toFloat() / max else null; onChange?.invoke() }
    }

    private fun finish(text: String) {
        worker = null
        running = false
        line = text
        progress = null
        onChange?.invoke()
        stopForeground(STOP_FOREGROUND_REMOVE)
        getSystemService(NotificationManager::class.java).notify(ID + 1, base(text).setAutoCancel(true).build())
        stopSelf()
    }

    private fun base(text: String) = Notification.Builder(this, CHANNEL)
        .setSmallIcon(android.R.drawable.stat_sys_download_done)
        .setContentTitle(getString(R.string.sync_notification_title))
        .setContentText(text)
        .setContentIntent(PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE))

    private fun notification(text: String, max: Int, value: Int): Notification = base(text)
        .setSmallIcon(android.R.drawable.stat_sys_download)
        .setOngoing(true)
        .setOnlyAlertOnce(true)
        .setProgress(max, value, max == 0)
        .addAction(Notification.Action.Builder(null, getString(R.string.cancel),
            PendingIntent.getService(this, 1, Intent(this, SyncService::class.java).setAction(CANCEL), PendingIntent.FLAG_IMMUTABLE)).build())
        .build()
}

/** The phone's Music/ folder. Locations are what SyncIndex keeps. */
private interface Music {
    /** (location, size) of a finished file at the song's path. */
    fun find(song: SyncSong): Pair<String, Long>?
    /** Where to download the song, or null when a different file already has its name. */
    fun sink(song: SyncSong): Pair<Sink, String>?
    /** Writes Music/[name]; null when a file not from offbeat has that name ([mine]: where this app wrote it last). */
    fun writeList(name: String, text: String, mine: String?): String?
}

/** Android 8 and 9: plain files, with WRITE_EXTERNAL_STORAGE. */
private class FileMusic(private val root: File) : Music {
    override fun find(song: SyncSong) = File(root, song.path).takeIf { it.isFile }?.let { it.path to it.length() }

    override fun sink(song: SyncSong): Pair<Sink, String>? {
        val f = File(root, song.path)
        return if (f.exists()) null else FileSink(f) to f.path
    }

    override fun writeList(name: String, text: String, mine: String?): String? {
        val f = File(root, name)
        // Like USB sync: replace only a list offbeat wrote, which starts with its mark.
        if (f.exists() && !f.inputStream().use { val b = ByteArray(PLAYLIST_MARK.length); it.read(b) == b.size && String(b, Charsets.UTF_8) == PLAYLIST_MARK }) return null
        val sink = FileSink(f)
        sink.open(false).use { it.write(text.toByteArray(Charsets.UTF_8)) }
        if (!f.delete() && f.exists()) throw IOException("could not replace $name")
        sink.publish()
        return f.path
    }
}

/** Android 10 and later: MediaStore, written as IS_PENDING until whole. */
@TargetApi(29)
private class MediaMusic(private val resolver: ContentResolver) : Music {
    private val audio = MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
    private val files = MediaStore.Files.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)

    private class Item(val uri: Uri, val size: Long, val pending: Boolean)

    /** Finds Music/[folder]/[name], pending items (only ever this app's own) included. */
    @Suppress("DEPRECATION")
    private fun query(collection: Uri, folder: String, name: String): Item? {
        val cols = arrayOf(MediaStore.MediaColumns._ID, MediaStore.MediaColumns.SIZE, MediaStore.MediaColumns.IS_PENDING)
        val where = "${MediaStore.MediaColumns.RELATIVE_PATH}=? AND ${MediaStore.MediaColumns.DISPLAY_NAME}=?"
        val args = arrayOf(if (folder.isEmpty()) "Music/" else "Music/$folder/", name)
        val c = if (Build.VERSION.SDK_INT >= 30) resolver.query(collection, cols, Bundle().apply {
            putString(ContentResolver.QUERY_ARG_SQL_SELECTION, where)
            putStringArray(ContentResolver.QUERY_ARG_SQL_SELECTION_ARGS, args)
            putInt(MediaStore.QUERY_ARG_MATCH_PENDING, MediaStore.MATCH_INCLUDE)
        }, null) else resolver.query(MediaStore.setIncludePending(collection), cols, where, args, null)
        return c?.use {
            if (!it.moveToFirst()) null
            else Item(Uri.withAppendedPath(collection, it.getLong(0).toString()), it.getLong(1), it.getInt(2) != 0)
        }
    }

    /** A new pending item, or null when MediaStore had to rename it because the name is taken. */
    private fun insert(collection: Uri, folder: String, name: String, mime: String): Uri? {
        val uri = resolver.insert(collection, ContentValues().apply {
            put(MediaStore.MediaColumns.DISPLAY_NAME, name)
            put(MediaStore.MediaColumns.RELATIVE_PATH, if (folder.isEmpty()) "Music/" else "Music/$folder/")
            put(MediaStore.MediaColumns.MIME_TYPE, mime)
            put(MediaStore.MediaColumns.IS_PENDING, 1)
        }) ?: throw IOException("the phone refused a new file in Music/$folder")
        val got = resolver.query(uri, arrayOf(MediaStore.MediaColumns.DISPLAY_NAME), null, null, null)
            ?.use { if (it.moveToFirst()) it.getString(0) else null }
        if (got == name) return uri
        resolver.delete(uri, null, null) // a file this app cannot see has the name; never make "song (1).mp3"
        return null
    }

    override fun find(song: SyncSong) =
        query(audio, song.folder, song.fileName)?.takeIf { !it.pending }?.let { it.uri.toString() to it.size }

    override fun sink(song: SyncSong): Pair<Sink, String>? {
        val old = query(audio, song.folder, song.fileName)
        if (old != null && !old.pending) return null
        val ext = song.fileName.substringAfterLast('.', "").lowercase()
        val mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext)?.takeIf { it.startsWith("audio/") } ?: "audio/mpeg"
        val uri = old?.uri ?: insert(audio, song.folder, song.fileName, mime) ?: return null
        return MediaSink(resolver, uri) to uri.toString()
    }

    override fun writeList(name: String, text: String, mine: String?): String? {
        val old = query(files, "", name)
        if (old != null && !old.pending && old.uri.toString() != mine) return null
        val uri = old?.uri ?: insert(files, "", name, "audio/x-mpegurl") ?: return null
        val sink = MediaSink(resolver, uri)
        try {
            sink.open(false).use { it.write(text.toByteArray(Charsets.UTF_8)) }
            sink.publish()
        } catch (e: IOException) {
            if (old == null) sink.discard()
            throw e
        }
        return uri.toString()
    }
}

private class MediaSink(private val resolver: ContentResolver, private val uri: Uri) : Sink {
    override val written: Long
        get() = runCatching { resolver.openFileDescriptor(uri, "r")!!.use { it.statSize } }.getOrDefault(0)

    override fun read(): java.io.InputStream = resolver.openInputStream(uri) ?: throw IOException("could not read $uri")

    override fun open(append: Boolean): OutputStream =
        resolver.openOutputStream(uri, if (append) "wa" else "wt") ?: throw IOException("could not open $uri")

    override fun publish() {
        resolver.update(uri, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null)
    }

    override fun discard() {
        resolver.delete(uri, null, null)
    }
}
