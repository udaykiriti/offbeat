package io.github.udaykiriti.offbeat.remote.player

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import io.github.udaykiriti.offbeat.remote.Client
import io.github.udaykiriti.offbeat.remote.SyncIndex
import io.github.udaykiriti.offbeat.remote.baseUrlFor
import java.util.concurrent.atomic.AtomicBoolean

// Sends the phone's plays to offbeat when paired and on Wi-Fi, then takes offbeat's hearts. Called on app start; feature 12 calls it after a sync.
object HistoryUpload {
    private val busy = AtomicBoolean(false)

    fun sendSoon(ctx: Context) {
        val app = ctx.applicationContext
        if (!busy.compareAndSet(false, true)) return
        Thread {  // the settings are read here too: from MainActivity.onCreate the main thread must not wait on the disk
            try {
                val prefs = app.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
                val url = baseUrlFor(prefs.getString("address", "") ?: "") ?: return@Thread  // private addresses only
                val token = prefs.getString("token", null) ?: return@Thread
                val cm = app.getSystemService(ConnectivityManager::class.java)
                if (cm.getNetworkCapabilities(cm.activeNetwork)?.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) != true) return@Thread
                val asked = System.currentTimeMillis()
                // Local changes go up first, so offbeat's answer holds every one made before `asked`.
                if (HistorySender(url, token, HistoryFile(app)).sendAll())
                    runCatching { Likes(app).takeFromOffbeat(Client(url, token).likes(), SyncIndex.read(SyncIndex.file(app)), asked) }
            } finally {
                busy.set(false)
            }
        }.start()
    }
}
