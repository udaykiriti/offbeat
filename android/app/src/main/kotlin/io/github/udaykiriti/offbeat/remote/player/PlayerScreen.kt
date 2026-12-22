package io.github.udaykiriti.offbeat.remote.player

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.AudioManager
import android.media.MediaMetadataRetriever
import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.compose.material3.TextButton
import androidx.lifecycle.compose.LifecycleResumeEffect
import android.os.Build
import android.util.Size
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.itemsIndexed
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.FavoriteBorder
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.ElevatedCard
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.animation.AnimatedVisibilityScope
import androidx.compose.animation.ExperimentalSharedTransitionApi
import androidx.compose.animation.SharedTransitionScope
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import io.github.udaykiriti.offbeat.remote.Cover
import io.github.udaykiriti.offbeat.remote.Covers
import io.github.udaykiriti.offbeat.remote.EmptyState
import io.github.udaykiriti.offbeat.remote.Ic
import io.github.udaykiriti.offbeat.remote.InfoCard
import io.github.udaykiriti.offbeat.remote.LocalFaint
import io.github.udaykiriti.offbeat.remote.LocalMotion
import io.github.udaykiriti.offbeat.remote.NowPlaying
import io.github.udaykiriti.offbeat.remote.PlaceholderRows
import io.github.udaykiriti.offbeat.remote.PlayPauseIcon
import io.github.udaykiriti.offbeat.remote.R
import io.github.udaykiriti.offbeat.remote.Screen
import io.github.udaykiriti.offbeat.remote.Space
import io.github.udaykiriti.offbeat.remote.ToggleButton
import io.github.udaykiriti.offbeat.remote.io
import io.github.udaykiriti.offbeat.remote.lyricsFile
import io.github.udaykiriti.offbeat.remote.rememberCover
import java.io.File
import kotlin.math.roundToInt

/** What the phone's player is doing, read from PlayerService a few times a second while the app is open. */
data class Snap(
    val song: Song? = null, val playing: Boolean = false, val posMs: Long = 0, val durMs: Long = 0,
    val shuffle: Boolean = false, val repeat: PlayQueue.Repeat = PlayQueue.Repeat.OFF,
) {
    companion object {
        fun now(): Snap {
            val p = PlayerService.instance ?: return Snap()
            return Snap(p.queue.current, p.playing, p.positionMs, p.durationMs, p.queue.shuffle, p.queue.repeat)
        }
    }
}

val musicPermission = if (Build.VERSION.SDK_INT >= 33) Manifest.permission.READ_MEDIA_AUDIO else Manifest.permission.READ_EXTERNAL_STORAGE

private fun thumbnail(ctx: Context, s: Song, px: Int): Bitmap? =
    if (Build.VERSION.SDK_INT >= 29) try {
        ctx.contentResolver.loadThumbnail(s.uri, Size(px, px), null)
    } catch (e: java.io.IOException) {
        null  // no cover in the file or its album
    } else MediaMetadataRetriever().run {
        try {
            setDataSource(ctx, s.uri)
            embeddedPicture?.let { b ->
                val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                BitmapFactory.decodeByteArray(b, 0, b.size, o)
                o.inSampleSize = maxOf(1, minOf(o.outWidth, o.outHeight) / px)
                o.inJustDecodeBounds = false
                BitmapFactory.decodeByteArray(b, 0, b.size, o)
            }
        } catch (e: RuntimeException) {
            null
        } finally {
            release()
        }
    }

private fun coverKey(s: Song, px: Int) = "l${s.id}:$px"

/** The song's cover at 24 × 24, as docs/themes.md "Cover colours" reads it; null without one. Blocking. */
fun coverPixels(ctx: Context, s: Song): IntArray? {
    val b = Covers.get(coverKey(s, 144)) { thumbnail(ctx, s, 144) } ?: return null
    val soft = if (b.config == Bitmap.Config.HARDWARE) b.copy(Bitmap.Config.ARGB_8888, false) else b
    val small = Bitmap.createScaledBitmap(soft, 24, 24, true)
    return IntArray(24 * 24).also { small.getPixels(it, 0, 24, 0, 0, 24, 24) }
}

@Composable
fun SongCover(song: Song?, px: Int, modifier: Modifier, corner: androidx.compose.ui.unit.Dp = 8.dp) {
    val ctx = LocalContext.current
    Cover(rememberCover(song?.let { coverKey(it, px) }) { thumbnail(ctx, song!!, px) }, modifier, corner)
}

private fun subtitle(s: Song) = listOf(s.artist, s.album).filter(String::isNotEmpty).joinToString(" · ")

private enum class Shelf(val label: Int) {
    SONGS(R.string.shelf_songs), ALBUMS(R.string.shelf_albums), ARTISTS(R.string.shelf_artists),
    PLAYLISTS(R.string.shelf_playlists), LIKED(R.string.shelf_liked)
}

/** Feature 13: the music under Music/ on this phone, played here. */
@Composable
fun PlayerScreen(snap: Snap) {
    val ctx = LocalContext.current
    fun allowed() = ctx.checkSelfPermission(musicPermission) == PackageManager.PERMISSION_GRANTED
    var granted by remember { mutableStateOf(allowed()) }
    var refused by rememberSaveable { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted = it; refused = !it }
    LifecycleResumeEffect(Unit) { granted = allowed(); onPauseOrDispose {} }  // back from the app's settings
    if (!granted) {
        Screen(stringResource(R.string.player_title)) {
            InfoCard(Ic.Note, stringResource(R.string.music_access_title),
                stringResource(R.string.music_access_why) +
                    // Android stops showing its question after it was refused twice; then only Settings can allow it.
                    if (refused) "\n\n" + stringResource(R.string.music_access_refused) else "") {
                if (refused) TextButton({
                    ctx.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", ctx.packageName, null)))
                }) { Text(stringResource(R.string.open_settings)) }
                Button({ ask.launch(musicPermission) }) { Text(stringResource(R.string.music_access_allow)) }
            }
        }
        return
    }

    var songs by remember { mutableStateOf<List<Song>?>(null) }
    var playlists by remember { mutableStateOf(listOf<Playlist>()) }
    var failed by remember { mutableStateOf(false) }
    var reload by remember { mutableIntStateOf(0) }
    var tab by rememberSaveable { mutableStateOf(Shelf.SONGS) }
    var open by remember { mutableStateOf<Pair<String, List<Song>>?>(null) }  // an album, artist or playlist
    LaunchedEffect(reload) {
        failed = false
        io { Library.songs(ctx).let { it to Library.playlists(ctx, it) } }
            .onSuccess { (s, p) -> songs = s; playlists = p }
            .onFailure { failed = true }
    }
    val unknown = stringResource(R.string.unknown)

    val o = open
    if (o != null) {
        BackHandler { open = null }
        Screen(o.first.ifEmpty { unknown }, back = { open = null }) { SongList(o.second, snap.song?.id, header = true) }
        return
    }
    Screen(stringResource(R.string.player_title)) {
        LazyRow(contentPadding = PaddingValues(horizontal = Space.m), horizontalArrangement = Arrangement.spacedBy(Space.s)) {
            items(Shelf.entries) { t -> FilterChip(t == tab, { tab = t }, { Text(stringResource(t.label)) }) }
        }
        val all = songs
        when {
            failed -> EmptyState(Ic.Note, stringResource(R.string.music_unreadable), action = stringResource(R.string.retry)) { reload++ }
            all == null -> PlaceholderRows()
            all.isEmpty() -> EmptyState(Ic.Note, stringResource(R.string.empty_music), action = stringResource(R.string.reload)) { reload++ }
            tab == Shelf.SONGS -> SongList(all, snap.song?.id)
            tab == Shelf.LIKED -> {
                val likes = remember { Likes(ctx) }
                val liked = remember(all, snap.song) { all.filter(likes::has) }
                if (liked.isEmpty()) EmptyState(Icons.Filled.FavoriteBorder, stringResource(R.string.empty_liked),
                    action = stringResource(R.string.shelf_songs)) { tab = Shelf.SONGS }
                else SongList(liked, snap.song?.id)
            }
            tab == Shelf.ALBUMS -> {
                val albums = remember(all) { all.groupBy { it.album to it.artist }.entries.sortedBy { it.key.first.lowercase() } }
                LazyVerticalGrid(GridCells.Adaptive(150.dp), contentPadding = PaddingValues(Space.m),
                    horizontalArrangement = Arrangement.spacedBy(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    itemsIndexed(albums, key = { _, e -> e.key.toString() }) { _, (key, list) ->
                        ElevatedCard(onClick = { open = key.first to list }, modifier = Modifier.animateItem()) {
                            SongCover(list.first(), 384, Modifier.fillMaxWidth().aspectRatio(1f), 12.dp)
                            Column(Modifier.padding(12.dp)) {
                                Text(key.first.ifEmpty { unknown }, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                Text(key.second, style = MaterialTheme.typography.bodySmall, maxLines = 1, overflow = TextOverflow.Ellipsis,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                        }
                    }
                }
            }
            else -> {
                val artists = tab == Shelf.ARTISTS
                val groups = remember(all, playlists, tab) {
                    if (artists) all.groupBy { it.artist }.map { (k, v) -> k to v }.sortedBy { it.first.lowercase() }
                    else playlists.map { it.name to it.songs }.sortedBy { it.first.lowercase() }
                }
                if (groups.isEmpty()) EmptyState(Ic.QueueMusic, stringResource(R.string.empty_playlists))
                LazyColumn {
                    items(groups) { g ->
                        ListItem(
                            modifier = Modifier.animateItem().clickable { open = g },
                            headlineContent = { Text(g.first.ifEmpty { unknown }, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                            leadingContent = {
                                Surface(Modifier.size(48.dp), CircleShape, MaterialTheme.colorScheme.secondaryContainer) {
                                    Icon(if (artists) Icons.Filled.Person else Ic.QueueMusic, null, Modifier.padding(12.dp))
                                }
                            },
                            supportingContent = { Text(pluralStringResource(R.plurals.songs, g.second.size, g.second.size)) },
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun SongList(list: List<Song>, playingId: Long?, header: Boolean = false) {
    val ctx = LocalContext.current
    LazyColumn {
        if (header) item {
            Button({ PlayerService.play(ctx, list, 0) }, Modifier.padding(Space.m), enabled = list.isNotEmpty()) {
                Icon(Icons.Filled.PlayArrow, null)
                Text(stringResource(R.string.play_all))
            }
        }
        itemsIndexed(list, key = { i, s -> "$i-${s.id}" }) { i, s ->  // a playlist may hold a song twice
            val current = playingId == s.id
            ListItem(
                modifier = Modifier.animateItem().clickable { PlayerService.play(ctx, list, i) },
                leadingContent = { SongCover(s, 144, Modifier.size(48.dp)) },
                headlineContent = {
                    Text(s.title, maxLines = 1, overflow = TextOverflow.Ellipsis,
                        color = if (current) MaterialTheme.colorScheme.primary else androidx.compose.ui.graphics.Color.Unspecified,
                        fontWeight = if (current) FontWeight.SemiBold else null)
                },
                supportingContent = { Text(subtitle(s), maxLines = 1, overflow = TextOverflow.Ellipsis) },
            )
        }
    }
}

/** Above the bottom bar while a song is loaded; a tap opens the full player, whose cover grows out of this one's. */
@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
fun MiniPlayer(snap: Snap, shared: SharedTransitionScope, visible: AnimatedVisibilityScope, onOpen: () -> Unit) {
    val s = snap.song ?: return
    with(shared) {
        Surface(tonalElevation = 3.dp, modifier = Modifier.fillMaxWidth()
            .sharedBounds(rememberSharedContentState("player"), visible)
            .clickable(onClickLabel = stringResource(R.string.open_player), onClick = onOpen)) {
            Column {
                LinearProgressIndicator({ if (snap.durMs > 0) snap.posMs.toFloat() / snap.durMs else 0f }, Modifier.fillMaxWidth().height(2.dp))
                Row(Modifier.padding(horizontal = 12.dp, vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                    SongCover(s, 144, Modifier.size(44.dp).sharedElement(rememberSharedContentState("cover"), visible))
                    Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                        Text(s.title, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                        if (s.artist.isNotEmpty()) Text(s.artist, style = MaterialTheme.typography.bodySmall, maxLines = 1,
                            overflow = TextOverflow.Ellipsis, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                    IconButton({ PlayerService.instance?.toggle() }) { PlayPauseIcon(snap.playing) }
                    IconButton({ PlayerService.instance?.skip(true) }) { Icon(Ic.Next, stringResource(R.string.next)) }
                }
            }
        }
    }
}

/** The full player for this phone: the Remote's design plus the heart and lyrics. */
@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
fun PhoneNowPlaying(snap: Snap, shared: SharedTransitionScope, visible: AnimatedVisibilityScope, onClose: () -> Unit) {
    val ctx = LocalContext.current
    val audio = remember { ctx.getSystemService(AudioManager::class.java) }
    val likes = remember { Likes(ctx) }
    val haptic = LocalHapticFeedback.current
    val s = snap.song
    var liked by remember(s) { mutableStateOf(s != null && likes.has(s)) }
    var lyricsOn by rememberSaveable { mutableStateOf(false) }
    val lyrics by produceState<Lrc?>(null, s) {
        value = s?.let { song ->
            io {
                val f = offbeatId(ctx, song)?.let { lyricsFile(File(ctx.filesDir, "lyrics"), it) }
                f?.readText()?.let { if (f.extension == "lrc") Lrc.parse(it) else Lrc.plain(it) }
            }.getOrNull()
        }
    }
    BackHandler(onBack = onClose)
    fun svc(f: (PlayerService) -> Unit) { PlayerService.instance?.let(f) }
    val max = audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC)

    with(shared) {
        Surface(Modifier.fillMaxSize().sharedBounds(rememberSharedContentState("player"), visible)) {
            Column(Modifier.systemBarsPadding().verticalScroll(rememberScrollState())) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    IconButton(onClose) { Icon(Icons.Filled.KeyboardArrowDown, stringResource(R.string.close_player)) }
                    Text(stringResource(R.string.playing_here), style = MaterialTheme.typography.titleMedium)
                }
                NowPlaying(
                    cover = { m ->
                        if (lyricsOn) Lyrics(lyrics, snap.posMs, m) { ms -> svc { it.seek(ms) } }
                        else SongCover(s, 1024, m.sharedElement(rememberSharedContentState("cover"), visible), 24.dp)
                    },
                    title = s?.title ?: stringResource(R.string.nothing_playing), subtitle = s?.let(::subtitle) ?: "",
                    posMs = snap.posMs, durMs = snap.durMs, playing = snap.playing,
                    shuffle = snap.shuffle, repeat = snap.repeat.name.lowercase(),
                    volume = audio.getStreamVolume(AudioManager.STREAM_MUSIC).toFloat() / max.coerceAtLeast(1),
                    onSeek = { ms -> svc { it.seek(ms) } }, onToggle = { svc { it.toggle() } },
                    onPrev = { svc { it.skip(false) } }, onNext = { svc { it.skip(true) } },
                    onShuffle = { svc { it.setShuffle(!it.queue.shuffle) } },
                    onRepeat = { svc { it.setRepeat(PlayQueue.Repeat.entries[(it.queue.repeat.ordinal + 1) % 3]) } },
                    onVolume = { audio.setStreamVolume(AudioManager.STREAM_MUSIC, (it * max).roundToInt(), 0) },
                ) {
                    IconButton({
                        haptic.performHapticFeedback(if (liked) HapticFeedbackType.ToggleOff else HapticFeedbackType.ToggleOn)
                        svc { it.toggleLike() }; liked = !liked
                    }, enabled = s != null) {
                        Icon(if (liked) Icons.Filled.Favorite else Icons.Filled.FavoriteBorder, stringResource(if (liked) R.string.unlike else R.string.like),
                            tint = if (liked) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                    ToggleButton(lyricsOn, { lyricsOn = !lyricsOn }) {
                        Icon(Ic.Lyrics, stringResource(if (lyricsOn) R.string.hide_lyrics else R.string.show_lyrics),
                            tint = if (lyricsOn) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
                Spacer(Modifier.height(Space.l))
            }
        }
    }
}

/** Lyrics in place of the cover: timed ones follow the song with the current line marked; a tap on a line seeks there. */
@Composable
private fun Lyrics(lrc: Lrc?, posMs: Long, modifier: Modifier, onSeek: (Long) -> Unit) {
    Surface(modifier, shape = androidx.compose.foundation.shape.RoundedCornerShape(24.dp), color = MaterialTheme.colorScheme.surfaceContainerHigh) {
        if (lrc == null || lrc.lines.isEmpty()) {
            EmptyState(Ic.Lyrics, stringResource(R.string.empty_lyrics))
            return@Surface
        }
        val at = lrc.lineAt(posMs)
        val list = rememberLazyListState()
        val motion = LocalMotion.current
        LaunchedEffect(at) { if (at >= 0) maxOf(0, at - 2).let { if (motion) list.animateScrollToItem(it) else list.scrollToItem(it) } }
        val faint = LocalFaint.current
        LazyColumn(state = list, contentPadding = PaddingValues(Space.l), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            itemsIndexed(lrc.lines) { i, line ->
                val now = i == at
                Text(line.text.ifEmpty { "♪" },
                    Modifier.widthIn(max = 600.dp).then(if (lrc.timed) Modifier.clickable { onSeek(line.ms) } else Modifier),
                    style = if (lrc.timed) MaterialTheme.typography.titleLarge else MaterialTheme.typography.bodyLarge,
                    fontWeight = if (now) FontWeight.Bold else null,
                    color = if (now) MaterialTheme.colorScheme.primary
                    else if (lrc.timed) faint else MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}
