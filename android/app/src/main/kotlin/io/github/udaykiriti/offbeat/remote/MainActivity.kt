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
import android.net.http.HttpResponseCache
import android.os.StrictMode
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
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
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Home
import androidx.compose.ui.Alignment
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
import io.github.udaykiriti.offbeat.remote.player.rememberMusicState
import io.github.udaykiriti.offbeat.remote.player.MusicTab
import io.github.udaykiriti.offbeat.remote.player.Shelf
import io.github.udaykiriti.offbeat.remote.player.rememberSongCover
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
        CrashLog.install(this)
        if (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
            // Debug only: logs disk and network work on the main thread, and leaks, so they are found before a release.
            StrictMode.setThreadPolicy(StrictMode.ThreadPolicy.Builder().detectDiskReads().detectDiskWrites().detectNetwork()
                .penaltyLog().build())
            StrictMode.setVmPolicy(StrictMode.VmPolicy.Builder().detectLeakedClosableObjects().detectLeakedRegistrationObjects()
                .penaltyLog().build())
        }
        val app = applicationContext
        onHomeNetwork = { SyncService.onWifi(app) }
        // Covers come through it: one already here is asked for with If-None-Match, and offbeat answers 304 without it.
        Thread { runCatching { HttpResponseCache.install(java.io.File(cacheDir, "http"), 16L shl 20) } }.start()
        // Settings and hearts are read on the first frame: load them now on another thread, so the main one never waits on the disk.
        Thread { for (name in listOf("offbeat", "likes", "like-times")) app.getSharedPreferences(name, MODE_PRIVATE).all }.start()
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

private enum class Tab(val label: Int) { HOME(R.string.tab_home), LIBRARY(R.string.tab_library), REMOTE(R.string.tab_remote), SYNC(R.string.tab_sync) }

private fun Tab.icon() = when (this) { Tab.HOME -> Icons.Filled.Home; Tab.LIBRARY -> Ic.Library; Tab.REMOTE -> Ic.Remote; Tab.SYNC -> Ic.Sync }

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
    val prefs = remember { ctx.applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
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
            else App(prefs, snap, settings) { settings = it; it.save(store); PlayerService.instance?.volumeChanged() }
        }
    }
}

@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
private fun App(prefs: SharedPreferences, snap: Snap, settings: Settings, onSettings: (Settings) -> Unit) {
    val ctx = LocalContext.current
    var link by remember { mutableStateOf(linkFrom(prefs)) }
    var tab by rememberSaveable { mutableStateOf(Tab.HOME) }
    var pairing by rememberSaveable { mutableStateOf(false) }
    var settingsOpen by rememberSaveable { mutableStateOf(false) }
    var notice by remember { mutableStateOf("") }
    var playerOpen by rememberSaveable { mutableStateOf(false) }
    var homeStack by rememberSaveable { mutableStateOf(listOf<String>()) }
    var libStack by rememberSaveable { mutableStateOf(listOf<String>()) }
    var shelf by rememberSaveable { mutableStateOf(Shelf.SONGS) }
    val music = rememberMusicState()
    val snackbar = remember { SnackbarHostState() }
    val scope = rememberCoroutineScope()
    val onWifi = rememberOnWifi()
    val forget = { message: String ->
        prefs.edit().remove("token").remove("host").apply()
        link = null
        notice = message
    }
    val snack = { text: String -> scope.launch { snackbar.currentSnackbarData?.dismiss(); snackbar.showSnackbar(text) }; Unit }
    // The playing song's cover and its colour, shared by the mini player and the full one.
    val image = rememberSongCover(snap.song, 1024)
    val tint = rememberTint(image)

    // Resume where you left off: the last queue, paused at its place, once music may be read.
    LaunchedEffect(Unit) {
        if (!settings.resume || PlayerService.instance != null) return@LaunchedEffect
        if (ctx.checkSelfPermission(musicPermission) != PackageManager.PERMISSION_GRANTED) return@LaunchedEffect
        io {
            val saved = SavedQueue.read(PlayerService.queueFile(ctx)) ?: return@io null
            SavedQueue.restore(saved, Library.songs(ctx).associateBy { it.id })?.let { saved to it }
        }.getOrNull()?.let { (saved, r) -> PlayerService.restore(ctx, r.first, r.second, saved) }
    }
    // Back on another tab goes Home first, then leaves the app. Screens opened later take Back before this.
    BackHandler(tab != Tab.HOME && !pairing && !settingsOpen) { tab = Tab.HOME }

    // The mini player slides up when a song starts; when the full player folds into it, the shared cover does the moving.
    var fromPlayer by remember { mutableStateOf(false) }
    LaunchedEffect(playerOpen, snap.song == null) { if (playerOpen) fromPlayer = true else if (snap.song == null) fromPlayer = false }
    val motion = LocalMotion.current
    SharedTransitionLayout { CompositionLocalProvider(LocalBeat provides rememberBeat(snap.playing && motion)) {
        Box {
            Scaffold(
                contentWindowInsets = WindowInsets(0),  // each screen's app bar takes the status bar
                snackbarHost = { SnackbarHost(snackbar) },
                bottomBar = {
                    Column {
                        AnimatedVisibility(snap.song != null && !playerOpen,
                            enter = if (!motion) EnterTransition.None else if (fromPlayer) fadeIn() else slideInVertically { it } + fadeIn(),
                            exit = if (!motion) ExitTransition.None else if (playerOpen) fadeOut() else slideOutVertically { it } + fadeOut()) {
                            MiniPlayer(snap, image, tint, this@SharedTransitionLayout, this) { playerOpen = true }
                        }
                        NavigationBar {
                            for (t in Tab.entries) NavigationBarItem(tab == t, {
                                // A second tap on the tab you are on goes back to its top.
                                if (tab == t) { if (t == Tab.HOME) homeStack = emptyList() else if (t == Tab.LIBRARY) libStack = emptyList() }
                                tab = t; pairing = false; settingsOpen = false
                            }, { Icon(t.icon(), null) }, label = { Text(stringResource(t.label)) })
                        }
                    }
                },
            ) { padding ->
                CompositionLocalProvider(LocalOpenSettings provides { settingsOpen = true }) {
                    Column(Modifier.fillMaxSize().padding(padding)) {
                        val l = link
                        if (!onWifi && l != null && (tab == Tab.REMOTE || tab == Tab.SYNC) && !settingsOpen) OfflineBanner()
                        Box(Modifier.weight(1f)) {
                            when {
                                settingsOpen -> BackPage({ settingsOpen = false }) {
                                    SettingsScreen(settings, onSettings, link, { settingsOpen = false }, forget, snack)
                                }
                                tab == Tab.HOME -> MusicTab(true, music, snap, homeStack, { homeStack = it }, shelf, { shelf = it }) {
                                    shelf = it; libStack = emptyList(); tab = Tab.LIBRARY
                                }
                                tab == Tab.LIBRARY -> MusicTab(false, music, snap, libStack, { libStack = it }, shelf, { shelf = it }) { shelf = it }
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
            AnimatedVisibility(playerOpen && snap.song != null,
                enter = if (motion) fadeIn() + slideInVertically { it / 4 } else EnterTransition.None,
                exit = if (motion) fadeOut() + slideOutVertically { it / 4 } else ExitTransition.None) {
                PhoneNowPlaying(snap, image, tint, this@SharedTransitionLayout, this, settings, onSettings) { playerOpen = false }
            }
        }
    } }
    LaunchedEffect(snap.song == null) { if (snap.song == null) playerOpen = false }
}

@Composable
private fun Unpaired(tab: Tab, notice: String, onPair: () -> Unit) {
    val remote = tab == Tab.REMOTE
    Screen(stringResource(if (remote) R.string.tab_remote else R.string.tab_sync)) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()), Arrangement.Center, Alignment.CenterHorizontally) {
            EmptyState(if (remote) Ic.Remote else Ic.Sync,
                (if (notice.isEmpty()) "" else "$notice\n\n") + stringResource(if (remote) R.string.pair_why_remote else R.string.pair_why_sync),
                title = stringResource(R.string.pair_title), action = stringResource(R.string.pair), onAction = onPair)
        }
    }
}
