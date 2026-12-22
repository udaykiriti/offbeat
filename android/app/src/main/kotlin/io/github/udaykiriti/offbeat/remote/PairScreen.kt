package io.github.udaykiriti.offbeat.remote

import androidx.annotation.RequiresApi
import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.Looper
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
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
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
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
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
    var status by rememberSaveable { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    val ctx = LocalContext.current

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
                    target = Target(url, address, name.ifEmpty { "offbeat ${it.optString("version")}" })
                    status = ""
                } else status = "That is not offbeat, or a version this app does not know."
            }.onFailure { status = "No answer from $address: ${it.message}" }
            busy = false
        }
    }

    val t = target
    Screen(
        title = if (t != null) "Enter the code" else "Pair with offbeat",
        back = { status = ""; if (t != null) target = null else if (manual) manual = false else onCancel() },
    ) {
        Column(Modifier.fillMaxWidth().imePadding().verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            when {
                t != null -> CodeStep(t, busy) { code ->
                    busy = true
                    status = ""
                    scope.launch {
                        io { Client(t.url).pair(code, Build.MODEL ?: "Android phone") }.onSuccess {
                            val prefs = ctx.getSharedPreferences("offbeat", Context.MODE_PRIVATE)
                            // Another computer's library has other song ids: its sync index, lists and lyrics would mislabel plays and likes.
                            val before = prefs.getString("host", null)
                            if (before != null && before != it.optString("host_name")) forgetLibrary(ctx)
                            prefs.edit()
                                .putString("address", t.address)
                                .putString("token", it.getString("token"))
                                .putString("host", it.optString("host_name"))
                                .apply()
                            onPaired()
                        }.onFailure {
                            status = when ((it as? ApiException)?.status) {
                                401, 400 -> "Wrong code. Check the code offbeat shows."
                                429 -> "Too many wrong codes. Wait a minute and try again."
                                else -> "Pairing failed: ${it.message}"
                            }
                        }
                        busy = false
                    }
                }
                manual -> ManualStep(busy) { address ->
                    val url = baseUrlFor(address)
                    if (url == null) status = "Type the address offbeat shows, like 192.168.1.20:8642. " +
                        "Only home network addresses work (10.x, 172.16-31.x, 192.168.x)."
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
    DisposableEffect(Unit) {
        val finder = Finder(ctx) { found = it }
        finder.start()
        onDispose { finder.stop() }
    }
    LaunchedEffect(Unit) { delay(8000); waited = true }

    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 3.dp)
        Text("Looking for offbeat on this Wi-Fi…", style = MaterialTheme.typography.titleMedium)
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
                            !f.resolved -> "Looking it up…"
                            f.address == null -> "Not at a home network address, so this app will not use it."
                            f.version.isNotEmpty() -> "offbeat ${f.version} · ${f.address}"
                            else -> f.address
                        })
                        if (f.phone || f.party) Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            if (f.phone) Tag("Phone app on")
                            if (f.party) Tag("Party mode on")
                        }
                    }
                },
            )
        }
    }
    if (found.isEmpty() && waited) InfoCard(Ic.Computer, "No offbeat found yet",
        "• The phone and the computer must be on the same Wi-Fi.\n" +
            "• In offbeat, open Settings and switch on \"Phone app\".\n" +
            "• Your computer's firewall may block it — see the hint under Phone app in offbeat's Settings.",
        Modifier.padding(0.dp))
    Text("When it shows up, tap it, then type the code from \"Pair phone\" in offbeat's Settings.",
        style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    TextButton(onManual) { Text("Enter address instead") }
}

@Composable
private fun ManualStep(busy: Boolean, onConnect: (String) -> Unit) {
    val ctx = LocalContext.current
    var address by rememberSaveable { mutableStateOf(ctx.getSharedPreferences("offbeat", Context.MODE_PRIVATE).getString("address", "") ?: "") }
    Text("Type the address shown under \"Phone app\" in offbeat's Settings.", style = MaterialTheme.typography.bodyLarge)
    OutlinedTextField(address, { address = it }, Modifier.fillMaxWidth(), label = { Text("Address") },
        placeholder = { Text("192.168.1.20:8642") }, singleLine = true,
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Go),
        keyboardActions = KeyboardActions(onGo = { if (!busy) onConnect(address) }))
    Button({ onConnect(address) }, Modifier.fillMaxWidth(), enabled = !busy) { Text("Connect") }
}

@Suppress("DEPRECATION")  // the TextFieldState field has no decorationBox to draw six boxes with
@Composable
private fun CodeStep(t: Target, busy: Boolean, onPair: (String) -> Unit) {
    var code by rememberSaveable { mutableStateOf("") }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    Text(t.name, style = MaterialTheme.typography.titleLarge)
    Text("In offbeat, open Settings and press \"Pair phone\". Type the 6-digit code it shows.",
        style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
    BasicTextField(
        value = code,
        onValueChange = {
            code = it.filter(Char::isDigit).take(6)
            if (code.length == 6 && !busy) onPair(code)
        },
        modifier = Modifier.fillMaxWidth().focusRequester(focus).semantics { contentDescription = "6-digit code" },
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
    Button({ onPair(code) }, Modifier.fillMaxWidth(), enabled = code.length == 6 && !busy) { Text("Pair") }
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
