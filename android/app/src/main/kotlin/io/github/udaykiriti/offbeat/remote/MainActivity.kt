package io.github.udaykiriti.offbeat.remote

import android.app.Application
import android.content.Context
import android.content.SharedPreferences
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.StrictMode
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.ExperimentalSharedTransitionApi
import androidx.compose.animation.SharedTransitionLayout
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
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
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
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
import androidx.compose.ui.res.stringResource
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import io.github.udaykiriti.offbeat.remote.player.HistoryUpload
import io.github.udaykiriti.offbeat.remote.player.Library
import io.github.udaykiriti.offbeat.remote.player.MiniPlayer
import io.github.udaykiriti.offbeat.remote.player.PhoneNowPlaying
import io.github.udaykiriti.offbeat.remote.player.PlayerScreen
import io.github.udaykiriti.offbeat.remote.player.PlayerService
import io.github.udaykiriti.offbeat.remote.player.SavedQueue
import io.github.udaykiriti.offbeat.remote.player.Snap
import io.github.udaykiriti.offbeat.remote.player.coverPixels
import io.github.udaykiriti.offbeat.remote.player.musicPermission
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** Process-wide setup: the Wi-Fi rule for every request, and strict mode in debug builds. */
class OffbeatApp : Application() {
    override fun onCreate() {
        super.onCreate()
        if (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
            // Debug only: logs disk and network work on the main thread, and leaks, so they are found before a release.
            StrictMode.setThreadPolicy(StrictMode.ThreadPolicy.Builder().detectDiskReads().detectDiskWrites().detectNetwork()
                .penaltyLog().build())
            StrictMode.setVmPolicy(StrictMode.VmPolicy.Builder().detectLeakedClosableObjects().detectLeakedRegistrationObjects()
                .penaltyLog().build())
        }
        val app = applicationContext
        onHomeNetwork = { SyncService.onWifi(app) }
    }
}

/** Three tabs, always there: Remote (11), Sync (12) and Player (13). Pairing and Settings open over them. */
class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        setContent { Root() }
        HistoryUpload.sendSoon(this)
    }
}

fun linkFrom(prefs: SharedPreferences): Link? {
    val url = baseUrlFor(prefs.getString("address", "") ?: "") ?: return null  // home network addresses only
    val token = prefs.getString("token", null) ?: return null
    return Link(Client(url, token), prefs.getString("host", "") ?: "")
}

private enum class Tab(val label: Int) { REMOTE(R.string.tab_remote), SYNC(R.string.tab_sync), PLAYER(R.string.tab_player) }

private fun Tab.icon() = when (this) { Tab.REMOTE -> Ic.Remote; Tab.SYNC -> Ic.Sync; Tab.PLAYER -> Ic.Note }

/** Whether the phone is on Wi-Fi or cable, kept up to date while the screen is there. */
@Composable
private fun rememberOnWifi(): Boolean {
    val ctx = LocalContext.current
    var on by remember { mutableStateOf(SyncService.onWifi(ctx)) }
    DisposableEffect(ctx) {
        val cm = ctx.getSystemService(ConnectivityManager::class.java)
        val cb = object : ConnectivityManager.NetworkCallback() {
            override fun onCapabilitiesChanged(n: Network, caps: NetworkCapabilities) {
                on = caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
            }
            override fun onLost(n: Network) { on = SyncService.onWifi(ctx) }
        }
        cm.registerDefaultNetworkCallback(cb, Handler(Looper.getMainLooper()))
        onDispose { cm.unregisterNetworkCallback(cb) }
    }
    return on
}

/** Theme, first-run pages, then the app. */
@Composable
private fun Root() {
    val ctx = LocalContext.current
    val prefs = remember { ctx.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
    val store = remember { PrefsStore(prefs) }
    var settings by remember { mutableStateOf(Settings.read(store)) }
    var onboarding by rememberSaveable { mutableStateOf(Settings.showOnboarding(store)) }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val snap by produceState(Snap.now()) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (true) { value = Snap.now(); delay(250) }
        }
    }
    // Cover colours: the accent of the phone player's cover. The old one stays while the next is read.
    val mode = resolvedMode(settings.mode)
    val song = snap.song
    val cover by produceState<Int?>(null, song?.id, mode, settings.accent) {
        if (settings.accent != Accent.COVER || song == null) value = null
        else io { coverPixels(ctx, song)?.let { coverAccent(it, mode) } }.onSuccess { value = it }
    }
    OffbeatTheme(settings, cover) {
        Surface(Modifier.fillMaxSize()) {
            if (onboarding) Onboarding { Settings.onboarded(store); onboarding = false }
            else App(prefs, snap, settings) { settings = it; it.save(store) }
        }
    }
}

@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
private fun App(prefs: SharedPreferences, snap: Snap, settings: Settings, onSettings: (Settings) -> Unit) {
    val ctx = LocalContext.current
    var link by remember { mutableStateOf(linkFrom(prefs)) }
    var tab by rememberSaveable { mutableStateOf(Tab.REMOTE) }
    var pairing by rememberSaveable { mutableStateOf(false) }
    var settingsOpen by rememberSaveable { mutableStateOf(false) }
    var notice by remember { mutableStateOf("") }
    var playerOpen by rememberSaveable { mutableStateOf(false) }
    val snackbar = remember { SnackbarHostState() }
    val scope = rememberCoroutineScope()
    val onWifi = rememberOnWifi()
    val forget = { message: String ->
        prefs.edit().remove("token").remove("host").apply()
        link = null
        notice = message
    }
    val snack = { text: String -> scope.launch { snackbar.currentSnackbarData?.dismiss(); snackbar.showSnackbar(text) }; Unit }

    // Resume where you left off: the last queue, paused at its place, once music may be read.
    LaunchedEffect(Unit) {
        if (!settings.resume || PlayerService.instance != null) return@LaunchedEffect
        if (ctx.checkSelfPermission(musicPermission) != PackageManager.PERMISSION_GRANTED) return@LaunchedEffect
        io {
            val saved = SavedQueue.read(PlayerService.queueFile(ctx)) ?: return@io null
            SavedQueue.restore(saved, Library.songs(ctx).associateBy { it.id })?.let { saved to it }
        }.getOrNull()?.let { (saved, r) -> PlayerService.restore(ctx, r.first, r.second, saved) }
    }

    // Back on Sync or Player goes to Remote first, then leaves the app. Screens opened later take Back before this.
    BackHandler(tab != Tab.REMOTE && !pairing && !settingsOpen) { tab = Tab.REMOTE }

    SharedTransitionLayout {
        Box {
            Scaffold(
                contentWindowInsets = WindowInsets(0),  // each screen's app bar takes the status bar
                snackbarHost = { SnackbarHost(snackbar) },
                bottomBar = {
                    Column {
                        AnimatedVisibility(snap.song != null && !playerOpen, enter = fadeIn(), exit = fadeOut()) {
                            MiniPlayer(snap, this@SharedTransitionLayout, this) { playerOpen = true }
                        }
                        NavigationBar {
                            for (t in Tab.entries) NavigationBarItem(tab == t, { tab = t; pairing = false; settingsOpen = false },
                                { Icon(t.icon(), null) }, label = { Text(stringResource(t.label)) })
                        }
                    }
                },
            ) { padding ->
                CompositionLocalProvider(LocalOpenSettings provides { settingsOpen = true }) {
                    Column(Modifier.fillMaxSize().padding(padding)) {
                        val l = link
                        if (!onWifi && l != null && tab != Tab.PLAYER && !settingsOpen) OfflineBanner()
                        Box(Modifier.weight(1f)) {
                            when {
                                settingsOpen -> SettingsScreen(settings, onSettings, link, { settingsOpen = false }, forget, snack)
                                tab == Tab.PLAYER -> PlayerScreen(snap)
                                pairing -> PairFlow(onPaired = { pairing = false; notice = ""; link = linkFrom(prefs) }, onCancel = { pairing = false })
                                l == null -> Unpaired(tab, notice) { pairing = true }
                                tab == Tab.REMOTE -> RemoteScreen(l, !(playerOpen && snap.song != null), snack, forget)
                                else -> SyncScreen(l, forget)
                            }
                        }
                    }
                }
            }
            // The full player covers the tabs, which keep their place underneath. Closed with the song, so it does not
            // pop up by itself at the next one. The cover grows out of the mini player's.
            AnimatedVisibility(playerOpen && snap.song != null, enter = fadeIn() + slideInVertically { it / 4 },
                exit = fadeOut() + slideOutVertically { it / 4 }) {
                PhoneNowPlaying(snap, this@SharedTransitionLayout, this) { playerOpen = false }
            }
        }
    }
    LaunchedEffect(snap.song == null) { if (snap.song == null) playerOpen = false }
}

@Composable
private fun Unpaired(tab: Tab, notice: String, onPair: () -> Unit) {
    val remote = tab == Tab.REMOTE
    Screen(stringResource(if (remote) R.string.tab_remote else R.string.sync_title)) {
        InfoCard(Ic.Computer, stringResource(R.string.pair_title),
            (if (notice.isEmpty()) "" else "$notice\n\n") + stringResource(if (remote) R.string.pair_why_remote else R.string.pair_why_sync)) {
            Button(onPair) { Text(stringResource(R.string.pair)) }
        }
    }
}
