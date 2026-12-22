package io.github.udaykiriti.offbeat.remote

import android.content.Context
import android.content.SharedPreferences
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import io.github.udaykiriti.offbeat.remote.player.HistoryUpload
import io.github.udaykiriti.offbeat.remote.player.MiniPlayer
import io.github.udaykiriti.offbeat.remote.player.PhoneNowPlaying
import io.github.udaykiriti.offbeat.remote.player.PlayerScreen
import io.github.udaykiriti.offbeat.remote.player.Snap
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** Three tabs, always there: Remote (11), Sync (12) and Player (13). Pairing opens from Remote or Sync. */
class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        val app = applicationContext
        onHomeNetwork = { SyncService.onWifi(app) }
        setContent { OffbeatTheme { App() } }
        HistoryUpload.sendSoon(this)
    }
}

private fun linkFrom(prefs: SharedPreferences): Link? {
    val url = baseUrlFor(prefs.getString("address", "") ?: "") ?: return null  // home network addresses only
    val token = prefs.getString("token", null) ?: return null
    return Link(Client(url, token), prefs.getString("host", "") ?: "")
}

private val tabs = listOf("Remote" to Ic.Remote, "Sync" to Ic.Sync, "Player" to Ic.Note)

@Composable
private fun App() {
    val ctx = LocalContext.current
    val prefs = remember { ctx.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
    var link by remember { mutableStateOf(linkFrom(prefs)) }
    var tab by rememberSaveable { mutableStateOf("Remote") }
    var pairing by rememberSaveable { mutableStateOf(false) }
    var notice by remember { mutableStateOf("") }
    var playerOpen by rememberSaveable { mutableStateOf(false) }
    val snackbar = remember { SnackbarHostState() }
    val scope = rememberCoroutineScope()
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val snap by produceState(Snap.now()) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (true) { value = Snap.now(); delay(250) }
        }
    }
    val forget = { message: String ->
        prefs.edit().remove("token").remove("host").apply()
        link = null
        notice = message
    }
    val snack = { text: String -> scope.launch { snackbar.currentSnackbarData?.dismiss(); snackbar.showSnackbar(text) }; Unit }

    // Back on Sync or Player goes to Remote first, then leaves the app. Screens opened later take Back before this.
    BackHandler(tab != "Remote" && !pairing) { tab = "Remote" }

    Box { Scaffold(
        contentWindowInsets = WindowInsets(0),  // each screen's app bar takes the status bar
        snackbarHost = { SnackbarHost(snackbar) },
        bottomBar = {
            Column {
                MiniPlayer(snap) { playerOpen = true }
                NavigationBar {
                    for ((name, icon) in tabs) NavigationBarItem(tab == name, { tab = name; pairing = false },
                        { Icon(icon, null) }, label = { Text(name) })
                }
            }
        },
    ) { padding ->
        Box(Modifier.fillMaxSize().padding(padding)) {
            val l = link
            when {
                tab == "Player" -> PlayerScreen(snap)
                pairing -> PairFlow(onPaired = { pairing = false; notice = ""; link = linkFrom(prefs) }, onCancel = { pairing = false })
                l == null -> Unpaired(tab, notice) { pairing = true }
                tab == "Remote" -> RemoteScreen(l, !(playerOpen && snap.song != null), snack, forget)
                else -> SyncScreen(l, forget)
            }
        }
    }
    // The full player covers the tabs, which keep their place underneath. Closed with the song, so it does not
    // pop up by itself at the next one.
    if (playerOpen && snap.song != null) PhoneNowPlaying(snap) { playerOpen = false } }
    LaunchedEffect(snap.song == null) { if (snap.song == null) playerOpen = false }
}

@Composable
private fun Unpaired(tab: String, notice: String, onPair: () -> Unit) {
    Screen(if (tab == "Remote") "Remote" else "Copy to this phone") {
        InfoCard(Ic.Computer, "Pair with offbeat on your computer",
            (if (notice.isEmpty()) "" else "$notice\n\n") + if (tab == "Remote")
                "Then this phone shows what offbeat plays and controls it: play, skip, volume, the queue and search."
            else "Then this phone copies Liked songs and playlists from offbeat over Wi-Fi.") {
            Button(onPair) { Text("Pair") }
        }
    }
}
