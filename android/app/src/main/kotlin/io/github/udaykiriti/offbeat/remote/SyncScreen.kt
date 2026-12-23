package io.github.udaykiriti.offbeat.remote

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.text.format.Formatter
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.togetherWith
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.filled.Info
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.size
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
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.material3.Switch
import androidx.compose.material3.Surface
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp

/** Feature 12: tick Liked songs and playlists, then "Sync now" copies them into the phone's Music/ folder. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SyncScreen(link: Link, onForget: (String) -> Unit) {
    val motion = LocalMotion.current
    val ctx = LocalContext.current
    val res = LocalResources.current
    val prefs = remember { ctx.applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
    var catalog by remember { mutableStateOf<Catalog?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var loading by remember { mutableStateOf(true) }
    var problem by remember { mutableStateOf<NetProblem?>(null) }
    var message by remember { mutableStateOf("") }
    var chosen by remember { mutableStateOf(prefs.getStringSet("sync_chosen", setOf(LIKED))!!.toSet()) }
    var running by remember { mutableStateOf(SyncService.running) }
    var line by remember { mutableStateOf(SyncService.line) }
    var progress by remember { mutableStateOf(SyncService.progress) }
    var explain by remember { mutableStateOf<String?>(null) }  // the permission to explain before asking
    val synced by produceState<Boolean?>(null, running) { value = io { SyncIndex.file(ctx).exists() }.getOrDefault(true) }
    val haptic = LocalHapticFeedback.current

    DisposableEffect(Unit) {
        SyncService.onChange = { running = SyncService.running; line = SyncService.line; progress = SyncService.progress }
        onDispose { SyncService.onChange = null }
    }
    LaunchedEffect(link, reload) {
        loading = true
        problem = null
        io { link.client.syncCatalog() }.onSuccess { catalog = it }.onFailure {
            val p = problemOf(it)
            if (p == NetProblem.NOT_PAIRED) onForget(res.getString(R.string.err_not_paired)) else problem = p
        }
        loading = false
    }

    fun start() {
        val names = catalog?.lists.orEmpty().map { it.name }.filter { it in chosen }
        prefs.edit().putStringSet("sync_chosen", names.toSet()).apply()
        ctx.startForegroundService(Intent(ctx, SyncService::class.java).putExtra(SyncService.LISTS, names.toTypedArray()))
        line = res.getString(R.string.sync_starting)
        running = true
    }
    val askStorage = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        if (ok) start() else message = res.getString(R.string.sync_needs_storage)
    }
    val askNotify = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { start() }  // optional
    fun granted(p: String) = ctx.checkSelfPermission(p) == PackageManager.PERMISSION_GRANTED
    fun syncNow() {
        message = ""
        if (!SyncService.onWifi(ctx)) return run { message = res.getString(R.string.sync_wifi_only) }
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
            title = { Text(stringResource(if (storage) R.string.ask_storage_title else R.string.ask_notify_title)) },
            text = { Text(stringResource(if (storage) R.string.ask_storage_text else R.string.ask_notify_text)) },
            confirmButton = {
                TextButton({
                    explain = null
                    if (storage) askStorage.launch(p) else { prefs.edit().putBoolean("asked_notify", true).apply(); askNotify.launch(p) }
                }) { Text(stringResource(R.string.continue_)) }
            },
            dismissButton = {
                TextButton({
                    explain = null
                    if (!storage) { prefs.edit().putBoolean("asked_notify", true).apply(); start() }
                }) { Text(stringResource(R.string.not_now)) }
            },
        )
    }

    Screen(stringResource(R.string.tab_sync), actions = {
        IconButton({ reload++ }) { Icon(Icons.Filled.Refresh, stringResource(R.string.reload_lists)) }
    }) {
        val c = catalog
        val pr = problem
        if (c == null && pr != null) {
            ProblemCard(pr) { reload++ }
            return@Screen
        }
        val picked = c?.lists.orEmpty().filter { it.name in chosen }.flatMap { it.ids }.toSet().mapNotNull { c?.songs?.get(it) }
        PullToRefreshBox(loading && c != null, { reload++ }, Modifier.weight(1f)) {
            LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = Space.m)) {
                item {
                    SourceChip(stringResource(R.string.sync_from, link.host.ifEmpty { stringResource(R.string.app_name) }), Ic.Computer,
                        Modifier.padding(horizontal = Space.m, vertical = Space.xs))
                }
                item {
                    AnimatedContent(when { running -> 0; line.isNotEmpty() -> 1; synced == false && c != null -> 2; else -> 3 }, transitionSpec = {
                        if (motion) (fadeIn(tween(220, 90)) + scaleIn(tween(220, 90), 0.92f)) togetherWith fadeOut(tween(90)) else EnterTransition.None togetherWith ExitTransition.None
                    }, label = "status") { k ->
                        when (k) {
                            0 -> ProgressCard(line, progress) { ctx.startService(Intent(ctx, SyncService::class.java).setAction(SyncService.CANCEL)) }
                            1 -> DoneCard(line)
                            2 -> Text(stringResource(R.string.empty_synced), Modifier.padding(horizontal = Space.m, vertical = Space.s),
                                style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            else -> Spacer(Modifier.height(1.dp))
                        }
                    }
                }
                if (message.isNotEmpty()) item { Text(message, Modifier.padding(horizontal = Space.m), color = MaterialTheme.colorScheme.error) }
                if (pr != null) item { Text(stringResource(pr.words()), Modifier.padding(horizontal = Space.m), color = MaterialTheme.colorScheme.error) }
                item { SectionHeader(stringResource(R.string.sync_choose)) }
                if (c == null) item { PlaceholderRows(4) }
                items(c?.lists.orEmpty(), key = { it.name }) { l ->
                    val on = l.name in chosen
                    val bytes = l.ids.toSet().sumOf { c?.songs?.get(it)?.size ?: 0L }
                    val name = if (l.name == LIKED) stringResource(R.string.liked_songs) else l.name
                    Row(animateItemIf(motion).fillMaxWidth()
                        .toggleable(on, role = Role.Switch) {
                            haptic.performHapticFeedback(if (on) HapticFeedbackType.ToggleOff else HapticFeedbackType.ToggleOn)
                            chosen = if (on) chosen - l.name else chosen + l.name
                        }
                        .padding(horizontal = Space.m, vertical = Space.s),
                        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Space.m)) {
                        if (l.name == LIKED) Mosaic(emptyList(), Modifier.size(64.dp), 12.dp, Icons.Filled.Favorite)
                        else {
                            val firsts = remember(l, c) { l.ids.mapNotNull { c?.songs?.get(it) }.distinctBy { it.album to it.artist }.take(4)
                                .let { if (it.size < 4) it.take(1) else it } }
                            Mosaic(firsts.map { remoteCover(link.client, it.id, 128) }, Modifier.size(64.dp), 12.dp)
                        }
                        Column(Modifier.weight(1f)) {
                            Text(name, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            Text(stringResource(R.string.count_and_size, pluralStringResource(R.plurals.songs, l.ids.size, l.ids.size),
                                Formatter.formatShortFileSize(ctx, bytes)),
                                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                        Switch(on, null)  // the whole row toggles; this only shows it
                    }
                }
                item {
                    Row(Modifier.padding(Space.m), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        Icon(Icons.Filled.Info, null, Modifier.size(20.dp), tint = MaterialTheme.colorScheme.onSurfaceVariant)
                        Text(stringResource(R.string.sync_explain), style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
            }
        }
        Button({ haptic.performHapticFeedback(HapticFeedbackType.Confirm); syncNow() },
            Modifier.fillMaxWidth().padding(horizontal = Space.m, vertical = Space.s).heightIn(min = 56.dp), enabled = !running && picked.isNotEmpty()) {
            Icon(Ic.Sync, null)
            Spacer(Modifier.size(Space.s))
            Text(if (picked.isEmpty()) stringResource(R.string.sync_now) else stringResource(R.string.sync_now_count,
                pluralStringResource(R.plurals.songs, picked.size, picked.size), Formatter.formatShortFileSize(ctx, picked.sumOf { it.size })))
        }
    }
}

/** While sync runs: how far, what it does now, a thick bar and Cancel. */
@Composable
private fun ProgressCard(line: String, progress: Float?, onCancel: () -> Unit) {
    Surface(Modifier.fillMaxWidth().padding(horizontal = Space.m, vertical = Space.s), RoundedCornerShape(20.dp), MaterialTheme.colorScheme.primaryContainer) {
        Column(Modifier.padding(start = 20.dp, top = 20.dp, end = 12.dp, bottom = 8.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(Modifier.padding(end = Space.s), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.syncing), Modifier.weight(1f), style = MaterialTheme.typography.titleLarge)
                if (progress != null) Text(stringResource(R.string.percent, (progress * 100).toInt()), style = MaterialTheme.typography.headlineMedium,
                    color = MaterialTheme.colorScheme.primary)
            }
            val bar = Modifier.padding(end = Space.s).fillMaxWidth().height(8.dp)
            if (progress != null) {
                val shown by animateFloatAsState(progress, motion(spring()), label = "progress")
                LinearProgressIndicator({ shown }, bar, strokeCap = StrokeCap.Round, gapSize = 0.dp, drawStopIndicator = {})
            } else LinearProgressIndicator(bar, strokeCap = StrokeCap.Round)
            Row(verticalAlignment = Alignment.CenterVertically) {  // Cancel beside the line, not on a row of its own
                Text(line, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium, maxLines = 2, overflow = TextOverflow.Ellipsis)
                TextButton(onCancel) { Text(stringResource(R.string.cancel)) }
            }
        }
    }
}

/** After sync: what it did, in a calm card. */
@Composable
private fun DoneCard(line: String) {
    Surface(Modifier.fillMaxWidth().padding(horizontal = Space.m, vertical = Space.s), RoundedCornerShape(20.dp), MaterialTheme.colorScheme.surfaceContainerHigh) {
        Row(Modifier.padding(20.dp), horizontalArrangement = Arrangement.spacedBy(Space.m)) {
            Icon(Ic.Done, null, Modifier.size(32.dp), tint = MaterialTheme.colorScheme.primary)
            Column(verticalArrangement = Arrangement.spacedBy(Space.xs)) {
                Text(stringResource(R.string.sync_last), style = MaterialTheme.typography.titleMedium)
                Text(line, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}
