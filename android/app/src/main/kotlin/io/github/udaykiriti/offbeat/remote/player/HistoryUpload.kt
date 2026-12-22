package io.github.udaykiriti.offbeat.remote.player

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import io.github.udaykiriti.offbeat.remote.baseUrlFor
import java.util.concurrent.atomic.AtomicBoolean

// Sends the phone's plays to offbeat when paired and on Wi-Fi. Called on app start; feature 12 calls it after a sync.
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
        Thread { try { HistorySender(url, token, HistoryFile(app)).sendAll() } finally { busy.set(false) } }.start()
    }
}
