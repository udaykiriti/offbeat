package io.github.udaykiriti.offbeat.remote

import android.content.Context
import android.content.pm.PackageManager
import android.content.res.Resources
import android.widget.Toast
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import io.github.udaykiriti.offbeat.remote.player.Library
import io.github.udaykiriti.offbeat.remote.player.PlayQueue
import io.github.udaykiriti.offbeat.remote.player.PlayerService
import io.github.udaykiriti.offbeat.remote.player.musicPermission
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject

/** Handoff, docs/protocol-handoff.md: a queue by offbeat id, the current song's place in it and the place in that song. */
data class Handoff(
    val queue: List<Long>,
    val index: Int,
    val positionMs: Long,
    val shuffle: Boolean = false,
    val repeat: String = "off",
    val playing: Boolean = true,
)

fun parseHandoff(o: JSONObject) = Handoff(o.optJSONArray("queue").ids(), o.optInt("index", -1), o.optLong("position_ms").coerceAtLeast(0),
    o.optBoolean("shuffle"), o.optString("repeat", "off"), o.optBoolean("playing"))

fun handoffJson(h: Handoff): JSONObject = JSONObject().put("queue", JSONArray(h.queue)).put("index", h.index)
    .put("position_ms", h.positionMs).put("shuffle", h.shuffle).put("repeat", h.repeat)

/** A queue turned into what the other side has, in order; [start] is where to play from, [moved] when it is not the same song. */
data class Mapped<T>(val items: List<T>, val start: Int, val moved: Boolean)

/**
 * [items] through [local], the ones it has not left out. Starts at the item at [index], or at the next one that is
 * there when that one is not; null when nothing from [index] on is there.
 */
fun <A, B> mapQueue(items: List<A>, index: Int, local: (A) -> B?): Mapped<B>? {
    if (index !in items.indices) return null
    val out = ArrayList<B>()
    var start = -1
    var moved = false
    items.forEachIndexed { i, a ->
        val b = local(a) ?: return@forEachIndexed
        if (start < 0 && i >= index) { start = out.size; moved = i != index }
        out += b
    }
    return if (start < 0) null else Mapped(out, start, moved)
}

/** At most [max] items around [Mapped.start], as offbeat takes up to 2000 songs; mostly the ones to come. */
fun <T> Mapped<T>.window(max: Int = 2000): Mapped<T> {
    val from = maxOf(0, minOf(start - max / 10, items.size - max))
    return Mapped(items.subList(from, minOf(items.size, from + max)), start - from, moved)
}

private fun repeatOf(r: String) = when (r) { "all" -> PlayQueue.Repeat.ALL; "one" -> PlayQueue.Repeat.ONE; else -> PlayQueue.Repeat.OFF }

private fun failure(res: Resources, e: Throwable): String = when {
    e is ApiException && e.status == 404 && e.message == "Not found" -> res.getString(R.string.handoff_old)  // an offbeat from before handoff
    e is ApiException && e.status == 404 -> e.message ?: ""
    else -> res.getString(R.string.command_failed, res.getString(problemOf(e).words()))
}

/** Computer -> phone: offbeat's queue plays here from the same second, then offbeat pauses (and keeps its place). Returns what to say. */
suspend fun continueHere(ctx: Context, client: Client): String {
    val res = ctx.resources
    if (ctx.checkSelfPermission(musicPermission) != PackageManager.PERMISSION_GRANTED) return res.getString(R.string.handoff_no_music)
    val (h, m) = io {
        val h = client.handoff()
        h to (if (h.index < 0) null else mapQueue(h.queue, h.index, Library.synced(ctx, Library.songs(ctx))))
    }.getOrElse { return failure(res, it) }
    if (h.index < 0 || h.queue.isEmpty()) return res.getString(R.string.handoff_nothing)
    if (m == null) return res.getString(R.string.handoff_none_here)
    PlayerService.handoff(ctx, m.items, m.start, if (m.moved) 0 else h.positionMs, h.shuffle, repeatOf(h.repeat))
    io { client.cmd("pause") }
    return res.getString(if (m.moved) R.string.handoff_here_moved else R.string.handoff_here)
}

/** Phone -> computer: this phone's queue, the songs that came from offbeat, plays there from the same second; then this one pauses. */
suspend fun continueOn(ctx: Context, link: Link): String {
    val res = ctx.resources
    val svc = PlayerService.instance
    if (svc?.queue?.current == null) return res.getString(R.string.handoff_nothing_here)
    val order = svc.queue.playOrder()
    val pos = svc.queue.pos
    val at = svc.positionMs
    val m = io { mapQueue(order, pos, Library.offbeatIds(ctx))?.window() }.getOrNull()
        ?: return res.getString(R.string.handoff_none_there)
    val host = link.host.ifEmpty { res.getString(R.string.app_name) }
    io { link.client.handoff(Handoff(m.items, m.start, if (m.moved) 0 else at, svc.queue.shuffle, svc.queue.repeat.name.lowercase())) }
        .onFailure { return failure(res, it) }
    svc.pause()
    return res.getString(if (m.moved) R.string.handoff_there_moved else R.string.handoff_there, host)
}

fun toast(ctx: Context, text: String) = Toast.makeText(ctx, text, Toast.LENGTH_LONG).show()

/** On Home, while the computer plays and the phone can reach it: what plays there, and Continue here. */
@Composable
fun HandoffCard() {
    val ctx = LocalContext.current
    val link = remember { linkFrom(ctx.getSharedPreferences("offbeat", Context.MODE_PRIVATE)) }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val scope = rememberCoroutineScope()
    var state by remember { mutableStateOf<State?>(null) }
    var busy by remember { mutableStateOf(false) }
    LaunchedEffect(link) {
        if (link == null) return@LaunchedEffect
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (true) {
                state = io { link.client.state() }.getOrNull()  // off Wi-Fi it fails at once, and nothing shows
                delay(15_000)
            }
        }
    }
    val t = state?.track
    if (link == null || state?.playing != true || t == null) return
    Surface(Modifier.fillMaxWidth().padding(horizontal = Space.m, vertical = Space.s), RoundedCornerShape(16.dp), MaterialTheme.colorScheme.secondaryContainer) {
        Row(Modifier.padding(start = Space.m, end = 12.dp, top = 12.dp, bottom = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(Ic.Computer, null)
            Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                Text(stringResource(R.string.playing_on, link.host.ifEmpty { stringResource(R.string.app_name) }), style = MaterialTheme.typography.labelMedium)
                Text(listOf(t.title, t.artist).filter(String::isNotEmpty).joinToString(" · "), maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = MaterialTheme.typography.bodyLarge)
            }
            FilledTonalButton({
                busy = true
                scope.launch { toast(ctx, continueHere(ctx, link.client)); state = null; busy = false }
            }, enabled = !busy) { Text(stringResource(R.string.continue_here)) }
        }
    }
}
