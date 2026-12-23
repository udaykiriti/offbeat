package io.github.udaykiriti.offbeat.remote.player

import android.media.AudioManager
import androidx.activity.compose.PredictiveBackHandler
import androidx.compose.animation.AnimatedVisibilityScope
import androidx.compose.animation.ExperimentalSharedTransitionApi
import androidx.compose.animation.SharedTransitionScope
import androidx.compose.animation.BoundsTransform
import androidx.compose.animation.Crossfade
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.core.VisibilityThreshold
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.FavoriteBorder
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import io.github.udaykiriti.offbeat.remote.*
import io.github.udaykiriti.offbeat.remote.R
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import androidx.lifecycle.repeatOnLifecycle
import java.io.File
import kotlin.math.roundToInt

/**
 * Above the bottom bar while a song is loaded: a floating card in the cover's colour with a thin progress line. A tap
 * or a swipe up opens the full player, whose cover grows out of this one's.
 */
@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
fun MiniPlayer(snap: Snap, image: ImageBitmap?, tint: Color?, shared: SharedTransitionScope, visible: AnimatedVisibilityScope, onOpen: () -> Unit) {
    val s = snap.song ?: return
    val haptic = LocalHapticFeedback.current
    val motion = LocalMotion.current
    val base = MaterialTheme.colorScheme.surfaceContainerHigh
    val bg by animateColorAsState(tint?.let { Color(mix(base.toArgb(), it.toArgb(), 0.22)) } ?: base, motion(tween(600)), label = "mini")
    with(shared) {
        Surface(color = bg, shape = RoundedCornerShape(16.dp), shadowElevation = 6.dp,
            modifier = Modifier.fillMaxWidth().padding(horizontal = Space.s, vertical = Space.xs)
                .sharedBounds(rememberSharedContentState("player"), visible, boundsTransform = boundsTransform(motion))
                .pointerInput(Unit) {
                    var dy = 0f
                    detectVerticalDragGestures(onDragStart = { dy = 0f }, onDragEnd = { if (dy < -24.dp.toPx()) onOpen() }) { c, d -> c.consume(); dy += d }
                }
                .clickable(onClickLabel = stringResource(R.string.open_player), onClick = onOpen)) {
            Column {
                Row(Modifier.padding(start = Space.s, end = Space.xs, top = Space.s, bottom = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                    Cover(image, Modifier.size(44.dp).sharedElement(rememberSharedContentState("cover"), visible,
                        boundsTransform = boundsTransform(motion)), 10.dp)
                    Crossfade(s, Modifier.weight(1f).padding(horizontal = 12.dp), motion(tween(300)), label = "title") { song ->
                        Column {
                            Text(song.title, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            if (song.artist.isNotEmpty()) Text(song.artist, style = MaterialTheme.typography.bodySmall, maxLines = 1,
                                overflow = TextOverflow.Ellipsis, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    }
                    IconButton({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); PlayerService.instance?.toggle() }) {
                        PlayPauseIcon(snap.playing)
                    }
                    IconButton({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); PlayerService.instance?.skip(true) }) {
                        Icon(Ic.Next, stringResource(R.string.next))
                    }
                }
                // The place comes 4 times a second; while playing the line glides on to where it will be at the next
                // reading. It is read only when drawing, so the line moves without composing anything again.
                val pos = rememberPosition()
                val shown = remember { Animatable(pos.value.toFloat()) }
                LaunchedEffect(snap.playing, motion) {
                    snapshotFlow { pos.value }.collectLatest { p ->
                        val ahead = (p + 250f).coerceAtMost(snap.durMs.toFloat())
                        // Paused, a seek or a new song: straight there.
                        if (!snap.playing || !motion || p < shown.value - 300 || p > shown.value + 2000) shown.snapTo(p.toFloat())
                        else shown.animateTo(ahead, tween(250, easing = LinearEasing))
                    }
                }
                val done = MaterialTheme.colorScheme.primary
                Box(Modifier.padding(horizontal = 12.dp).fillMaxWidth().height(2.dp).clip(RoundedCornerShape(1.dp))
                    .background(MaterialTheme.colorScheme.onSurface.copy(alpha = 0.12f)).drawBehind {
                        val f = if (snap.durMs > 0) (shown.value / snap.durMs).coerceIn(0f, 1f) else 0f
                        drawRect(done, size = size.copy(width = size.width * f))
                    })
                Spacer(Modifier.height(6.dp))
            }
        }
    }
}

/** How a shared cover and card move between the mini player and the full one; at once when animations are off. */
@OptIn(ExperimentalSharedTransitionApi::class)
private fun boundsTransform(motion: Boolean) = BoundsTransform { _, _ -> if (motion) spring(visibilityThreshold = Rect.VisibilityThreshold) else snap() }

/**
 * The full player for this phone: the shared hero with the heart, lyrics and the queue as sheets. Swipe down (or
 * Back, which the predictive gesture previews) to fold it into the mini player again.
 */
@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
fun PhoneNowPlaying(snap: Snap, image: ImageBitmap?, tint: Color?, shared: SharedTransitionScope, visible: AnimatedVisibilityScope,
                    settings: io.github.udaykiriti.offbeat.remote.Settings, onSettings: (io.github.udaykiriti.offbeat.remote.Settings) -> Unit, onClose: () -> Unit) {
    val ctx = LocalContext.current
    val audio = remember { ctx.getSystemService(AudioManager::class.java) }
    val likes = remember { Likes(ctx) }
    val haptic = LocalHapticFeedback.current
    val s = snap.song
    val pos by rememberPosition()
    var liked by remember(s) { mutableStateOf(s != null && likes.has(s)) }
    var lyricsOpen by rememberSaveable { mutableStateOf(false) }
    var queueOpen by rememberSaveable { mutableStateOf(false) }
    var sleepOpen by rememberSaveable { mutableStateOf(false) }
    val sleepLeft by rememberSleepLeft()
    val lyrics by produceState<Lrc?>(null, s) {
        value = s?.let { song ->
            io {
                val f = offbeatId(ctx, song)?.let { lyricsFile(File(ctx.filesDir, "lyrics"), it) }
                f?.readText()?.let { if (f.extension == "lrc") Lrc.parse(it) else Lrc.plain(it) }
            }.getOrNull()
        }
    }
    val strip by produceState<ImageBitmap?>(null, s) {  // Wi-Fi sync keeps them by offbeat id, like the lyrics
        value = s?.let { song ->
            io { offbeatId(ctx, song)?.let { stripImage(stripFile(File(ctx.filesDir, "strips"), it).takeIf(File::isFile)?.readBytes()) } }.getOrNull()
        }
    }
    fun svc(f: (PlayerService) -> Unit) { PlayerService.instance?.let(f) }
    val link = remember { linkFrom(ctx.getSharedPreferences("offbeat", android.content.Context.MODE_PRIVATE)) }
    val max = audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC)
    val drag = remember { Animatable(0f) }
    val scope = rememberCoroutineScope()
    val motion = LocalMotion.current
    val pop = remember { Animatable(1f) }  // the heart's size: it pops when liked
    var back by remember { mutableFloatStateOf(0f) }
    PredictiveBackHandler { events ->
        try { events.collect { back = it.progress }; onClose() } catch (e: CancellationException) { back = 0f; throw e }
    }

    with(shared) {
        Surface(Modifier.fillMaxSize()
            .offset { IntOffset(0, drag.value.roundToInt()) }
            .graphicsLayer { val k = 1f - back * 0.08f; scaleX = k; scaleY = k; translationY = back * 64.dp.toPx() }
            .sharedBounds(rememberSharedContentState("player"), visible, boundsTransform = boundsTransform(motion))
            .pointerInput(Unit) {
                detectVerticalDragGestures(
                    onDragEnd = { scope.launch { if (drag.value > 120.dp.toPx()) onClose() else drag.animateTo(0f) } },
                    onDragCancel = { scope.launch { drag.animateTo(0f) } },
                ) { c, dy -> c.consume(); scope.launch { drag.snapTo((drag.value + dy).coerceAtLeast(0f)) } }
            }) {
            NowPlaying(
                art = { m -> Cover(image, m.sharedElement(rememberSharedContentState("cover"), visible, boundsTransform = boundsTransform(motion)), 20.dp) },
                tint = tint,
                top = {
                    IconButton(onClose) { Icon(Icons.Filled.KeyboardArrowDown, stringResource(R.string.close_player)) }
                    Box(Modifier.weight(1f), Alignment.Center) { SourceChip(stringResource(R.string.playing_here), Ic.Note) }
                    if (link == null) Spacer(Modifier.width(48.dp))
                    else IconButton({ scope.launch { toast(ctx, continueOn(ctx, link)) } }) {
                        Icon(Ic.Computer, stringResource(R.string.continue_on, link.host.ifEmpty { stringResource(R.string.app_name) }))
                    }
                },
                title = s?.title ?: stringResource(R.string.nothing_playing), subtitle = s?.let(::subtitle) ?: "",
                posMs = pos, durMs = snap.durMs, playing = snap.playing,
                shuffle = snap.shuffle, repeat = snap.repeat.name.lowercase(),
                volume = audio.getStreamVolume(AudioManager.STREAM_MUSIC).toFloat() / max.coerceAtLeast(1),
                onSeek = { ms -> svc { it.seek(ms) } }, onToggle = { svc { it.toggle() } },
                onPrev = { svc { it.skip(false) } }, onNext = { svc { it.skip(true) } },
                onShuffle = { svc { it.setShuffle(!it.queue.shuffle) } },
                onRepeat = { svc { it.setRepeat(PlayQueue.Repeat.entries[(it.queue.repeat.ordinal + 1) % 3]) } },
                onVolume = { audio.setStreamVolume(AudioManager.STREAM_MUSIC, (it * max).roundToInt(), 0) },
                onArtTap = { lyricsOpen = true },
                strip = strip,
                titleAction = {
                    IconButton({
                        haptic.performHapticFeedback(if (liked) HapticFeedbackType.ToggleOff else HapticFeedbackType.ToggleOn)
                        svc { it.toggleLike() }; liked = !liked
                        if (liked && motion) scope.launch { pop.snapTo(0.6f); pop.animateTo(1f, spring(0.3f, 500f)) }
                    }, enabled = s != null) {
                        Icon(if (liked) Icons.Filled.Favorite else Icons.Filled.FavoriteBorder, stringResource(if (liked) R.string.unlike else R.string.like),
                            Modifier.graphicsLayer { scaleX = pop.value; scaleY = pop.value }, tint = if (liked) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                },
                actions = {
                    SheetButton(Ic.Lyrics, R.string.lyrics) { lyricsOpen = true }
                    SleepButton(sleepLeft) { sleepOpen = true }
                    VocalButton(settings.soundMode == SoundMode.VOCAL) {
                        haptic.performHapticFeedback(if (it) HapticFeedbackType.ToggleOn else HapticFeedbackType.ToggleOff)
                        onSettings(settings.copy(soundMode = if (it) SoundMode.VOCAL else SoundMode.OFF))
                    }
                    SheetButton(Ic.QueueMusic, R.string.up_next) { queueOpen = true }
                },
            )
        }
    }
    if (lyricsOpen) LyricsSheet(lyrics, s, image, tint, pos, { lyricsOpen = false }) { ms -> svc { it.seek(ms) } }
    if (queueOpen) PhoneQueueSheet(snap) { queueOpen = false }
    if (sleepOpen) SleepSheet { sleepOpen = false }
}

/** The sleep timer's time left ("14:59"), "End of song", or null when off; read twice a second while the screen is on. */
@Composable
private fun rememberSleepLeft(): androidx.compose.runtime.State<String?> {
    val lifecycle = androidx.lifecycle.compose.LocalLifecycleOwner.current.lifecycle
    val endOfSong = stringResource(R.string.sleep_end_short)
    return produceState<String?>(null, endOfSong) {
        lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.RESUMED) {
            while (true) {
                val t = PlayerService.instance?.sleep
                value = if (t?.endOfSong == true) endOfSong else t?.leftMs()?.let { timeText(it + 999) }  // 0:00 only at the stop
                kotlinx.coroutines.delay(500)
            }
        }
    }
}

/** Narrow sides, so that the row's labels stay on one line on a 360 dp phone. */
private val TightButton = androidx.compose.foundation.layout.PaddingValues(horizontal = 4.dp)

/** The moon, with the time left beside it while the sleep timer runs. */
@Composable
private fun SleepButton(left: String?, onClick: () -> Unit) {
    androidx.compose.material3.TextButton(onClick, contentPadding = TightButton, colors = androidx.compose.material3.ButtonDefaults.textButtonColors(
        contentColor = if (left != null) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)) {
        Icon(Ic.Moon, null, Modifier.size(20.dp))
        Spacer(Modifier.width(Space.xs))
        Text(left ?: stringResource(R.string.sleep_timer), maxLines = 1, overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis)
    }
}

/** Vocal mode on and off, an icon only, so that the row keeps room (Settings → Player has the strength and Night). */
@Composable
private fun VocalButton(on: Boolean, onChange: (Boolean) -> Unit) {
    androidx.compose.material3.IconToggleButton(on, onChange) {
        Icon(Ic.Mic, stringResource(R.string.sound_vocal), Modifier.size(20.dp),
            tint = if (on) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/** Off, 15 to 60 min, 2 h, or the end of this song; a tap sets it and closes the sheet. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun SleepSheet(onClose: () -> Unit) {
    fun pick(f: (PlayerService) -> Unit) { PlayerService.instance?.let(f); onClose() }
    ModalBottomSheet(onClose, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        Text(stringResource(R.string.sleep_timer), Modifier.padding(horizontal = Space.m, vertical = Space.s),
            style = MaterialTheme.typography.titleLarge)
        Column(Modifier.padding(bottom = Space.l)) {
            for (m in SleepTimer.CHOICES) {
                val label = when (m) { 0 -> stringResource(R.string.sleep_off); 120 -> stringResource(R.string.sleep_two_hours)
                    else -> stringResource(R.string.sleep_minutes, m) }
                ListItem({ Text(label) }, Modifier.clickable { pick { it.setSleep(m) } },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent))
            }
            ListItem({ Text(stringResource(R.string.sleep_end_of_song)) }, Modifier.clickable { pick { it.setSleepEndOfSong() } },
                colors = ListItemDefaults.colors(containerColor = Color.Transparent))
        }
    }
}

/** A labelled button that opens a sheet (lyrics, up next, search). */
@Composable
fun SheetButton(icon: androidx.compose.ui.graphics.vector.ImageVector, label: Int, onClick: () -> Unit) {
    androidx.compose.material3.TextButton(onClick, contentPadding = TightButton, colors = androidx.compose.material3.ButtonDefaults.textButtonColors(
        contentColor = MaterialTheme.colorScheme.onSurfaceVariant)) {
        Icon(icon, null, Modifier.size(20.dp))
        Spacer(Modifier.width(Space.xs))
        Text(stringResource(label), maxLines = 1, overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis)
    }
}

/** What comes next on this phone; a tap plays that song. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun PhoneQueueSheet(snap: Snap, onClose: () -> Unit) {
    val p = PlayerService.instance
    val next = remember(snap.song, snap.shuffle) { p?.queue?.upcoming().orEmpty() }
    ModalBottomSheet(onClose, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = false)) {
        QueueHeader(pluralStringResource(R.plurals.songs, next.size, next.size))
        snap.song?.let { s ->
            Text(stringResource(R.string.now_playing), Modifier.padding(horizontal = Space.m, vertical = Space.xs),
                style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
            SongRow(s, true) {}
        }
        if (next.isEmpty()) EmptyState(Ic.QueueMusic, stringResource(R.string.empty_up_next))
        LazyColumn(contentPadding = PaddingValues(bottom = Space.l)) {
            itemsIndexed(next, key = { i, s -> "$i-${s.id}" }) { i, s -> SongRow(s, false, animateItemIf(LocalMotion.current)) { p?.jump(i) } }
        }
    }
}

@Composable
fun QueueHeader(count: String) {
    Row(Modifier.fillMaxWidth().padding(horizontal = Space.m, vertical = Space.s), verticalAlignment = Alignment.Bottom) {
        Text(stringResource(R.string.up_next), Modifier.weight(1f), style = MaterialTheme.typography.titleLarge)
        Text(count, style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/**
 * Lyrics as a sheet over the player: timed ones large, the line sung bright and kept a third down the sheet, the
 * others dimmed; a tap on a line seeks there. Plain lyrics scroll by hand.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun LyricsSheet(lrc: Lrc?, s: Song?, image: ImageBitmap?, tint: Color?, posMs: Long, onClose: () -> Unit, onSeek: (Long) -> Unit) {
    ModalBottomSheet(onClose, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true),
        containerColor = tintColor(tint, 0.3f)) {
        Column(Modifier.fillMaxSize()) {
            Row(Modifier.padding(horizontal = Space.m, vertical = Space.s), verticalAlignment = Alignment.CenterVertically) {
                Cover(image, Modifier.size(48.dp), 8.dp)
                Column(Modifier.padding(start = 12.dp)) {
                    Text(s?.title ?: "", style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Text(s?.artist ?: "", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1)
                }
            }
            if (lrc == null || lrc.lines.isEmpty()) {
                EmptyState(Ic.Lyrics, stringResource(R.string.empty_lyrics), Modifier.padding(top = Space.xl))
                return@Column
            }
            val at = lrc.lineAt(posMs)
            val list = rememberLazyListState()
            val motion = LocalMotion.current
            LaunchedEffect(at) {
                if (at < 0) return@LaunchedEffect
                val third = -list.layoutInfo.viewportSize.height / 3
                if (motion) list.animateScrollToItem(at, third) else list.scrollToItem(at, third)
            }
            val faint = LocalFaint.current
            LazyColumn(Modifier.fillMaxSize(), list, contentPadding = PaddingValues(horizontal = Space.l, vertical = 160.dp),
                verticalArrangement = Arrangement.spacedBy(Space.m)) {
                itemsIndexed(lrc.lines) { i, line ->
                    val now = i == at
                    val color by animateColorAsState(
                        if (!lrc.timed) MaterialTheme.colorScheme.onSurface else if (now) MaterialTheme.colorScheme.onSurface else faint,
                        motion(spring()), label = "line")
                    Text(line.text.ifEmpty { "♪" },
                        Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).then(if (lrc.timed) Modifier.clickable { onSeek(line.ms) } else Modifier),
                        style = if (lrc.timed) MaterialTheme.typography.headlineSmall else MaterialTheme.typography.bodyLarge,
                        fontWeight = if (lrc.timed) FontWeight.Bold else null, color = color, textAlign = TextAlign.Start)
                }
            }
        }
    }
}
