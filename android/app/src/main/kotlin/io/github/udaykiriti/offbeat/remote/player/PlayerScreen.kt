package io.github.udaykiriti.offbeat.remote.player

import android.Manifest
import android.content.pm.PackageManager
import android.os.Build
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.SeekBar
import android.widget.TextView
import io.github.udaykiriti.offbeat.remote.MainActivity
import io.github.udaykiriti.offbeat.remote.lyricsFile
import java.io.File

// Feature 13: the music under Music/ on this phone, played here. Lists: songs, albums, artists, playlists, liked.
class PlayerScreen(private val act: MainActivity) {
    companion object {
        const val PERMISSION_REQUEST = 13
        val permission = if (Build.VERSION.SDK_INT >= 33) Manifest.permission.READ_MEDIA_AUDIO
            else Manifest.permission.READ_EXTERNAL_STORAGE
    }

    private var songs: List<Song> = emptyList()
    private var playlists: List<Playlist> = emptyList()
    private val likes = Likes(act)
    private var shown: List<Song> = emptyList()       // the songs in the list, when it lists songs
    private var groups: List<Pair<String, List<Song>>> = emptyList()  // or albums, artists, playlists
    private var draggingSeek = false

    private val list = ListView(act)
    private val back = Button(act).apply { text = "‹ Back"; visibility = View.GONE }
    private val message = TextView(act).apply { setPadding(act.dp(16), act.dp(16), act.dp(16), act.dp(16)) }
    private val allow = Button(act).apply { text = "Allow access to music"; visibility = View.GONE }
    private val now = TextView(act).apply { textSize = 16f }
    private val seek = SeekBar(act).apply { contentDescription = "Position" }
    private val toggle = button("Play") { PlayerService.instance?.toggle() }
    private val shuffle = button("Shuffle off") { svc { it.setShuffle(!it.queue.shuffle) } }
    private val repeat = button("Repeat off") {
        svc { it.setRepeat(PlayQueue.Repeat.entries[(it.queue.repeat.ordinal + 1) % 3]) }
    }
    private val like = button("♡") { svc { it.toggleLike() } }
    // shortcut: lyrics as plain text in place of the list, the current line marked; the Compose UI replaces this.
    private var lyricsOn = false
    private var lyricsFor: Song? = null
    private var lyrics: Lrc? = null
    private val lyricsButton = button("Lyrics") { lyricsOn = !lyricsOn; lyricsFor = null; if (lyricsOn) tick() else showTab(lastTab) }
    private var lastTab = "Songs"
    private val onChange: () -> Unit = { update() }
    val view: View

    init {
        val tabs = LinearLayout(act)
        for (name in listOf("Songs", "Albums", "Artists", "Playlists", "Liked"))
            tabs.addView(button(name) { showTab(name) }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        list.setOnItemClickListener { _, _, i, _ ->
            if (groups.isNotEmpty()) groups[i].let { (name, s) -> showSongs(s, name) }
            else PlayerService.play(act, shown, i)
        }
        back.setOnClickListener { showTab(lastTab) }
        allow.setOnClickListener { act.requestPermissions(arrayOf(permission), PERMISSION_REQUEST) }
        seek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar, value: Int, fromUser: Boolean) {}
            override fun onStartTrackingTouch(bar: SeekBar) { draggingSeek = true }
            override fun onStopTrackingTouch(bar: SeekBar) {
                draggingSeek = false
                PlayerService.instance?.seek(bar.progress.toLong())
            }
        })
        val controls = LinearLayout(act)
        for (b in listOf(button("Previous") { svc { it.skip(false) } }, toggle, button("Next") { svc { it.skip(true) } }))
            controls.addView(b, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        val modes = LinearLayout(act)
        for (b in listOf(shuffle, repeat, like, lyricsButton)) modes.addView(b, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        view = LinearLayout(act).apply {
            orientation = LinearLayout.VERTICAL
            addView(tabs)
            addView(back)
            addView(message)
            addView(allow)
            addView(list, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
            addView(now)
            addView(seek)
            addView(controls)
            addView(modes)
        }
    }

    // Called when the tab is shown and after the permission answer.
    fun start() {
        PlayerService.instance?.listener = onChange
        tick()
        if (act.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
            message.text = "offbeat plays the music in the Music folder on this phone. To list it, Android asks " +
                "you to allow access to music and audio. The app only reads it: it never changes or deletes a file."
            allow.visibility = View.VISIBLE
            return
        }
        allow.visibility = View.GONE
        message.text = "Reading Music…"
        act.async({ Library.songs(act).let { it to Library.playlists(act, it) } }) { r ->
            r.onSuccess { (s, p) -> songs = s; playlists = p; showTab(lastTab) }
                .onFailure { message.text = "Could not read Music: ${it.message}" }
        }
    }

    fun stop() {
        act.main.removeCallbacks(tickRunnable)
        PlayerService.instance?.let { if (it.listener === onChange) it.listener = null }
    }

    private fun showTab(name: String) {
        lastTab = name
        lyricsOn = false
        message.maxLines = Int.MAX_VALUE
        list.visibility = View.VISIBLE
        back.visibility = View.GONE
        when (name) {
            "Songs" -> showSongs(songs, null)
            "Liked" -> showSongs(songs.filter(likes::has), null)
            else -> {
                groups = when (name) {
                    "Albums" -> songs.groupBy { it.album to it.artist }.map { (k, v) -> (if (k.second.isEmpty()) k.first else "${k.first} · ${k.second}") to v }
                    "Artists" -> songs.groupBy { it.artist }.map { (k, v) -> k to v }
                    else -> playlists.map { it.name to it.songs }
                }.sortedBy { it.first.lowercase() }
                list.adapter = ArrayAdapter(act, android.R.layout.simple_list_item_1, groups.map { "${it.first.ifEmpty { "Unknown" }}  (${it.second.size})" })
                message.text = if (groups.isEmpty()) empty() else ""
            }
        }
    }

    private fun showSongs(s: List<Song>, title: String?) {
        groups = emptyList()
        shown = s
        back.visibility = if (title != null) View.VISIBLE else View.GONE
        list.adapter = ArrayAdapter(act, android.R.layout.simple_list_item_1,
            s.map { if (it.artist.isEmpty()) it.title else "${it.title} · ${it.artist}" })
        message.text = title ?: if (s.isEmpty()) empty() else ""
    }

    private fun empty() = if (songs.isEmpty()) "No music in the Music folder. Copy some there, or use Sync." else "Nothing here yet."

    private fun update() {
        val p = PlayerService.instance
        val s = p?.queue?.current
        now.text = if (s == null) "Nothing playing" else if (s.artist.isEmpty()) s.title else "${s.title} · ${s.artist}"
        toggle.text = if (p?.playing == true) "Pause" else "Play"
        shuffle.text = if (p?.queue?.shuffle == true) "Shuffle on" else "Shuffle off"
        repeat.text = when (p?.queue?.repeat) { PlayQueue.Repeat.ALL -> "Repeat all"; PlayQueue.Repeat.ONE -> "Repeat one"; else -> "Repeat off" }
        like.text = if (s != null && likes.has(s)) "♥" else "♡"
        like.contentDescription = if (s != null && likes.has(s)) "Unlike" else "Like"
    }

    private val tickRunnable = Runnable { tick() }

    private fun tick() {
        val p = PlayerService.instance
        if (p != null && p.listener == null) p.listener = onChange  // the service started after the screen
        update()
        if (!draggingSeek) { seek.max = (p?.durationMs ?: 0).toInt(); seek.progress = (p?.positionMs ?: 0).toInt() }
        if (lyricsOn) showLyrics(p)
        act.main.removeCallbacks(tickRunnable)
        act.main.postDelayed(tickRunnable, if (lyricsOn) 250 else 1000)
    }

    private fun showLyrics(p: PlayerService?) {
        list.visibility = View.GONE
        message.maxLines = 14
        message.movementMethod = android.text.method.ScrollingMovementMethod()
        back.visibility = View.GONE
        val s = p?.queue?.current
        if (s != lyricsFor) {
            lyricsFor = s
            val f = s?.let { p.offbeatId(it) }?.let { lyricsFile(File(act.filesDir, "lyrics"), it) }
            lyrics = f?.readText()?.let { if (f.extension == "lrc") Lrc.parse(it) else Lrc.plain(it) }
        }
        val l = lyrics ?: return run { message.text = "No lyrics. Wi-Fi sync brings the lyrics offbeat has for the songs it copies." }
        val at = l.lineAt(p?.positionMs ?: 0)
        val from = if (l.timed) maxOf(0, at - 2) else 0  // timed: the lines around the one being sung
        message.text = l.lines.withIndex().drop(from).take(if (l.timed) 12 else l.lines.size)
            .joinToString("\n") { (i, line) -> (if (i == at) "▶ " else "") + line.text }
    }

    private fun svc(f: (PlayerService) -> Unit) { PlayerService.instance?.let(f) }

    private fun button(text: String, onClick: () -> Unit) = Button(act).apply {
        this.text = text
        isAllCaps = false
        setOnClickListener { onClick() }
    }
}
