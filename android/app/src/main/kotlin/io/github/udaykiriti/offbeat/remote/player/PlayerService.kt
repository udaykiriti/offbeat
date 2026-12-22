package io.github.udaykiriti.offbeat.remote.player

import io.github.udaykiriti.offbeat.remote.SyncIndex
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ServiceInfo
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.media.MediaMetadata
import android.media.MediaPlayer
import android.media.session.MediaSession
import android.media.session.PlaybackState
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import io.github.udaykiriti.offbeat.remote.MainActivity
import io.github.udaykiriti.offbeat.remote.R

/** offbeat's id of a song that Wi-Fi sync put here: same MediaStore row, though the volume name in the uri differs. Reads a file. */
fun offbeatId(ctx: Context, s: Song): Long? {
    val row = s.uri.lastPathSegment ?: return null
    // shortcut: on Android 8-9 sync records file paths, so plays there are matched by name and length instead.
    return SyncIndex.read(SyncIndex.file(ctx)).entries
        .firstOrNull { (_, at) -> at.startsWith("content://") && android.net.Uri.parse(at).lastPathSegment == row }?.key
}

// Plays songs on the phone: MediaPlayer pairs joined with setNextMediaPlayer for gapless, audio focus,
// pause when headphones go, a MediaSession for lock screen and Bluetooth, and one history entry a play.
class PlayerService : Service() {
    companion object {
        var instance: PlayerService? = null; private set
        private var pending: ((PlayerService) -> Unit)? = null

        private fun run(ctx: Context, what: (PlayerService) -> Unit) {
            instance?.let { return what(it) }
            pending = what
            ctx.startForegroundService(Intent(ctx, PlayerService::class.java))
        }

        fun play(ctx: Context, songs: List<Song>, start: Int) = run(ctx) { it.play(songs, start) }

        /** The queue as it was before the app last closed, paused at the saved place (Settings → Resume). */
        fun restore(ctx: Context, songs: List<Song>, start: Int, saved: SavedQueue) = run(ctx) {
            if (it.queue.current != null) return@run  // something plays already
            it.queue.setShuffle(saved.shuffle)
            it.queue.repeat = saved.repeat
            it.queue.set(songs, start)
            it.chosen = false
            it.open(autoplay = false, at = saved.posMs)
        }

        fun queueFile(ctx: Context) = java.io.File(ctx.filesDir, "queue.txt")
        fun statsFile(ctx: Context) = java.io.File(ctx.filesDir, "plays.txt")
    }

    val queue = PlayQueue<Song>(artist = { it.artist }, album = { it.album })
    var listener: (() -> Unit)? = null
    val likes by lazy { Likes(this) }

    private val main = Handler(Looper.getMainLooper())
    private val attrs = AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build()
    private lateinit var audio: AudioManager
    private lateinit var focus: AudioFocusRequest
    private lateinit var session: MediaSession
    private var cur: MediaPlayer? = null
    private var next: MediaPlayer? = null
    private var counter: PlayCounter? = null
    private var chosen = false
    private var resumeOnGain = false
    private var loading = false   // a song is being opened on [loader]
    private var wantPlay = false  // start it once open
    private var gen = 0           // bumped by every open and by the end, so a late open is dropped
    private var foreground = false
    private var ticks = 0
    private var artId: Long? = null              // the song [art] is, or is being loaded, for
    private var art: android.graphics.Bitmap? = null
    // Files (history, the queue, the sync index) are read and written here, never on the main thread.
    private val disk = java.util.concurrent.Executors.newSingleThreadExecutor()
    // Songs are opened here: MediaPlayer reads the file's header on open, 250 ms on a big file, which froze the tap.
    // Made on a thread without a Looper, a player calls its listeners on the main thread, like everything else here.
    private val loader = java.util.concurrent.Executors.newSingleThreadExecutor()
    private val prefs by lazy { applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }

    val playing get() = cur?.isPlaying == true
    val positionMs get() = cur?.currentPosition?.toLong() ?: 0
    val durationMs get() = cur?.duration?.toLong() ?: 0

    private val noisy = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) = pause()
    }

    private val tick = object : Runnable {
        override fun run() {
            cur?.takeIf { it.isPlaying }?.let {
                counter?.poll(it.currentPosition.toLong())
                if (++ticks % 10 == 0) save()  // a crash loses at most 10 s of where it was
            }
            main.postDelayed(this, 1000)
        }
    }

    override fun onBind(intent: Intent?) = null

    override fun onCreate() {
        super.onCreate()
        instance = this
        audio = getSystemService(AudioManager::class.java)
        focus = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN).setAudioAttributes(attrs)
            .setOnAudioFocusChangeListener(::focusChanged, main).build()
        session = MediaSession(this, "offbeat").apply {
            setCallback(object : MediaSession.Callback() {
                override fun onPlay() = resume()
                override fun onPause() = pause()
                override fun onSkipToNext() = skip(true)
                override fun onSkipToPrevious() = skip(false)
                override fun onSeekTo(pos: Long) = seek(pos)
                override fun onStop() = stopAll()
            })
            isActive = true
        }
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel("player", getString(R.string.channel_player), NotificationManager.IMPORTANCE_LOW))
        val filter = IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY)
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(noisy, filter, RECEIVER_NOT_EXPORTED) else registerReceiver(noisy, filter)
        main.post(tick)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        instance = this  // also when started again while stopping
        if (!foreground) { foreground = true; goForeground() }  // within 5 s of startForegroundService
        when (intent?.action) {
            "prev" -> skip(false)
            "toggle" -> toggle()
            "next" -> skip(true)
            "stop" -> stopAll()
        }
        pending?.let { pending = null; it(this) }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        close("stopped")
        save()
        release()
        loader.shutdownNow()
        disk.shutdown()  // what is queued still runs
        main.removeCallbacksAndMessages(null)
        unregisterReceiver(noisy)
        session.release()
        audio.abandonAudioFocusRequest(focus)
        if (instance === this) instance = null
        super.onDestroy()
    }

    fun play(songs: List<Song>, start: Int) {
        close("skipped")
        queue.set(songs, start)
        chosen = true
        open()
    }

    fun toggle() = if (playing) pause() else resume()

    fun pause() {
        resumeOnGain = false  // paused by the user or for good: a call ending must not start it again
        wantPlay = false
        val p = cur ?: return changed()
        if (p.isPlaying) { counter?.poll(p.currentPosition.toLong()); p.pause() }
        changed()
    }

    fun resume() {
        val p = cur
        if (loading) { wantPlay = true; return changed() }
        if (p == null) { if (queue.current != null) open(); return }
        if (audio.requestAudioFocus(focus) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED) p.start()
        changed()
    }

    fun seek(ms: Long) {
        val p = cur ?: return
        counter?.poll(p.currentPosition.toLong())
        p.seekTo(ms.toInt())
        counter?.seek(ms)
        changed()
    }

    fun skip(forward: Boolean) {
        if (queue.current == null) return
        if (!forward && cur != null && queue.restartsOnPrevious(positionMs)) return seek(0)
        close("skipped")
        chosen = true
        if ((if (forward) queue.next(user = true) else queue.previous()) == null) return stopAll()
        open()
    }

    /** Plays the [k]th of the songs coming up (the queue sheet). */
    fun jump(k: Int) {
        if (queue.current == null) return
        close("skipped")
        chosen = true
        if (queue.jump(k) == null) return changed()
        open()
    }

    fun setShuffle(on: Boolean) { queue.setShuffle(on); prepareNext(); changed() }
    fun setRepeat(r: PlayQueue.Repeat) { queue.repeat = r; prepareNext(); changed() }

    /** offbeat's id of a song that Wi-Fi sync put here: same MediaStore row, though the volume name in the uri differs. Reads a file. */
    fun offbeatId(s: Song): Long? = offbeatId(this, s)

    fun toggleLike() {
        val s = queue.current ?: return
        val liked = !likes.has(s)
        likes.set(s, liked)
        val at = System.currentTimeMillis()
        disk.execute {
            HistoryFile(this).add(PlayEvent(id = offbeatId(s), title = s.title, artist = s.artist, album = s.album,
                durationMs = s.durationMs, playedAt = at, msPlayed = 0, end = "stopped",
                chosen = false, likedChange = if (liked) "like" else "unlike"))
        }
        changed()
    }

    fun stopAll() {
        close("stopped")
        save()
        release()
        changed()
        stopForeground(STOP_FOREGROUND_REMOVE)
        foreground = false
        instance = null  // stopping: a song tapped now starts the service again instead of playing in this one as it goes
        stopSelf()
    }

    // Opens queue.current on [loader] and starts it (or only loads it, at [at] ms); a file that will not open is passed over.
    private fun open(autoplay: Boolean = true, at: Long = 0, tries: Int = queue.items.size) {
        release()
        val s = queue.current ?: return changed()
        val g = ++gen
        loading = true
        wantPlay = autoplay
        changed()
        load(s) { p ->
            if (g != gen) { p?.release(); return@load }
            loading = false
            if (p == null) {
                if (tries <= 1 || queue.next(user = true) == null) return@load changed()
                return@load open(wantPlay, 0, tries - 1)
            }
            cur = p
            begin()
            if (at > 0) { p.seekTo(at.toInt()); counter?.seek(at) }
            if (wantPlay) resume() else changed()
            prepareNext()
        }
    }

    private fun begin() {
        val p = cur!!
        p.setOnCompletionListener(::completed)
        counter = PlayCounter(System.currentTimeMillis(), p.duration.toLong())
    }

    // Makes the player for [s] on [loader], then gives it (null: will not open) to [done] on the main thread.
    private fun load(s: Song, done: (MediaPlayer?) -> Unit) {
        if (loader.isShutdown) return
        loader.execute {
            // create() throws IllegalStateException on some damaged files instead of returning null; either way it will not open.
            val p = try {
                MediaPlayer.create(this, s.uri, null, attrs, audio.generateAudioSessionId())?.apply {
                    setWakeMode(this@PlayerService, PowerManager.PARTIAL_WAKE_LOCK)
                    setOnErrorListener { mp, _, _ -> failed(mp); true }
                }
            } catch (e: RuntimeException) { null }
            if (!main.post { done(p) }) p?.release()
        }
    }

    private fun prepareNext() {
        val p = cur ?: return
        next?.let { p.setNextMediaPlayer(null); it.release() }
        next = null
        // Settings → Gapless off: the next song opens only when this one ends.
        if (prefs.getString(io.github.udaykiriti.offbeat.remote.Settings.GAPLESS, null) == "false") return
        val s = queue.peekNextItem() ?: return
        val g = gen
        load(s) { n ->
            // Still the song after the same one? Else something changed while it opened, and it is not needed.
            if (n == null || g != gen || cur !== p || queue.peekNextItem() !== s || next != null) { n?.release(); return@load }
            next = n
            p.setNextMediaPlayer(n)
        }
    }

    // A file that breaks while playing (gone, cut short) is passed over as if it ended; a broken next one is dropped.
    private fun failed(p: MediaPlayer) {
        if (p === next) { cur?.setNextMediaPlayer(null); next = null; p.release() }
        if (p !== cur) return
        close("skipped")
        chosen = false
        if (queue.next(user = true) == null) { queue.rewind(); release(); changed() } else open()
    }

    private fun completed(p: MediaPlayer) {
        if (p !== cur) return
        gen++  // a next song still opening is not this one's any more
        counter?.finish()
        close("finished")
        chosen = false
        val n = next
        next = null
        if (queue.next() == null) { queue.rewind(); release(); n?.release(); return changed() }  // Play then starts from the top
        if (n == null) return open()
        p.release()
        cur = n  // already playing: MediaPlayer started it the moment the last one ended
        begin()
        prepareNext()
        changed()
    }

    private fun close(end: String) {
        val c = counter ?: return
        counter = null
        cur?.let { if (end != "finished") c.poll(it.currentPosition.toLong()) }
        val s = queue.current ?: return
        val chose = chosen
        if (c.counts) disk.execute {
            PlayStats(statsFile(this)).record(s.id, c.startedAt, c.heardMs, end == "finished")
            HistoryFile(this).add(PlayEvent(id = offbeatId(s), title = s.title, artist = s.artist, album = s.album,
                durationMs = s.durationMs, playedAt = c.startedAt, msPlayed = c.heardMs, end = end, chosen = chose,
                likedChange = null))
        }
    }

    // The queue and the place in it, for Resume after a crash or a restart.
    private fun save() {
        val i = queue.currentIndex
        if (i < 0) return
        val q = SavedQueue(queue.items.map { it.id }, i, positionMs, queue.shuffle, queue.repeat)
        if (!disk.isShutdown) disk.execute { runCatching { q.write(queueFile(this)) } }  // filesDir reads the disk too
    }

    private fun release() {
        cur?.release(); next?.release()
        cur = null; next = null
        gen++; loading = false  // and drop a song still opening
    }

    private fun focusChanged(change: Int) {
        when (change) {
            AudioManager.AUDIOFOCUS_LOSS -> { resumeOnGain = false; pause() }
            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT -> { val was = playing; pause(); resumeOnGain = was }  // a call
            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK -> cur?.setVolume(0.2f, 0.2f)
            AudioManager.AUDIOFOCUS_GAIN -> {
                cur?.setVolume(1f, 1f)
                if (resumeOnGain) { resumeOnGain = false; resume() }
            }
        }
    }

    private fun changed() {
        val s = queue.current
        session.setMetadata(MediaMetadata.Builder()
            .putString(MediaMetadata.METADATA_KEY_TITLE, s?.title)
            .putString(MediaMetadata.METADATA_KEY_ARTIST, s?.artist)
            .putString(MediaMetadata.METADATA_KEY_ALBUM, s?.album)
            .putLong(MediaMetadata.METADATA_KEY_DURATION, durationMs)
            .putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, art?.takeIf { artId == s?.id }).build())
        if (s != null && artId != s.id && !disk.isShutdown) {  // the lock screen's cover, read once per song off the main thread
            artId = s.id; art = null
            disk.execute { val b = runCatching { thumbnail(this, s, 512) }.getOrNull(); main.post { if (artId == s.id) { art = b; changed() } } }
        }
        session.setPlaybackState(PlaybackState.Builder()
            .setActions(PlaybackState.ACTION_PLAY or PlaybackState.ACTION_PAUSE or PlaybackState.ACTION_PLAY_PAUSE or
                PlaybackState.ACTION_SKIP_TO_NEXT or PlaybackState.ACTION_SKIP_TO_PREVIOUS or
                PlaybackState.ACTION_SEEK_TO or PlaybackState.ACTION_STOP)
            .setState(if (playing) PlaybackState.STATE_PLAYING else if (cur != null) PlaybackState.STATE_PAUSED
                else if (loading) PlaybackState.STATE_BUFFERING else PlaybackState.STATE_STOPPED, positionMs, if (playing) 1f else 0f).build())
        if (foreground) goForeground()  // updates the notification; media ones need no POST_NOTIFICATIONS
        if (cur != null) save()
        listener?.invoke()
    }

    private fun action(icon: Int, title: String, act: String) = Notification.Action.Builder(
        android.graphics.drawable.Icon.createWithResource(this, icon), title,
        PendingIntent.getForegroundService(this, act.hashCode(), Intent(this, PlayerService::class.java).setAction(act),
            PendingIntent.FLAG_IMMUTABLE)).build()

    private fun notification(): Notification {
        val s = queue.current
        return Notification.Builder(this, "player")
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setContentTitle(s?.title ?: getString(R.string.app_name))
            .setContentText(s?.artist ?: "")
            .setContentIntent(PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE))
            .setOngoing(playing)
            .addAction(action(android.R.drawable.ic_media_previous, getString(R.string.previous), "prev"))
            .addAction(if (playing) action(android.R.drawable.ic_media_pause, getString(R.string.pause), "toggle")
                else action(android.R.drawable.ic_media_play, getString(R.string.play), "toggle"))
            .addAction(action(android.R.drawable.ic_media_next, getString(R.string.next), "next"))
            .setStyle(Notification.MediaStyle().setMediaSession(session.sessionToken).setShowActionsInCompactView(0, 1, 2))
            .build()
    }

    private fun goForeground() =
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
        else startForeground(1, notification())
}

// Hearts kept on the phone, by MediaStore id. offbeat learns of changes through the history, and the phone of
// offbeat's through /api/likes; newest change wins (see mergeLikes).
class Likes(ctx: Context) {
    private val prefs = ctx.applicationContext.getSharedPreferences("likes", Context.MODE_PRIVATE)
    private val times = ctx.applicationContext.getSharedPreferences("like-times", Context.MODE_PRIVATE)  // when the phone last changed each heart
    fun has(s: Song) = prefs.getBoolean(s.id.toString(), false)
    fun set(s: Song, on: Boolean) {
        store(s.id, on)
        times.edit().putLong(s.id.toString(), System.currentTimeMillis()).apply()
    }

    /** offbeat's hearts ([liked], asked for at [asked]) for the songs sync put here ([where]: offbeat id -> location). */
    fun takeFromOffbeat(liked: Set<Long>, where: Map<Long, String>, asked: Long) {
        // shortcut: on Android 8-9 the index holds file paths, not MediaStore rows, so offbeat's hearts are not shown there.
        val rows = where.mapNotNull { (id, at) -> SyncIndex.rowOf(at)?.let { id to it } }.toMap()
        for ((row, on) in mergeLikes(liked, rows, { times.getLong(it.toString(), 0) }, asked)) store(row, on)
    }

    private fun store(row: Long, on: Boolean) = prefs.edit().apply { if (on) putBoolean(row.toString(), true) else remove(row.toString()) }.apply()
}
