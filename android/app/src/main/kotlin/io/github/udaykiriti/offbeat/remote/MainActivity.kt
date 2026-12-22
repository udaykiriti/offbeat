package io.github.udaykiriti.offbeat.remote

import android.app.Activity
import android.content.Context
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.InputFilter
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import io.github.udaykiriti.offbeat.remote.player.HistoryUpload
import io.github.udaykiriti.offbeat.remote.player.PlayerScreen
import java.util.concurrent.Executors

/** Connect screen, then three tabs: Remote (11), Sync (12) and Player (13). */
class MainActivity : Activity() {
    private val io = Executors.newSingleThreadExecutor()
    val main = Handler(Looper.getMainLooper())
    private val prefs by lazy { getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
    private lateinit var frame: FrameLayout
    private var remote: RemoteScreen? = null
    private var sync: SyncScreen? = null
    private var player: PlayerScreen? = null
    private var resumed = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        frame = FrameLayout(this).apply { fitsSystemWindows = true }
        setContentView(frame)
        if (prefs.getString("token", null) == null) showConnect() else showTabs()
        HistoryUpload.sendSoon(this)
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        if (requestCode == PlayerScreen.PERMISSION_REQUEST) player?.start()
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        remote?.takeIf { it.shown }?.start()
        player?.start()
    }

    override fun onPause() {
        super.onPause()
        resumed = false
        remote?.stop() // no polling in the background
        player?.stop()
    }

    override fun onDestroy() {
        super.onDestroy()
        sync?.hide()
        io.shutdownNow()
    }

    /** Runs [work] on the single background thread, then [done] on the main thread. */
    fun <T> async(work: () -> T, done: (Result<T>) -> Unit) {
        io.execute {
            val r = runCatching(work)
            main.post { if (!isDestroyed) done(r) }
        }
    }

    /** offbeat no longer knows this phone (or the user chose to forget it). */
    fun forget(message: String) {
        prefs.edit().remove("token").remove("host").apply()
        showConnect(message)
    }

    fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun column() = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(16), dp(16), dp(16), dp(16))
    }

    private fun showConnect(message: String = "") {
        remote?.stop()
        remote = null
        sync?.hide()
        sync = null
        player?.stop()
        player = null
        var base: String? = null
        val box = column()
        box.addView(TextView(this).apply { text = "Connect to offbeat"; textSize = 22f })
        box.addView(TextView(this).apply {
            text = "On the computer, open offbeat's Settings and choose \"Pair phone\". " +
                "Type the address and the code it shows. Phone and computer must be on the same Wi-Fi."
        })
        val address = EditText(this).apply {
            hint = "Address, like 192.168.1.20:8765"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            setText(prefs.getString("address", ""))
        }
        val connect = Button(this).apply { text = "Connect" }
        val code = EditText(this).apply {
            hint = "6-digit code"
            inputType = InputType.TYPE_CLASS_NUMBER
            filters = arrayOf(InputFilter.LengthFilter(6))
            visibility = View.GONE
        }
        val pair = Button(this).apply { text = "Pair"; visibility = View.GONE }
        val status = TextView(this).apply { text = message }
        val local = Button(this).apply {
            text = "Just play the music on this phone"
            setOnClickListener {
                val screen = PlayerScreen(this@MainActivity)
                player = screen
                frame.removeAllViews()
                frame.addView(screen.view)
                screen.start()
            }
        }
        listOf(address, connect, code, pair, status, local).forEach(box::addView)

        connect.setOnClickListener {
            val url = baseUrlFor(address.text.toString())
            if (url == null) {
                status.text = "Type the address offbeat shows, like 192.168.1.20:8765. " +
                    "Only home network addresses work (10.x, 172.16-31.x, 192.168.x)."
                return@setOnClickListener
            }
            status.text = "Checking…"
            async({ Client(url).hello() }) { r ->
                r.onSuccess {
                    if (it.optString("app") == "offbeat" && it.optInt("api") == 1) {
                        base = url
                        code.visibility = View.VISIBLE
                        pair.visibility = View.VISIBLE
                        code.requestFocus()
                        status.text = "Found offbeat ${it.optString("version")}. Type the code it shows."
                    } else {
                        status.text = "That is not offbeat, or a version this app does not know."
                    }
                }.onFailure { status.text = "No answer from that address: ${it.message}" }
            }
        }
        pair.setOnClickListener {
            val url = base ?: return@setOnClickListener
            val typed = code.text.toString()
            status.text = "Pairing…"
            async({ Client(url).pair(typed, Build.MODEL ?: "Android phone") }) { r ->
                r.onSuccess {
                    prefs.edit()
                        .putString("address", address.text.toString().trim())
                        .putString("token", it.getString("token"))
                        .putString("host", it.optString("host_name"))
                        .apply()
                    showTabs()
                }.onFailure {
                    status.text = when ((it as? ApiException)?.status) {
                        401, 400 -> "Wrong code. Check the code offbeat shows."
                        429 -> "Too many wrong codes. Wait a minute and try again."
                        else -> "Pairing failed: ${it.message}"
                    }
                }
            }
        }
        frame.removeAllViews()
        frame.addView(box)
    }

    private fun showTabs() {
        val url = baseUrlFor(prefs.getString("address", "") ?: "")
        val token = prefs.getString("token", null)
        if (url == null || token == null) return showConnect()
        val screen = RemoteScreen(this, Client(url, token), prefs.getString("host", "") ?: "")
        remote = screen
        val syncScreen = SyncScreen(this, Client(url, token))
        sync = syncScreen

        val content = FrameLayout(this)
        val tabs = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        val music = PlayerScreen(this)
        fun select(name: String) {
            screen.stop()
            music.stop()
            player = null
            screen.shown = name == "Remote"
            syncScreen.hide()
            content.removeAllViews()
            when (name) {
                "Remote" -> {
                    content.addView(screen.view)
                    if (resumed) screen.start()
                }
                "Sync" -> {
                    content.addView(syncScreen.view)
                    syncScreen.show()
                }
                "Player" -> {
                    player = music
                    content.addView(music.view)
                    if (resumed) music.start()
                }
                else -> content.addView(TextView(this).apply {
                    text = "$name: coming in a later version."
                    gravity = Gravity.CENTER
                })
            }
        }
        for (name in listOf("Remote", "Sync", "Player")) {
            tabs.addView(Button(this).apply {
                text = name
                setOnClickListener { select(name) }
            }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        }
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        root.addView(content, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        root.addView(tabs, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        frame.removeAllViews()
        frame.addView(root)
        select("Remote")
    }
}
