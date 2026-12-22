package io.github.udaykiriti.offbeat.remote

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.text.format.Formatter
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp

/** Feature 12: tick Liked songs and playlists, then "Sync now" copies them into the phone's Music/ folder. */
@Composable
fun SyncScreen(link: Link, onForget: (String) -> Unit) {
    val ctx = LocalContext.current
    val prefs = remember { ctx.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
    var catalog by remember { mutableStateOf<Catalog?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var message by remember { mutableStateOf("") }
    var chosen by remember { mutableStateOf(prefs.getStringSet("sync_chosen", setOf(LIKED))!!.toSet()) }
    var running by remember { mutableStateOf(SyncService.running) }
    var line by remember { mutableStateOf(SyncService.line) }
    var progress by remember { mutableStateOf(SyncService.progress) }
    var explain by remember { mutableStateOf<String?>(null) }  // the permission to explain before asking

    DisposableEffect(Unit) {
        SyncService.onChange = { running = SyncService.running; line = SyncService.line; progress = SyncService.progress }
        onDispose { SyncService.onChange = null }
    }
    LaunchedEffect(link, reload) {
        message = "Asking offbeat for its lists…"
        io { link.client.syncCatalog() }.onSuccess { catalog = it; message = "" }.onFailure {
            if ((it as? ApiException)?.needsPairing == true) onForget("offbeat no longer knows this phone. Pair it again.")
            else message = "Could not get the lists: ${it.message}"
        }
    }

    fun start() {
        val names = catalog?.lists.orEmpty().map { it.name }.filter { it in chosen }
        prefs.edit().putStringSet("sync_chosen", names.toSet()).apply()
        ctx.startForegroundService(Intent(ctx, SyncService::class.java).putExtra(SyncService.LISTS, names.toTypedArray()))
        line = "Starting…"
        running = true
    }
    val askStorage = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        if (ok) start() else message = "Without storage access songs cannot go to Music/."
    }
    val askNotify = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { start() }  // optional
    fun granted(p: String) = ctx.checkSelfPermission(p) == PackageManager.PERMISSION_GRANTED
    fun syncNow() {
        message = ""
        if (!SyncService.onWifi(ctx)) return run { message = "Sync works only on Wi-Fi." }
        // On Android 8 and 9 writing to Music/ needs storage access; the notification is optional and asked once.
        if (Build.VERSION.SDK_INT < 29 && !granted(Manifest.permission.WRITE_EXTERNAL_STORAGE)) explain = Manifest.permission.WRITE_EXTERNAL_STORAGE
        else if (Build.VERSION.SDK_INT >= 33 && !granted(Manifest.permission.POST_NOTIFICATIONS) && !prefs.getBoolean("asked_notify", false))
            explain = Manifest.permission.POST_NOTIFICATIONS
        else start()
    }

    explain?.let { p ->
        val storage = p == Manifest.permission.WRITE_EXTERNAL_STORAGE
        AlertDialog(
            onDismissRequest = { explain = null },
            title = { Text(if (storage) "Allow storage" else "Show sync progress?") },
            text = {
                Text(if (storage) "Songs are copied into the Music folder on this phone. Android asks you to allow storage for that. Nothing is ever deleted."
                else "Sync runs in the background. A notification shows how far it got and has Cancel. You can say no; sync works either way.")
            },
            confirmButton = {
                TextButton({
                    explain = null
                    if (storage) askStorage.launch(p) else { prefs.edit().putBoolean("asked_notify", true).apply(); askNotify.launch(p) }
                }) { Text("Continue") }
            },
            dismissButton = {
                TextButton({
                    explain = null
                    if (!storage) { prefs.edit().putBoolean("asked_notify", true).apply(); start() }
                }) { Text("Not now") }
            },
        )
    }

    Screen("Copy to this phone", actions = {
        IconButton({ reload++ }) { Icon(Icons.Filled.Refresh, "Reload the lists") }
    }) {
        val c = catalog
        val picked = c?.lists.orEmpty().filter { it.name in chosen }.flatMap { it.ids }.toSet().mapNotNull { c?.songs?.get(it) }
        LazyColumn(Modifier.weight(1f), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            item {
                Text("Songs go to Music/Artist/Album with a playlist file for each list, as offbeat's \"Send to phone\" " +
                    "does over USB. Songs already there are skipped and nothing is ever deleted. Wi-Fi only.",
                    style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            if (running) item {
                Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.primaryContainer)) {
                    Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text("Syncing", style = MaterialTheme.typography.titleMedium)
                        Text(line)
                        val p = progress
                        if (p != null) LinearProgressIndicator({ p }, Modifier.fillMaxWidth()) else LinearProgressIndicator(Modifier.fillMaxWidth())
                        OutlinedButton({ ctx.startService(Intent(ctx, SyncService::class.java).setAction(SyncService.CANCEL)) },
                            Modifier.align(Alignment.End)) { Text("Cancel") }
                    }
                }
            } else if (line.isNotEmpty()) item {
                Card { Text(line, Modifier.padding(16.dp)) }
            }
            if (message.isNotEmpty()) item { Text(message, color = MaterialTheme.colorScheme.error) }
            items(c?.lists.orEmpty()) { l ->
                val on = l.name in chosen
                val bytes = l.ids.toSet().sumOf { c?.songs?.get(it)?.size ?: 0L }
                Card(
                    onClick = { chosen = if (on) chosen - l.name else chosen + l.name },
                    colors = if (on) CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.secondaryContainer) else CardDefaults.cardColors(),
                ) {
                    Row(Modifier.fillMaxWidth().heightIn(min = 64.dp).padding(horizontal = 16.dp, vertical = 8.dp),
                        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                        Icon(if (l.name == LIKED) Icons.Filled.Favorite else Ic.QueueMusic, null, tint = MaterialTheme.colorScheme.primary)
                        Column(Modifier.weight(1f)) {
                            Text(l.name, style = MaterialTheme.typography.titleMedium)
                            Text("${l.ids.size} songs · ${Formatter.formatShortFileSize(ctx, bytes)}",
                                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                        Checkbox(on, null)  // the whole card toggles; this only shows it
                    }
                }
            }
        }
        Button(::syncNow, Modifier.fillMaxWidth().padding(16.dp).heightIn(min = 56.dp), enabled = !running && picked.isNotEmpty()) {
            Icon(Ic.Sync, null)
            Text(if (picked.isEmpty()) "  Sync now" else "  Sync now · ${picked.size} songs, ${Formatter.formatShortFileSize(ctx, picked.sumOf { it.size })}")
        }
    }
}
