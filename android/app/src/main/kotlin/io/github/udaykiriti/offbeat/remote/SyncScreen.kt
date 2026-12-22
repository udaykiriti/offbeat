package io.github.udaykiriti.offbeat.remote

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.view.View
import android.widget.Button
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/** Feature 12: tick Liked songs and playlists, then "Sync now" copies them into the phone's Music/ folder. */
class SyncScreen(private val act: MainActivity, private val client: Client) {
    private val prefs = act.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
    private val lists = LinearLayout(act).apply { orientation = LinearLayout.VERTICAL }
    private val status = TextView(act)
    private val syncNow = Button(act).apply { text = "Sync now" }
    private val cancel = Button(act).apply { text = "Cancel" }
    private val boxes = mutableListOf<CheckBox>()
    val view: View

    init {
        val box = LinearLayout(act).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(act.dp(16), act.dp(16), act.dp(16), act.dp(16))
        }
        box.addView(TextView(act).apply { text = "Copy to this phone"; textSize = 20f })
        box.addView(TextView(act).apply {
            text = "Songs go to Music/Artist/Album, with a playlist file for each list, as offbeat's " +
                "\"Send to phone\" does over USB. Songs already there are skipped. Nothing is ever deleted. Wi-Fi only."
        })
        box.addView(lists)
        box.addView(syncNow)
        box.addView(cancel)
        box.addView(status)
        view = ScrollView(act).apply { addView(box) }
        syncNow.setOnClickListener { start() }
        cancel.setOnClickListener { act.startService(Intent(act, SyncService::class.java).setAction(SyncService.CANCEL)) }
    }

    fun show() {
        SyncService.onChange = ::update
        update()
        if (boxes.isEmpty()) load()
    }

    fun hide() {
        SyncService.onChange = null
    }

    private fun update() {
        syncNow.isEnabled = !SyncService.running && boxes.isNotEmpty()
        cancel.visibility = if (SyncService.running) View.VISIBLE else View.GONE
        if (SyncService.line.isNotEmpty()) status.text = SyncService.line
    }

    private fun load() {
        status.text = "Asking offbeat for its lists…"
        act.async({ client.syncCatalog() }) { r ->
            r.onSuccess { c ->
                val chosen = prefs.getStringSet("sync_chosen", setOf(LIKED))!!
                lists.removeAllViews()
                boxes.clear()
                for (l in c.lists) {
                    val b = CheckBox(act).apply {
                        text = "${l.name} (${l.ids.size})"
                        tag = l.name
                        isChecked = l.name in chosen
                    }
                    boxes += b
                    lists.addView(b)
                }
                status.text = SyncService.line
                update()
            }.onFailure {
                if ((it as? ApiException)?.needsPairing == true) act.forget("offbeat no longer knows this phone. Pair it again.")
                else status.text = "Could not get the lists: ${it.message}"
            }
        }
    }

    private fun start() {
        val chosen = boxes.filter { it.isChecked }.map { it.tag as String }
        if (chosen.isEmpty()) return run { status.text = "Tick at least one list." }
        if (!SyncService.onWifi(act)) return run { status.text = "Sync works only on Wi-Fi." }
        val ask = buildList {
            if (Build.VERSION.SDK_INT < 29) add(Manifest.permission.WRITE_EXTERNAL_STORAGE)
            if (Build.VERSION.SDK_INT >= 33) add(Manifest.permission.POST_NOTIFICATIONS)
        }.filter { act.checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        // The notification is optional; on Android 8 and 9 writing to Music/ is not.
        if (Build.VERSION.SDK_INT < 29 && Manifest.permission.WRITE_EXTERNAL_STORAGE in ask) {
            act.requestPermissions(ask.toTypedArray(), 12)
            status.text = "Allow storage so songs can go to Music/, then tap Sync now again."
            return
        }
        if (ask.isNotEmpty() && !prefs.getBoolean("asked_notify", false)) {
            prefs.edit().putBoolean("asked_notify", true).apply()
            act.requestPermissions(ask.toTypedArray(), 12)
        }
        prefs.edit().putStringSet("sync_chosen", chosen.toSet()).apply()
        act.startForegroundService(Intent(act, SyncService::class.java).putExtra(SyncService.LISTS, chosen.toTypedArray()))
        status.text = "Starting…"
        syncNow.isEnabled = false
    }
}
