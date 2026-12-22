package io.github.udaykiriti.offbeat.remote

import androidx.annotation.RequiresApi
import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ElevatedCard
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.listSaver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** Looks for `_offbeat._tcp` on the Wi-Fi from start() to stop(); [onChange] gets the list on the main thread. */
class Finder(ctx: Context, private val onChange: (List<Found>) -> Unit) {
    private val nsd = ctx.getSystemService(NsdManager::class.java)
    // Some Wi-Fi drivers drop multicast, and with it mDNS answers, unless an app holds this lock.
    private val lock = ctx.applicationContext.getSystemService(WifiManager::class.java).createMulticastLock("offbeat")
        .apply { setReferenceCounted(false) }
    private val main = Handler(Looper.getMainLooper())
    private var found = listOf<Found>()
    private val waiting = ArrayDeque<NsdServiceInfo>()  // before Android 14 only one resolve may run at a time
    private var resolving = false
    private var retries = 0
    private var stopped = false
    private val watching = mutableListOf<Any>()        // NsdManager.ServiceInfoCallback on Android 14 and later

    private val discovery = object : NsdManager.DiscoveryListener {
        override fun onServiceFound(info: NsdServiceInfo) { main.post { found(info) } }
        override fun onServiceLost(info: NsdServiceInfo) { main.post { update(found.filter { it.name != info.serviceName }) } }
        override fun onDiscoveryStarted(type: String) {}
        override fun onDiscoveryStopped(type: String) {}
        override fun onStartDiscoveryFailed(type: String, error: Int) {}
        override fun onStopDiscoveryFailed(type: String, error: Int) {}
    }

    fun start() {
        lock.acquire()
        nsd.discoverServices(SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, discovery)
    }

    fun stop() {
        stopped = true
        runCatching { nsd.stopServiceDiscovery(discovery) }
        if (Build.VERSION.SDK_INT >= 34) unwatch()
        lock.release()
    }

    private fun update(list: List<Found>) {
        found = list
        if (!stopped) onChange(list)
    }

    private fun found(info: NsdServiceInfo) {
        if (stopped || found.any { it.name == info.serviceName }) return
        update(found.with(Found(info.serviceName)))
        if (Build.VERSION.SDK_INT >= 34) watch(info) else { waiting += info; next() }
    }

    private fun resolved(info: NsdServiceInfo, hosts: List<String>) {
        if (stopped) return
        val f = foundFrom(info.serviceName, hosts, info.port, txtText(info.attributes))
        update(if (f == null) found.filter { it.name != info.serviceName } else found.with(f))  // not offbeat after all
    }

    @Suppress("DEPRECATION")
    private fun next() {
        if (resolving || stopped) return
        val info = waiting.removeFirstOrNull() ?: return
        resolving = true
        nsd.resolveService(info, object : NsdManager.ResolveListener {
            override fun onResolveFailed(i: NsdServiceInfo, error: Int) {
                main.post {
                    resolving = false
                    // Another app's (or a left screen's) resolve still runs: try again shortly, a few times.
                    if (error == NsdManager.FAILURE_ALREADY_ACTIVE && retries++ < 10) { waiting.addFirst(info); main.postDelayed(::next, 500) }
                    else next()
                }
            }
            override fun onServiceResolved(i: NsdServiceInfo) {
                main.post { resolving = false; resolved(i, listOfNotNull(i.host?.hostAddress)); next() }
            }
        })
    }

    @RequiresApi(34)
    private fun watch(info: NsdServiceInfo) {
        val cb = object : NsdManager.ServiceInfoCallback {
            override fun onServiceInfoCallbackRegistrationFailed(error: Int) {}
            override fun onServiceUpdated(i: NsdServiceInfo) = resolved(i, i.hostAddresses.mapNotNull { it.hostAddress })
            override fun onServiceLost() {}
            override fun onServiceInfoCallbackUnregistered() {}
        }
        watching += cb
        nsd.registerServiceInfoCallback(info, { main.post(it) }, cb)
    }

    @RequiresApi(34)
    private fun unwatch() {
        for (cb in watching) runCatching { nsd.unregisterServiceInfoCallback(cb as NsdManager.ServiceInfoCallback) }
    }
}

/**
 * The computer this phone paired with, at the address it is announced at now: after DHCP gave it a new one, or it
 * woke up on another Wi-Fi. Looks for its name for at most [ms]; the new address must be a home one, answer as offbeat
 * and take this phone's token (another computer would not). Saves it and returns its base URL; null when not found
 * or unchanged. Blocking: not on the main thread.
 */
fun rediscover(ctx: Context, ms: Long = 6000): String? {
    val prefs = ctx.applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
    val host = prefs.getString("host", "") ?: ""
    val token = prefs.getString("token", null) ?: return null
    val old = prefs.getString("address", "")
    val found = java.util.concurrent.LinkedBlockingQueue<String>()
    val main = Handler(Looper.getMainLooper())
    val finder = Finder(ctx) { list -> list.filter { it.address != null && it.address != old && isOffbeatOn(it.name, host) }.forEach { found.offer(it.address) } }
    main.post { finder.start() }
    try {
        val end = SystemClock.elapsedRealtime() + ms
        while (true) {
            val address = found.poll(maxOf(1, end - SystemClock.elapsedRealtime()), java.util.concurrent.TimeUnit.MILLISECONDS) ?: return null
            val url = baseUrlFor(address) ?: continue
            if (runCatching { check(Client(url).hello().optString("app") == "offbeat"); Client(url, token).likes() }.isSuccess) {
                prefs.edit().putString("address", address).apply()
                return url
            }
        }
    } finally {
        main.post { finder.stop() }
    }
}

private class Target(val url: String, val address: String, val name: String)

private val targetSaver = listSaver<Target?, String>(
    save = { t -> if (t == null) emptyList() else listOf(t.address, t.name) },
    restore = { l -> if (l.size < 2) null else baseUrlFor(l[0])?.let { Target(it, l[0], l[1]) } },
)

/**
 * Pairing: offbeats found on the Wi-Fi (or a typed address), then the 6-digit code from offbeat's Settings.
 * [onPaired] after the token is saved; [onCancel] on Back.
 */
@Composable
fun PairFlow(onPaired: () -> Unit, onCancel: () -> Unit) {
    // Saved, so turning the phone keeps the step and the code typed so far.
    var manual by rememberSaveable { mutableStateOf(false) }
    var target by rememberSaveable(stateSaver = targetSaver) { mutableStateOf<Target?>(null) }
    var status by rememberSaveable { mutableStateOf("") }  // already in words, from the resources
    var busy by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    val ctx = LocalContext.current
    val res = LocalResources.current

    BackHandler {
        status = ""
        when {
            target != null -> target = null
            manual -> manual = false
            else -> onCancel()
        }
    }

    // Asks /api/hello whether [url] really is offbeat before asking for the code.
    fun check(url: String, address: String, name: String) {
        busy = true
        status = ""
        scope.launch {
            io { Client(url).hello() }.onSuccess {
                if (it.optString("app") == "offbeat" && it.optInt("api") == 1) {
                    target = Target(url, address, name.ifEmpty { res.getString(R.string.offbeat_version, it.optString("version")) })
                    status = ""
                } else status = res.getString(R.string.pair_not_offbeat)
            }.onFailure { status = res.getString(R.string.pair_no_answer, address, res.getString(problemOf(it).words())) }
            busy = false
        }
    }

    val t = target
    Screen(
        title = stringResource(if (t != null) R.string.code_title else R.string.pair_title_short),
        back = { status = ""; if (t != null) target = null else if (manual) manual = false else onCancel() },
    ) {
        Column(Modifier.fillMaxWidth().imePadding().verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            when {
                t != null -> CodeStep(t, busy) { code ->
                    busy = true
                    status = ""
                    scope.launch {
                        val prefs = ctx.applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
                        io {
                            val r = Client(t.url).pair(code, Build.MODEL ?: res.getString(R.string.android_phone))
                            // Another computer's library has other song ids: its sync index, lists and lyrics would mislabel plays and likes.
                            val before = prefs.getString("host", null)
                            if (before != null && before != r.optString("host_name")) forgetLibrary(ctx)
                            r
                        }.onSuccess {
                            prefs.edit()
                                .putString("address", t.address)
                                .putString("token", it.getString("token"))
                                .putString("host", it.optString("host_name"))
                                .apply()
                            onPaired()
                        }.onFailure {
                            status = when ((it as? ApiException)?.status) {
                                401, 400 -> res.getString(R.string.pair_wrong_code)
                                429 -> res.getString(R.string.pair_too_many)
                                else -> res.getString(R.string.pair_failed, res.getString(problemOf(it).words()))
                            }
                        }
                        busy = false
                    }
                }
                manual -> ManualStep(busy) { address ->
                    val url = baseUrlFor(address)
                    if (url == null) status = res.getString(R.string.pair_bad_address)
                    else check(url, address.trim(), "")
                }
                else -> FindStep(busy, onManual = { status = ""; manual = true }) { f ->
                    val address = f.address ?: return@FindStep
                    check(baseUrlFor(address) ?: return@FindStep, address, f.name)
                }
            }
            if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
            if (status.isNotEmpty()) Text(status, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
        }
    }
}


@Composable
private fun FindStep(busy: Boolean, onManual: () -> Unit, onPick: (Found) -> Unit) {
    val ctx = LocalContext.current
    var found by remember { mutableStateOf(listOf<Found>()) }
    var waited by remember { mutableStateOf(false) }
    var round by remember { mutableIntStateOf(0) }  // Look again starts a new search
    DisposableEffect(round) {
        val finder = Finder(ctx) { found = it }
        finder.start()
        onDispose { finder.stop() }
    }
    LaunchedEffect(round) { waited = false; delay(8000); waited = true }

    // The look of the app's empty states: an icon in a soft circle, then the words; a spinner while it looks.
    val looking = !waited || found.isNotEmpty()
    Row(Modifier.padding(vertical = Space.s), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Space.m)) {
        Surface(Modifier.size(56.dp), CircleShape, MaterialTheme.colorScheme.primaryContainer) {
            Box(contentAlignment = Alignment.Center) {
                if (looking) CircularProgressIndicator(Modifier.size(32.dp), strokeWidth = 3.dp)
                else Icon(Ic.Computer, null, Modifier.size(28.dp), tint = MaterialTheme.colorScheme.primary)
            }
        }
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(Space.xs)) {
            Text(stringResource(R.string.finding), style = MaterialTheme.typography.titleMedium)
            Text(stringResource(R.string.found_hint), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
    for (f in found) {
        val usable = f.address != null && !busy
        ElevatedCard(onClick = { onPick(f) }, enabled = usable, modifier = Modifier.fillMaxWidth()) {
            ListItem(
                colors = ListItemDefaults.colors(containerColor = androidx.compose.ui.graphics.Color.Transparent),
                leadingContent = { Icon(Ic.Computer, null, tint = MaterialTheme.colorScheme.primary) },
                headlineContent = { Text(f.name, style = MaterialTheme.typography.titleMedium) },
                supportingContent = {
                    Column {
                        Text(when {
                            !f.resolved -> stringResource(R.string.found_resolving)
                            f.address == null -> stringResource(R.string.found_not_home)
                            f.version.isNotEmpty() -> stringResource(R.string.found_version, f.version, f.address)
                            else -> f.address
                        })
                        if (f.phone || f.party) Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            if (f.phone) Tag(stringResource(R.string.tag_phone))
                            if (f.party) Tag(stringResource(R.string.tag_party))
                        }
                    }
                },
            )
        }
    }
    if (found.isEmpty() && waited) InfoCard(Ic.Computer, stringResource(R.string.empty_computer), stringResource(R.string.empty_computer_hints),
        Modifier.padding(0.dp)) {
        Button({ round++ }) { Text(stringResource(R.string.look_again)) }
    }
    OutlinedButton(onManual, Modifier.fillMaxWidth().heightIn(min = 48.dp)) { Text(stringResource(R.string.enter_address)) }
}

@Composable
private fun ManualStep(busy: Boolean, onConnect: (String) -> Unit) {
    val ctx = LocalContext.current
    var address by rememberSaveable { mutableStateOf(ctx.applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE).getString("address", "") ?: "") }
    Text(stringResource(R.string.address_hint), style = MaterialTheme.typography.bodyLarge)
    OutlinedTextField(address, { address = it }, Modifier.fillMaxWidth(), label = { Text(stringResource(R.string.address)) },
        placeholder = { Text(stringResource(R.string.address_example)) }, singleLine = true,
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Go),
        keyboardActions = KeyboardActions(onGo = { if (!busy) onConnect(address) }))
    Button({ onConnect(address) }, Modifier.fillMaxWidth(), enabled = !busy) { Text(stringResource(R.string.connect)) }
}

@Suppress("DEPRECATION")  // the TextFieldState field has no decorationBox to draw six boxes with
@Composable
private fun CodeStep(t: Target, busy: Boolean, onPair: (String) -> Unit) {
    var code by rememberSaveable { mutableStateOf("") }
    val focus = remember { FocusRequester() }
    val codeLabel = stringResource(R.string.code_label)
    val typed = pluralStringResource(R.plurals.code_typed, code.length, code.length)
    LaunchedEffect(Unit) { focus.requestFocus() }
    Text(t.name, style = MaterialTheme.typography.titleLarge)
    Text(stringResource(R.string.code_hint),
        style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
    BasicTextField(
        value = code,
        onValueChange = {
            code = it.filter(Char::isDigit).take(6)
            if (code.length == 6 && !busy) onPair(code)
        },
        modifier = Modifier.fillMaxWidth().focusRequester(focus).semantics {
            contentDescription = codeLabel
            stateDescription = typed
        },
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.NumberPassword, imeAction = ImeAction.Done),
        keyboardActions = KeyboardActions(onDone = { if (code.length == 6 && !busy) onPair(code) }),
        singleLine = true,
        decorationBox = { inner ->
            Box { Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp)) {
                for (i in 0 until 6) {
                    val active = i == code.length
                    Box(Modifier.weight(1f).heightIn(min = 64.dp)
                        .border(if (active) 2.dp else 1.dp,
                            if (active) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outline,
                            RoundedCornerShape(12.dp)), Alignment.Center) {
                        Text(code.getOrNull(i)?.toString() ?: "", style = MaterialTheme.typography.headlineMedium,
                            modifier = Modifier.padding(vertical = 8.dp))
                    }
                }
            }
            Box(Modifier.alpha(0f).size(1.dp)) { inner() } }  // the field itself stays for the keyboard; the boxes show it
        },
    )
    Button({ onPair(code) }, Modifier.fillMaxWidth(), enabled = code.length == 6 && !busy) { Text(stringResource(R.string.pair)) }
}

@Composable
private fun Tag(text: String) {
    androidx.compose.material3.Surface(Modifier.padding(top = 6.dp), RoundedCornerShape(8.dp), MaterialTheme.colorScheme.secondaryContainer) {
        Text(text, Modifier.padding(horizontal = 8.dp, vertical = 2.dp), style = MaterialTheme.typography.labelMedium)
    }
}

/** Drops what belongs to one offbeat library: the song index, the synced lists and the lyrics. */
fun forgetLibrary(ctx: Context) {
    SyncIndex.file(ctx).delete()
    SyncIndex.listsFile(ctx).delete()
    java.io.File(ctx.filesDir, "lyrics").deleteRecursively()
}
