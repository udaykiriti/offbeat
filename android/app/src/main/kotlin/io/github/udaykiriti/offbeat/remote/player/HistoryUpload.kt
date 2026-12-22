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
        val prefs = app.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
        val url = baseUrlFor(prefs.getString("address", "") ?: "") ?: return  // private addresses only
        val token = prefs.getString("token", null) ?: return
        val cm = app.getSystemService(ConnectivityManager::class.java)
        val wifi = cm.getNetworkCapabilities(cm.activeNetwork)?.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) == true
        if (!wifi || !busy.compareAndSet(false, true)) return
        Thread {
            try {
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
