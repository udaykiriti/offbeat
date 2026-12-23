package io.github.udaykiriti.offbeat.remote

import android.graphics.BitmapFactory
import android.os.SystemClock
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Surface
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.ui.Alignment
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.pluralStringResource
import io.github.udaykiriti.offbeat.remote.player.QueueHeader
import io.github.udaykiriti.offbeat.remote.player.SheetButton
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONObject

/** A paired offbeat: its client and host name, from the prefs. */
class Link(val client: Client, val host: String)

@Composable
fun remoteCover(client: Client, id: Long?, size: Int) = rememberCover(id?.let { "r$it:$size" }) {
    client.cover(id!!, size)?.let { BitmapFactory.decodeByteArray(it, 0, it.size) }
}

/** Asks, then forgets the computer here and in offbeat; [onForget] gets what to tell the person. */
@Composable
fun ForgetDialog(client: Client, onDismiss: () -> Unit, onForget: (String) -> Unit) {
    val scope = rememberCoroutineScope()
    val ctx = LocalContext.current
    val res = LocalResources.current
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.forget_title)) },
        text = { Text(stringResource(R.string.forget_text)) },
        confirmButton = {
            TextButton({
                onDismiss()
                scope.launch {
                    val r = io { client.unpair() }
                    // 401: offbeat had already forgotten this phone
                    onForget(res.getString(if (r.isSuccess || (r.exceptionOrNull() as? ApiException)?.needsPairing == true)
                        R.string.forgotten_both else R.string.forgotten_here))
                }
            }) { Text(stringResource(R.string.forget)) }
        },
        dismissButton = { TextButton(onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}

/**
 * Feature 11: what offbeat plays, its controls, queue and search. While on screen ([seen]) it waits for offbeat to
 * say what changed (long poll), so a change on the computer shows at once and an idle remote costs one request in 25 s.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun RemoteScreen(link: Link, seen: Boolean, snack: (String) -> Unit, onForget: (String) -> Unit) {
    val client = link.client
    val ctx = LocalContext.current
    val res = LocalResources.current
    var state by remember { mutableStateOf<State?>(null) }
    var stateAt by remember { mutableLongStateOf(0L) }
    var now by remember { mutableLongStateOf(0L) }
    var problem by remember { mutableStateOf<NetProblem?>(null) }
    var searching by rememberSaveable { mutableStateOf(false) }
    var queueOpen by rememberSaveable { mutableStateOf(false) }
    var askForget by remember { mutableStateOf(false) }
    var menu by remember { mutableStateOf(false) }
    var retry by remember { mutableIntStateOf(0) }
    val scope = rememberCoroutineScope()
    val lifecycle = LocalLifecycleOwner.current.lifecycle

    fun show(s: State) {
        state = s
        stateAt = SystemClock.elapsedRealtime()
        now = stateAt
        problem = null
    }
    fun failed(e: Throwable) {
        val p = problemOf(e)
        if (p == NetProblem.NOT_PAIRED) onForget(res.getString(R.string.err_not_paired))
        else problem = p
    }
    // A command that fails is a passing thing: a snackbar says so, the screen stays.
    fun send(cmd: String, value: Any? = null) {
        scope.launch {
            io { client.cmd(cmd, value); client.state() }.onSuccess { it?.let(::show) }.onFailure {
                if (problemOf(it) == NetProblem.NOT_PAIRED) failed(it) else snack(res.getString(R.string.command_failed, res.getString(problemOf(it).words())))
            }
        }
    }

    LaunchedEffect(client, seen, retry) {
        if (!seen) return@LaunchedEffect  // under the phone's full player
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {  // no polling in the background
            var fails = 0
            while (true) {
                val asked = SystemClock.elapsedRealtime()
                val got = io { client.state(state?.rev, waitS = 25) }
                got.onSuccess { fails = 0; if (it != null) show(it) }.onFailure { fails++; failed(it) }
                val same = got.isSuccess && got.getOrNull() == null
                // No answer twice: maybe the computer got a new address (DHCP); look for it on the Wi-Fi.
                if (fails == 2 && got.exceptionOrNull()?.let(::problemOf).let { it == NetProblem.NO_ANSWER || it == NetProblem.SLOW })
                    io { rediscover(ctx) }.getOrNull()?.let { url -> client.baseUrl = url }
                // After trouble wait longer each time; an offbeat without long poll says "no change" at once: once a second then.
                val pause = if (fails > 0) backoffMs(fails) else if (same) 1000 - (SystemClock.elapsedRealtime() - asked) else 0
                if (pause > 0) delay(pause)
            }
        }
    }
    LaunchedEffect(state?.playing) {  // the place in the song moves on here, between answers
        while (state?.playing == true) {
            now = SystemClock.elapsedRealtime()
            delay(500)
        }
    }

    if (askForget) ForgetDialog(client, { askForget = false }, onForget)

    val s = state
    val p = problem
    if (s == null && p != null) {
        Screen(stringResource(R.string.tab_remote)) { ProblemCard(p) { problem = null; retry++ } }
        return
    }
    val t = s?.track
    val pos = if (s == null) 0 else if (s.playing) minOf(s.durationMs, s.positionMs + now - stateAt) else s.positionMs
    val cover = remoteCover(client, t?.id, 512)
    val tint = rememberTint(cover)
    val strip by produceState<ImageBitmap?>(null, t?.id) { value = t?.id?.let { id -> io { stripImage(client.strip(id)?.first) }.getOrNull() } }
    val settings = LocalOpenSettings.current
    Box(Modifier.fillMaxSize()) {
        NowPlaying(
            art = { m -> if (s == null) Placeholder(m) else Cover(cover, m, 20.dp) },
            tint = tint,
            top = {
                Box(Modifier.weight(1f).padding(start = Space.m), Alignment.CenterStart) {
                    SourceChip(if (link.host.isEmpty()) stringResource(R.string.app_name) else stringResource(R.string.playing_on, link.host), Ic.Computer)
                }
                Box {
                    IconButton({ menu = true }) { Icon(Icons.Filled.MoreVert, stringResource(R.string.more)) }
                    DropdownMenu(menu, { menu = false }) {
                        DropdownMenuItem({ Text(stringResource(R.string.forget_menu)) }, { menu = false; askForget = true })
                    }
                }
                if (settings != null) IconButton(settings) { Icon(Icons.Filled.Settings, stringResource(R.string.settings)) }
            },
            title = t?.title ?: stringResource(if (s == null) R.string.connecting else R.string.nothing_playing),
            subtitle = t?.let { listOf(it.artist, it.album).filter(String::isNotEmpty).joinToString(" · ") } ?: "",
            posMs = pos, durMs = s?.durationMs ?: 0, playing = s?.playing == true,
            shuffle = s?.shuffle == true, repeat = s?.repeat ?: "off", volume = s?.volume?.toFloat(),
            onSeek = { send("seek", it) }, onToggle = { send("toggle") }, onPrev = { send("prev") }, onNext = { send("next") },
            onShuffle = { s?.let { send("shuffle", !it.shuffle) } },
            onRepeat = { s?.let { send("repeat", when (it.repeat) { "off" -> "all"; "all" -> "one"; else -> "off" }) } },
            onVolume = { send("volume", it.toDouble()) },
            strip = strip,
            actions = {
                SheetButton(Icons.Filled.Search, R.string.search) { searching = true }
                SheetButton(Ic.Phone, R.string.continue_here) { scope.launch { snack(continueHere(ctx, client)) } }
                SheetButton(Ic.QueueMusic, R.string.up_next) { queueOpen = true }
            },
            fullScreen = false,
        )
        // Trouble while something is already shown: a note over the page; the polling goes on and clears it.
        if (p != null) Surface(Modifier.align(Alignment.TopCenter).statusBarsPadding().padding(top = 56.dp, start = Space.m, end = Space.m),
            RoundedCornerShape(12.dp), MaterialTheme.colorScheme.errorContainer) {
            Text(stringResource(p.words()), Modifier.padding(horizontal = Space.m, vertical = Space.s), style = MaterialTheme.typography.bodyMedium)
        }
    }

    if (queueOpen) ModalBottomSheet({ queueOpen = false }) {
        val queue = s?.queue.orEmpty()
        QueueHeader(pluralStringResource(R.plurals.songs, queue.size, queue.size))
        if (queue.isEmpty()) EmptyState(Ic.QueueMusic, stringResource(R.string.empty_queue), action = stringResource(R.string.search)) {
            queueOpen = false; searching = true
        }
        // Indices count from the first song after the current one, as offbeat's queue does.
        LazyColumn(contentPadding = PaddingValues(bottom = Space.l)) {
            itemsIndexed(queue, key = { i, t -> "$i-${t.id}" }) { i, t ->
                QueueRow(client, t, i, queue.size, animateItemIf(LocalMotion.current)) { cmd, value -> send(cmd, value) }
            }
        }
    }
    if (searching) ModalBottomSheet({ searching = false }, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        Search(client, onFailed = ::failed) { cmd, t ->
            send(cmd, t.id)
            if (cmd == "play_id") searching = false
            snack(res.getString(if (cmd == "play_id") R.string.playing_song else R.string.added_song, t.title))
        }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun QueueRow(client: Client, t: Track, i: Int, size: Int, modifier: Modifier, send: (String, Any) -> Unit) {
    var open by remember { mutableStateOf(false) }
    val haptic = LocalHapticFeedback.current
    fun move(to: Int) = send("queue_move", JSONObject().put("from", i).put("to", to))
    ListItem(
        modifier = modifier.combinedClickable(onClickLabel = stringResource(R.string.queue_actions),
            onLongClick = { haptic.performHapticFeedback(HapticFeedbackType.LongPress); open = true }) { open = true },
        colors = ListItemDefaults.colors(containerColor = Color.Transparent),
        leadingContent = { Cover(remoteCover(client, t.id, 128), Modifier.size(48.dp)) },
        headlineContent = { Text(t.title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        supportingContent = { if (t.artist.isNotEmpty()) Text(t.artist, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        trailingContent = {
            Box {
                IconButton({ open = true }) { Icon(Icons.Filled.MoreVert, stringResource(R.string.more_for, t.title)) }
                DropdownMenu(open, { open = false }) {
                    if (i > 0) DropdownMenuItem({ Text(stringResource(R.string.play_next)) }, { open = false; move(0) })
                    if (i > 0) DropdownMenuItem({ Text(stringResource(R.string.move_up)) }, { open = false; move(i - 1) })
                    if (i < size - 1) DropdownMenuItem({ Text(stringResource(R.string.move_down)) }, { open = false; move(i + 1) })
                    DropdownMenuItem({ Text(stringResource(R.string.remove)) }, { open = false; send("queue_remove", i) })
                }
            }
        },
    )
}

@Composable
private fun Search(client: Client, onFailed: (Throwable) -> Unit, onPick: (String, Track) -> Unit) {
    var query by rememberSaveable { mutableStateOf("") }
    var results by remember { mutableStateOf<List<Track>?>(null) }
    var busy by remember { mutableStateOf(false) }
    var added by remember { mutableStateOf(setOf<Long>()) }
    val scope = rememberCoroutineScope()
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    fun find() {
        if (query.isBlank()) return
        busy = true
        scope.launch { io { client.search(query) }.onSuccess { results = it }.onFailure(onFailed); busy = false }
    }
    Column(Modifier.fillMaxSize()) {
        Text(stringResource(R.string.search_title), Modifier.padding(horizontal = Space.m, vertical = Space.s), style = MaterialTheme.typography.titleLarge)
        OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth().padding(horizontal = Space.m).focusRequester(focus),
            placeholder = { Text(stringResource(R.string.search_hint)) }, singleLine = true,
            leadingIcon = { Icon(Icons.Filled.Search, null) },
            trailingIcon = { if (query.isNotEmpty()) IconButton({ query = ""; results = null }) { Icon(Icons.Filled.Close, stringResource(R.string.clear)) } },
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
            keyboardActions = KeyboardActions(onSearch = { find() }))
        val found = results
        when {
            busy -> PlaceholderRows(4)
            found != null && found.isEmpty() -> EmptyState(Icons.Filled.Search, stringResource(R.string.nothing_found))
        }
        LazyColumn {
            itemsIndexed(found.orEmpty()) { _, t ->
                ListItem(
                    modifier = Modifier.clickable { onPick("play_id", t) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                    leadingContent = { Cover(remoteCover(client, t.id, 128), Modifier.size(48.dp)) },
                    headlineContent = { Text(t.title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                    supportingContent = {
                        Text(listOf(t.artist, t.album).filter(String::isNotEmpty).joinToString(" · "), maxLines = 1, overflow = TextOverflow.Ellipsis)
                    },
                    trailingContent = {
                        Row {
                            IconButton({ onPick("play_id", t) }) { Icon(Icons.Filled.PlayArrow, stringResource(R.string.play_song, t.title)) }
                            IconButton({ onPick("queue_add", t); added = added + t.id }, enabled = t.id !in added) {
                                Icon(if (t.id in added) Icons.Filled.Check else Ic.PlaylistAdd, stringResource(R.string.add_song, t.title))
                            }
                        }
                    },
                )
            }
        }
    }
}
