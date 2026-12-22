package io.github.udaykiriti.offbeat.remote

import android.graphics.BitmapFactory
import android.os.SystemClock
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.combinedClickable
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
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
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
private fun remoteCover(client: Client, id: Long?, size: Int) = rememberCover(id?.let { "r$it:$size" }) {
    client.cover(id!!, size)?.let { BitmapFactory.decodeByteArray(it, 0, it.size) }
}

/** Feature 11: what offbeat plays, its controls, queue and search. Asks once a second while on screen ([seen]). */
@Composable
fun RemoteScreen(link: Link, seen: Boolean, snack: (String) -> Unit, onForget: (String) -> Unit) {
    val client = link.client
    var state by remember { mutableStateOf<State?>(null) }
    var stateAt by remember { mutableLongStateOf(0L) }
    var now by remember { mutableLongStateOf(0L) }
    var error by remember { mutableStateOf("") }
    var searching by rememberSaveable { mutableStateOf(false) }
    var askForget by remember { mutableStateOf(false) }
    var menu by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    val lifecycle = LocalLifecycleOwner.current.lifecycle

    fun show(s: State) {
        state = s
        stateAt = SystemClock.elapsedRealtime()
        now = stateAt
        error = ""
    }
    fun failed(e: Throwable) {
        if ((e as? ApiException)?.needsPairing == true) onForget("offbeat no longer knows this phone. Pair it again.")
        else error = "Can't reach offbeat: ${e.message}"
    }
    // Sends a command, then shows the new state at once instead of waiting for the next poll.
    fun send(cmd: String, value: Any? = null) {
        scope.launch { io { client.cmd(cmd, value); client.state() }.onSuccess { it?.let(::show) }.onFailure(::failed) }
    }

    LaunchedEffect(client, seen) {
        if (!seen) return@LaunchedEffect  // under the phone's full player
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {  // no polling in the background
            while (true) {
                io { client.state(state?.rev) }.onSuccess { if (it != null) show(it) else now = SystemClock.elapsedRealtime() }
                    .onFailure(::failed)
                delay(1000)
            }
        }
    }

    if (searching) {
        BackHandler { searching = false }
        Search(client, onClose = { searching = false }, onFailed = ::failed) { cmd, t ->
            send(cmd, t.id)
            snack(if (cmd == "play_id") "Playing ${t.title}" else "Added ${t.title}")
        }
        return
    }

    if (askForget) AlertDialog(
        onDismissRequest = { askForget = false },
        title = { Text("Forget this computer?") },
        text = { Text("The phone stops controlling offbeat and syncing from it until you pair again. offbeat forgets the phone too.") },
        confirmButton = {
            TextButton({
                askForget = false
                scope.launch {
                    val r = io { client.unpair() }
                    // 401: offbeat had already forgotten this phone
                    onForget(if (r.isSuccess || (r.exceptionOrNull() as? ApiException)?.needsPairing == true)
                        "Forgotten, here and in offbeat."
                    else "Forgotten on this phone. offbeat could not be reached, so remove the phone in its Settings too.")
                }
            }) { Text("Forget") }
        },
        dismissButton = { TextButton({ askForget = false }) { Text("Cancel") } },
    )

    Screen(if (link.host.isEmpty()) "offbeat" else "offbeat on ${link.host}", actions = {
        IconButton({ searching = true }) { Icon(Icons.Filled.Search, "Search the library") }
        Box {
            IconButton({ menu = true }) { Icon(Icons.Filled.MoreVert, "More") }
            DropdownMenu(menu, { menu = false }) {
                DropdownMenuItem({ Text("Forget this computer") }, { menu = false; askForget = true })
            }
        }
    }) {
        val s = state
        LazyColumn(contentPadding = PaddingValues(bottom = 16.dp)) {
            if (error.isNotEmpty()) item {
                Text(error, Modifier.padding(16.dp), color = MaterialTheme.colorScheme.error)
            }
            item {
                val t = s?.track
                val pos = if (s == null) 0 else if (s.playing) minOf(s.durationMs, s.positionMs + now - stateAt) else s.positionMs
                val cover = remoteCover(client, t?.id, 512)
                NowPlaying(
                    cover = { Cover(cover, it, 24.dp) },
                    title = t?.title ?: if (s == null) "Connecting…" else "Nothing playing",
                    subtitle = t?.let { listOf(it.artist, it.album).filter(String::isNotEmpty).joinToString(" · ") } ?: "",
                    posMs = pos, durMs = s?.durationMs ?: 0, playing = s?.playing == true,
                    shuffle = s?.shuffle == true, repeat = s?.repeat ?: "off", volume = s?.volume?.toFloat(),
                    onSeek = { send("seek", it) }, onToggle = { send("toggle") }, onPrev = { send("prev") }, onNext = { send("next") },
                    onShuffle = { s?.let { send("shuffle", !it.shuffle) } },
                    onRepeat = { s?.let { send("repeat", when (it.repeat) { "off" -> "all"; "all" -> "one"; else -> "off" }) } },
                    onVolume = { send("volume", it.toDouble()) },
                )
            }
            item {
                Text("Up next", Modifier.padding(start = 16.dp, top = 24.dp, bottom = 4.dp), style = MaterialTheme.typography.titleLarge)
            }
            val queue = s?.queue.orEmpty()
            if (queue.isEmpty()) item {
                Text("The queue is empty. Search to add songs.", Modifier.padding(horizontal = 16.dp),
                    color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            // Indices count from the first song after the current one, as offbeat's queue does.
            itemsIndexed(queue) { i, t ->
                QueueRow(client, t, i, queue.size) { cmd, value -> send(cmd, value) }
            }
        }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun QueueRow(client: Client, t: Track, i: Int, size: Int, send: (String, Any) -> Unit) {
    var open by remember { mutableStateOf(false) }
    fun move(to: Int) = send("queue_move", JSONObject().put("from", i).put("to", to))
    ListItem(
        modifier = Modifier.combinedClickable(onClickLabel = "Queue actions", onLongClick = { open = true }) { open = true },
        leadingContent = { Cover(remoteCover(client, t.id, 128), Modifier.size(48.dp)) },
        headlineContent = { Text(t.title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        supportingContent = { if (t.artist.isNotEmpty()) Text(t.artist, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        trailingContent = {
            Box {
                IconButton({ open = true }) { Icon(Icons.Filled.MoreVert, "More for ${t.title}") }
                DropdownMenu(open, { open = false }) {
                    if (i > 0) DropdownMenuItem({ Text("Play next") }, { open = false; move(0) })
                    if (i > 0) DropdownMenuItem({ Text("Move up") }, { open = false; move(i - 1) })
                    if (i < size - 1) DropdownMenuItem({ Text("Move down") }, { open = false; move(i + 1) })
                    DropdownMenuItem({ Text("Remove") }, { open = false; send("queue_remove", i) })
                }
            }
        },
    )
}

@Composable
private fun Search(client: Client, onClose: () -> Unit, onFailed: (Throwable) -> Unit, onPick: (String, Track) -> Unit) {
    var query by rememberSaveable { mutableStateOf("") }
    var results by remember { mutableStateOf<List<Track>?>(null) }
    val scope = rememberCoroutineScope()
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    fun find() {
        if (query.isBlank()) return
        scope.launch { io { client.search(query) }.onSuccess { results = it }.onFailure(onFailed) }
    }
    Screen("Search offbeat", back = onClose) {
        OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth().padding(horizontal = 16.dp).focusRequester(focus),
            placeholder = { Text("Songs, artists, albums") }, singleLine = true,
            leadingIcon = { Icon(Icons.Filled.Search, null) },
            trailingIcon = { if (query.isNotEmpty()) IconButton({ query = ""; results = null }) { Icon(Icons.Filled.Close, "Clear") } },
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
            keyboardActions = KeyboardActions(onSearch = { find() }))
        val found = results
        if (found != null && found.isEmpty()) Text("Nothing found.", Modifier.padding(16.dp))
        LazyColumn {
            itemsIndexed(found.orEmpty()) { _, t ->
                ListItem(
                    leadingContent = { Cover(remoteCover(client, t.id, 128), Modifier.size(48.dp)) },
                    headlineContent = { Text(t.title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                    supportingContent = {
                        Text(listOf(t.artist, t.album).filter(String::isNotEmpty).joinToString(" · "), maxLines = 1, overflow = TextOverflow.Ellipsis)
                    },
                    trailingContent = {
                        Row {
                            IconButton({ onPick("play_id", t) }) { Icon(Icons.Filled.PlayArrow, "Play ${t.title}") }
                            IconButton({ onPick("queue_add", t) }) { Icon(Ic.PlaylistAdd, "Add ${t.title} to the queue") }
                        }
                    },
                )
            }
        }
    }
}
