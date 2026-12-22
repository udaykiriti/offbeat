package io.github.udaykiriti.offbeat.remote

import android.graphics.BitmapFactory
import android.os.SystemClock
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView

/** Feature 11: what offbeat is playing, its controls, queue and search. Polls once a second while shown. */
class RemoteScreen(private val act: MainActivity, private val client: Client, host: String) {
    var shown = false
    private var state: State? = null
    private var stateAt = 0L // elapsedRealtime when [state] arrived
    private var coverId: Long? = null
    private var draggingSeek = false
    private var draggingVolume = false
    private var running = false
    private var generation = 0 // a poll answered after stop() and start() must not start a second loop

    private val title = TextView(act).apply { textSize = 20f }
    private val artist = TextView(act)
    private val cover = ImageView(act).apply {
        contentDescription = "Cover"
        adjustViewBounds = true
    }
    private val time = TextView(act)
    private val seek = SeekBar(act).apply { contentDescription = "Position" }
    private val volume = SeekBar(act).apply { max = 100; contentDescription = "Volume" }
    private val toggle = button("Play") { send("toggle") }
    private val shuffle = button("Shuffle off") { state?.let { send("shuffle", !it.shuffle) } }
    private val repeat = button("Repeat off") {
        state?.let { send("repeat", when (it.repeat) { "off" -> "all"; "all" -> "one"; else -> "off" }) }
    }
    private val queueBox = column()
    private val results = column()
    private val status = TextView(act)
    val view: View

    init {
        val box = column().apply { setPadding(act.dp(16), act.dp(16), act.dp(16), act.dp(16)) }
        box.addView(TextView(act).apply { text = if (host.isEmpty()) "offbeat" else "offbeat on $host" })
        box.addView(cover, LinearLayout.LayoutParams(act.dp(256), act.dp(256)))
        box.addView(title)
        box.addView(artist)
        box.addView(LinearLayout(act).apply {
            for (b in listOf(button("Previous") { send("prev") }, toggle, button("Next") { send("next") }))
                addView(b, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        })
        box.addView(LinearLayout(act).apply {
            for (b in listOf(shuffle, repeat)) addView(b, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        })
        box.addView(seek)
        box.addView(time)
        box.addView(TextView(act).apply { text = "Volume" })
        box.addView(volume)
        box.addView(status)
        box.addView(TextView(act).apply { text = "Up next"; textSize = 18f })
        box.addView(queueBox)

        box.addView(TextView(act).apply { text = "Add songs"; textSize = 18f })
        val query = EditText(act).apply {
            hint = "Search the library"
            imeOptions = EditorInfo.IME_ACTION_SEARCH
            isSingleLine = true
        }
        val find = { search(query.text.toString()) }
        query.setOnEditorActionListener { _, id, _ -> (id == EditorInfo.IME_ACTION_SEARCH).also { if (it) find() } }
        box.addView(row(query, button("Search") { find() }))
        box.addView(results)
        box.addView(button("Forget this computer") {
            stop()
            act.async({ client.unpair() }) { r ->
                // 401: offbeat had already forgotten this phone
                act.forget(if (r.isSuccess || (r.exceptionOrNull() as? ApiException)?.needsPairing == true)
                    "Forgotten, here and in offbeat."
                else "Forgotten on this phone. offbeat could not be reached, so remove the phone in its Settings too.")
            }
        })
        view = ScrollView(act).apply { addView(box) }

        seek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar, value: Int, fromUser: Boolean) {
                if (fromUser) time.text = timeText(value.toLong())
            }
            override fun onStartTrackingTouch(bar: SeekBar) { draggingSeek = true }
            override fun onStopTrackingTouch(bar: SeekBar) {
                draggingSeek = false
                send("seek", bar.progress.toLong())
            }
        })
        volume.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar, value: Int, fromUser: Boolean) {}
            override fun onStartTrackingTouch(bar: SeekBar) { draggingVolume = true }
            override fun onStopTrackingTouch(bar: SeekBar) {
                draggingVolume = false
                send("volume", bar.progress / 100.0)
            }
        })
    }

    fun start() {
        if (running) return
        running = true
        poll(++generation)
    }

    fun stop() {
        running = false
        generation++
    }

    private fun poll(gen: Int) {
        act.async({ client.state(state?.rev) }) { r ->
            if (gen != generation) return@async
            r.onSuccess { if (it != null) show(it) else tick() }.onFailure(::failed)
            act.main.postDelayed({ if (gen == generation) poll(gen) }, 1000)
        }
    }

    /** Sends a command, then shows the new state at once instead of waiting for the next poll. */
    private fun send(cmd: String, value: Any? = null) {
        act.async({ client.cmd(cmd, value); client.state() }) { r -> r.onSuccess { it?.let(::show) }.onFailure(::failed) }
    }

    private fun failed(e: Throwable) {
        if ((e as? ApiException)?.needsPairing == true) {
            stop()
            act.forget("offbeat no longer knows this phone. Pair it again.")
        } else {
            status.text = "Can't reach offbeat: ${e.message}"
        }
    }

    private fun show(s: State) {
        val old = state
        state = s
        stateAt = SystemClock.elapsedRealtime()
        status.text = ""
        title.text = s.track?.title ?: "Nothing playing"
        artist.text = s.track?.let { listOf(it.artist, it.album).filter(String::isNotEmpty).joinToString(" · ") } ?: ""
        toggle.text = if (s.playing) "Pause" else "Play"
        shuffle.text = if (s.shuffle) "Shuffle on" else "Shuffle off"
        repeat.text = "Repeat ${s.repeat}"
        seek.max = s.durationMs.toInt()
        if (!draggingVolume) volume.progress = (s.volume * 100).toInt()
        tick()
        if (s.track?.id != coverId) loadCover(s.track?.id)
        if (old?.queue != s.queue) showQueue(s.queue)
    }

    /** Moves the position on locally between answers that say nothing changed. */
    private fun tick() {
        val s = state ?: return
        val pos = if (s.playing) minOf(s.durationMs, s.positionMs + SystemClock.elapsedRealtime() - stateAt) else s.positionMs
        if (!draggingSeek) {
            seek.progress = pos.toInt()
            time.text = timeText(pos) + " / " + timeText(s.durationMs)
        }
    }

    private fun loadCover(id: Long?) {
        coverId = id
        cover.setImageDrawable(null)
        if (id == null) return
        act.async({ client.cover(id) }) { r ->
            val bytes = r.getOrNull()
            if (id == coverId && bytes != null) cover.setImageBitmap(BitmapFactory.decodeByteArray(bytes, 0, bytes.size))
        }
    }

    private fun showQueue(queue: List<Track>) {
        queueBox.removeAllViews()
        if (queue.isEmpty()) queueBox.addView(TextView(act).apply { text = "The queue is empty." })
        queue.forEachIndexed { i, t ->
            queueBox.addView(row(label(t), button("Remove") { send("queue_remove", i) }))
        }
    }

    private fun search(q: String) {
        if (q.isBlank()) return
        act.async({ client.search(q) }) { r ->
            r.onSuccess { found ->
                results.removeAllViews()
                if (found.isEmpty()) results.addView(TextView(act).apply { text = "Nothing found." })
                for (t in found) results.addView(row(label(t), button("Play") { send("play_id", t.id) }, button("Add") { send("queue_add", t.id) }))
            }.onFailure(::failed)
        }
    }

    private fun label(t: Track) = TextView(act).apply { text = if (t.artist.isEmpty()) t.title else "${t.title} · ${t.artist}" }

    private fun button(text: String, onClick: () -> Unit) = Button(act).apply {
        this.text = text
        setOnClickListener { onClick() }
    }

    private fun column() = LinearLayout(act).apply { orientation = LinearLayout.VERTICAL }

    /** The first view takes the spare width. */
    private fun row(first: View, vararg rest: View) = LinearLayout(act).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = android.view.Gravity.CENTER_VERTICAL
        addView(first, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        rest.forEach { addView(it, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT)) }
    }.also { it.layoutParams = LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT) }

    private fun timeText(ms: Long) = "%d:%02d".format(ms / 60000, ms / 1000 % 60)
}
