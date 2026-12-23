package io.github.udaykiriti.offbeat.remote.player

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.util.Size
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.itemsIndexed
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.FavoriteBorder
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.repeatOnLifecycle
import io.github.udaykiriti.offbeat.remote.*
import io.github.udaykiriti.offbeat.remote.R
import kotlinx.coroutines.launch
import java.util.Calendar

/**
 * What the phone's player is doing, read from PlayerService a few times a second while the app is open. Without the
 * place in the song, so it only changes when the song or a button does; [rememberPosition] has the place.
 */
data class Snap(
    val song: Song? = null, val playing: Boolean = false, val durMs: Long = 0,
    val shuffle: Boolean = false, val repeat: PlayQueue.Repeat = PlayQueue.Repeat.OFF,
) {
    companion object {
        fun now(): Snap {
            val p = PlayerService.instance ?: return Snap()
            return Snap(p.queue.current, p.playing, p.durationMs, p.queue.shuffle, p.queue.repeat)
        }
    }
}

/** The place in the phone's song, read 4 times a second while the screen is on; read it only where it is drawn. */
@Composable
fun rememberPosition(): androidx.compose.runtime.State<Long> {
    val lifecycle = androidx.lifecycle.compose.LocalLifecycleOwner.current.lifecycle
    return produceState(PlayerService.instance?.positionMs ?: 0L) {
        lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.RESUMED) {
            while (true) { value = PlayerService.instance?.positionMs ?: 0L; kotlinx.coroutines.delay(250) }
        }
    }
}

val musicPermission = if (Build.VERSION.SDK_INT >= 33) Manifest.permission.READ_MEDIA_AUDIO else Manifest.permission.READ_EXTERNAL_STORAGE

/** The song's cover, or the one drawn for it when it has none. Blocking. */
internal fun thumbnail(ctx: Context, s: Song, px: Int): Bitmap = embedded(ctx, s, px) ?: generatedCover(s, px)

private fun embedded(ctx: Context, s: Song, px: Int): Bitmap? =
    if (Build.VERSION.SDK_INT >= 29) try {
        ctx.contentResolver.loadThumbnail(s.uri, Size(px, px), null)
    } catch (e: Exception) {
        null  // no cover in the file or its album, or a damaged file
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

/** The song's cover at 24 × 24, as docs/themes.md "Cover colours" reads it. Blocking. */
fun coverPixels(ctx: Context, s: Song): IntArray? {
    val b = Covers.get(coverKey(s, 144)) { thumbnail(ctx, s, 144) } ?: return null
    return pixels24(b)
}

/** The song's cover at [px] pixels, loaded off the main thread and kept while the app runs; null while loading. */
@Composable
fun rememberSongCover(song: Song?, px: Int): ImageBitmap? {
    val ctx = LocalContext.current
    return rememberCover(song?.let { coverKey(it, px) }) { thumbnail(ctx, song!!, px) }
}

@Composable
fun SongCover(song: Song?, px: Int, modifier: Modifier, corner: Dp = 8.dp) = Cover(rememberSongCover(song, px), modifier, corner)


fun subtitle(s: Song) = listOf(s.artist, s.album).filter(String::isNotEmpty).joinToString(" · ")

data class Album(val name: String, val artist: String, val songs: List<Song>)
data class Artist(val name: String, val songs: List<Song>, val albums: List<Album>)

// Shuffle buttons hand the player a list already in balanced shuffle order (PlayQueue.balanced).
private fun balanced(songs: List<Song>) = PlayQueue.balanced(songs, kotlin.random.Random.Default, Song::artist, Song::album).map(songs::get)

/**
 * The phone's music, grouped the ways the Library shows it, and what was played here. All of it is worked out when
 * made, which [LoadMusic] does off the main thread: with 10,000 songs the sorting and grouping took a frame or more.
 */
class Music(val songs: List<Song>, val playlists: List<Playlist>, val stats: Map<Long, PlayStats.Entry>, same: Music? = null) {
    val byId: Map<Long, Song> = same?.byId ?: songs.associateBy { it.id }
    val byTitle: List<Song> = same?.byTitle ?: songs.sortedWith(byLetter { it.title })
    val albums: List<Album> = same?.albums ?: songs.groupBy { it.album to it.artist }.map { (k, v) -> Album(k.first, k.second, v) }.sortedWith(byLetter { it.name })
    val artists: List<Artist> = same?.artists ?: albums.groupBy { it.artist }.let { albumsOf ->
        songs.groupBy { it.artist }.map { (k, v) -> Artist(k, v, albumsOf[k].orEmpty()) }.sortedWith(byLetter { it.name })
    }
    val recent = PlayStats.recent(stats, 20).mapNotNull(byId::get)
    /** Only once something was played more than once; before that it would repeat Recently played. */
    val most = if (stats.values.none { it.count > 1 }) emptyList() else PlayStats.most(stats, 20).mapNotNull(byId::get)
    /** Albums played lately first, then the rest. */
    val albumsByPlay = recent.map { it.album to it.artist }.distinct().let { order ->
        albums.sortedBy { a -> order.indexOf(a.name to a.artist).let { if (it < 0) Int.MAX_VALUE else it } }
    }
    fun album(name: String, artist: String) = albums.firstOrNull { it.name == name && it.artist == artist }
    fun artist(name: String) = artists.firstOrNull { it.name == name }
    fun playlist(name: String) = playlists.firstOrNull { it.name == name }

    /** The same songs with new play counts; only the shelves of what was played are worked out again. */
    fun withStats(stats: Map<Long, PlayStats.Entry>) = Music(songs, playlists, stats, this)
}

/** The music tabs' shared state: the music once read, and whether reading failed. Lives with the app, not a tab. */
class MusicState {
    var music by mutableStateOf<Music?>(null)
    var failed by mutableStateOf(false)
    var reload by mutableIntStateOf(0)
    var loadedAt = -1  // the [reload] the music was read for
}

/**
 * The music tabs' state for the app's life. MediaStore says when songs come or go (Wi-Fi sync, a USB copy), and the
 * music is read again a second after the last change; switching tabs no longer reads 10,000 songs each time.
 */
@Composable
fun rememberMusicState(): MusicState {
    val ctx = LocalContext.current
    val state = remember { MusicState() }
    DisposableEffect(ctx) {
        val main = android.os.Handler(android.os.Looper.getMainLooper())
        val again = Runnable { state.reload++ }
        val observer = object : android.database.ContentObserver(main) {
            override fun onChange(selfChange: Boolean) { main.removeCallbacks(again); main.postDelayed(again, 1000) }
        }
        // shortcut: permission is checked by MediaStore when reading; observing needs none.
        ctx.contentResolver.registerContentObserver(android.provider.MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, true, observer)
        onDispose { ctx.contentResolver.unregisterContentObserver(observer); main.removeCallbacks(again) }
    }
    return state
}

/** Reads the music while [active] (only the play counts when read already for this [MusicState.reload]); the old music stays while the new is read. */
@Composable
fun LoadMusic(state: MusicState, active: Boolean) {
    val ctx = LocalContext.current
    LaunchedEffect(state.reload, active) {
        if (!active) return@LaunchedEffect
        val m = state.music
        val r = state.reload
        if (m != null && state.loadedAt == r) {
            // The same songs; only Recently played and Most played may have changed since.
            io { PlayStats(PlayerService.statsFile(ctx)).read() }.onSuccess { if (it != m.stats) state.music = m.withStats(it) }
            return@LaunchedEffect
        }
        io {
            val s = Library.songs(ctx)
            Music(s, Library.playlists(ctx, s), PlayStats(PlayerService.statsFile(ctx)).read())
        }.onSuccess { state.music = it; state.failed = false; state.loadedAt = r }.onFailure { state.failed = true }
    }
}

/** A page over Home or Library: "a" album, "r" artist, "p" playlist, "s" search. Strings, so they survive a turn. */
object Pages {
    private const val SEP = "\u0001"
    fun album(a: Album) = listOf("a", a.name, a.artist).joinToString(SEP)
    fun artist(name: String) = "r$SEP$name"
    fun playlist(name: String) = "p$SEP$name"
    const val SEARCH = "s"
    fun parts(p: String) = p.split(SEP)
}

enum class Shelf(val label: Int) {
    SONGS(R.string.shelf_songs), ALBUMS(R.string.shelf_albums), ARTISTS(R.string.shelf_artists),
    PLAYLISTS(R.string.shelf_playlists), LIKED(R.string.shelf_liked)
}

/** Asks for music access with a card that says why; [content] once allowed. */
@Composable
fun MusicGate(title: String, content: @Composable () -> Unit) {
    val ctx = LocalContext.current
    fun allowed() = ctx.checkSelfPermission(musicPermission) == PackageManager.PERMISSION_GRANTED
    var granted by remember { mutableStateOf(allowed()) }
    var refused by rememberSaveable { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted = it; refused = !it }
    LifecycleResumeEffect(Unit) { granted = allowed(); onPauseOrDispose {} }  // back from the app's settings
    if (granted) return content()
    Screen(title) {
        Column(Modifier.fillMaxSize().padding(Space.l), Arrangement.Center, Alignment.CenterHorizontally) {
            EmptyState(Ic.Library, stringResource(R.string.music_access_why) +
                // Android stops showing its question after it was refused twice; then only Settings can allow it.
                if (refused) "\n\n" + stringResource(R.string.music_access_refused) else "",
                title = stringResource(R.string.music_access_title),
                action = stringResource(R.string.music_access_allow)) { ask.launch(musicPermission) }
            if (refused) TextButton({
                ctx.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", ctx.packageName, null)))
            }) { Text(stringResource(R.string.open_settings)) }
        }
    }
}

/** The music tabs: Home or Library with their stack of pages over them. */
@Composable
fun MusicTab(home: Boolean, state: MusicState, snap: Snap, stack: List<String>, onStack: (List<String>) -> Unit,
             shelf: Shelf, onShelf: (Shelf) -> Unit, onSeeAll: (Shelf) -> Unit) {
    MusicGate(stringResource(if (home) R.string.tab_home else R.string.tab_library)) {
        LoadMusic(state, true)
        val m = state.music
        val open = { p: String -> onStack(stack + p) }
        val top = stack.lastOrNull()
        Box(Modifier.fillMaxSize()) {
            when {
                state.failed && m == null -> Screen(stringResource(R.string.tab_library)) {
                    EmptyState(Ic.Library, stringResource(R.string.music_unreadable), action = stringResource(R.string.retry)) { state.reload++ }
                }
                m == null -> Screen(stringResource(if (home) R.string.tab_home else R.string.tab_library)) { PlaceholderRows() }
                home -> HomeScreen(m, snap, open, onSeeAll)
                else -> LibraryScreen(m, snap, shelf, onShelf, open) { state.reload++ }
            }
            if (m != null && top != null) BackPage({ onStack(stack.dropLast(1)) }) {
                Surface(Modifier.fillMaxSize()) { PageFor(top, m, snap, open) { onStack(stack.dropLast(1)) } }
            }
        }
    }
}

@Composable
private fun PageFor(page: String, m: Music, snap: Snap, open: (String) -> Unit, back: () -> Unit) {
    val p = Pages.parts(page)
    val unknown = stringResource(R.string.unknown)
    when (p[0]) {
        "a" -> m.album(p[1], p[2])?.let { a ->
            DetailPage(a.name.ifEmpty { unknown }, a.artist, a.songs, snap, back, numbered = true,
                onSubtitle = { open(Pages.artist(a.artist)) }) { mod -> SongCover(a.songs.first(), 512, mod, 20.dp) }
        } ?: LaunchedEffect(Unit) { back() }
        "r" -> m.artist(p[1])?.let { ar ->
            val albumsTitle = stringResource(R.string.shelf_albums)
            DetailPage(ar.name.ifEmpty { unknown }, pluralStringResource(R.plurals.albums, ar.albums.size, ar.albums.size), ar.songs, snap, back,
                round = true, line = { it.album }, extra = {
                    if (ar.albums.size > 1) shelf(albumsTitle, ar.albums) { a -> AlbumTile(a, Modifier.width(140.dp)) { open(Pages.album(a)) } }
                }) { mod -> SongCover(ar.songs.first(), 512, mod, 0.dp) }
        } ?: LaunchedEffect(Unit) { back() }
        "p" -> m.playlist(p[1])?.let { pl ->
            DetailPage(pl.name, null, pl.songs, snap, back) { mod -> SongMosaic(pl.songs, mod, 20.dp) }
        } ?: LaunchedEffect(Unit) { back() }
        else -> SearchPage(m, snap, open, back)
    }
}

/** Covers of up to four different albums of [songs]. */
@Composable
fun SongMosaic(songs: List<Song>, modifier: Modifier, corner: Dp = 12.dp) {
    val firsts = remember(songs) { songs.distinctBy { it.album to it.artist }.take(4).let { if (it.size < 4) it.take(1) else it } }
    Mosaic(firsts.map { rememberSongCover(it, 256) }, modifier, corner)
}

@Composable
fun AlbumTile(a: Album, modifier: Modifier = Modifier, onClick: () -> Unit) =
    Tile(a.name.ifEmpty { stringResource(R.string.unknown) }, a.artist, onClick, modifier) { m -> SongCover(a.songs.first(), 384, m, 12.dp) }

@Composable
private fun ArtistTile(a: Artist, modifier: Modifier = Modifier, onClick: () -> Unit) =
    Tile(a.name.ifEmpty { stringResource(R.string.unknown) }, pluralStringResource(R.plurals.songs, a.songs.size, a.songs.size),
        onClick, modifier, round = true) { m -> SongCover(a.songs.first(), 256, m, 0.dp) }

@Composable
private fun PlaylistTile(p: Playlist, modifier: Modifier = Modifier, onClick: () -> Unit) =
    Tile(p.name, pluralStringResource(R.plurals.songs, p.songs.size, p.songs.size), onClick, modifier) { m -> SongMosaic(p.songs, m) }

@Composable
private fun SongTile(s: Song, list: List<Song>, i: Int) {
    val ctx = LocalContext.current
    Tile(s.title, s.artist, { PlayerService.play(ctx, list, i) }, Modifier.width(140.dp)) { m -> SongCover(s, 384, m, 12.dp) }
}

private fun greeting(): Int = when (Calendar.getInstance().get(Calendar.HOUR_OF_DAY)) {
    in 5..11 -> R.string.good_morning; in 12..17 -> R.string.good_afternoon; else -> R.string.good_evening
}

/** Home: big buttons to start, then shelves of what was played, albums, artists and playlists. */
@Composable
private fun HomeScreen(m: Music, snap: Snap, open: (String) -> Unit, onSeeAll: (Shelf) -> Unit) {
    val ctx = LocalContext.current
    val likes = remember { Likes(ctx) }
    val liked = remember(m, snap.song) { m.songs.filter(likes::has) }
    Screen(stringResource(greeting()), actions = {
        IconButton({ open(Pages.SEARCH) }) { Icon(Icons.Filled.Search, stringResource(R.string.search_phone)) }
    }) {
        if (m.songs.isEmpty()) return@Screen EmptyState(Ic.Library, stringResource(R.string.empty_music),
            title = stringResource(R.string.empty_music_title))
        val titles = listOf(R.string.recently_played, R.string.most_played, R.string.shelf_playlists).map { stringResource(it) }
        HandoffCard()  // outside the list: an empty first item would be scrolled past when it fills
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = Space.l)) {
            item {
                Row(Modifier.padding(horizontal = Space.m, vertical = Space.s), Arrangement.spacedBy(12.dp)) {
                    QuickCard(Ic.Shuffle, stringResource(R.string.shuffle_all), pluralStringResource(R.plurals.songs, m.songs.size, m.songs.size),
                        Modifier.weight(1f)) { PlayerService.play(ctx, balanced(m.songs), 0) }
                    QuickCard(Icons.Filled.Favorite, stringResource(R.string.liked_songs), pluralStringResource(R.plurals.songs, liked.size, liked.size),
                        Modifier.weight(1f)) { if (liked.isNotEmpty()) PlayerService.play(ctx, liked, 0) else onSeeAll(Shelf.LIKED) }
                }
            }
            if (m.recent.isEmpty()) item {
                Text(stringResource(R.string.home_first), Modifier.padding(Space.m), style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            shelf(titles[0], m.recent) { s -> SongTile(s, m.recent, m.recent.indexOf(s)) }
            shelf(titles[1], m.most) { s -> SongTile(s, m.most, m.most.indexOf(s)) }
            item(key = "ha") { SectionHeader(stringResource(R.string.shelf_albums), action = stringResource(R.string.see_all)) { onSeeAll(Shelf.ALBUMS) } }
            item(key = "sa") {
                LazyRow(contentPadding = PaddingValues(horizontal = Space.m), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    items(m.albumsByPlay.take(12)) { a -> AlbumTile(a, Modifier.width(140.dp)) { open(Pages.album(a)) } }
                }
            }
            item(key = "hr") { SectionHeader(stringResource(R.string.shelf_artists), action = stringResource(R.string.see_all)) { onSeeAll(Shelf.ARTISTS) } }
            item(key = "sr") {
                LazyRow(contentPadding = PaddingValues(horizontal = Space.m), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    items(m.artists.take(12)) { a -> ArtistTile(a, Modifier.width(104.dp)) { open(Pages.artist(a.name)) } }
                }
            }
            shelf(titles[2], m.playlists) { p -> PlaylistTile(p, Modifier.width(140.dp)) { open(Pages.playlist(p.name)) } }
        }
    }
}

/** A large soft button with an icon, a name and a line under it. */
@Composable
private fun QuickCard(icon: androidx.compose.ui.graphics.vector.ImageVector, title: String, text: String, modifier: Modifier, onClick: () -> Unit) {
    Surface(onClick, modifier.heightIn(min = 72.dp), shape = RoundedCornerShape(16.dp), color = MaterialTheme.colorScheme.primaryContainer) {
        Row(Modifier.padding(horizontal = Space.m, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            Surface(Modifier.size(40.dp), CircleShape, MaterialTheme.colorScheme.primary) {
                Box(contentAlignment = Alignment.Center) { Icon(icon, null, Modifier.size(22.dp), tint = MaterialTheme.colorScheme.onPrimary) }
            }
            Column(Modifier.padding(start = 12.dp)) {
                Text(title, style = MaterialTheme.typography.titleSmall, maxLines = 2)
                Text(text, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1)
            }
        }
    }
}

/** Library: songs, albums, artists, playlists and liked songs. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun LibraryScreen(m: Music, snap: Snap, tab: Shelf, onTab: (Shelf) -> Unit, open: (String) -> Unit, reload: () -> Unit) {
    val ctx = LocalContext.current
    var refreshing by remember { mutableStateOf(false) }
    LaunchedEffect(m) { refreshing = false }
    val motion = LocalMotion.current
    Screen(stringResource(R.string.tab_library), actions = {
        IconButton({ open(Pages.SEARCH) }) { Icon(Icons.Filled.Search, stringResource(R.string.search_phone)) }
    }) {
        LazyRow(contentPadding = PaddingValues(horizontal = Space.m), horizontalArrangement = Arrangement.spacedBy(Space.s)) {
            items(Shelf.entries) { t -> FilterChip(t == tab, { onTab(t) }, { Text(stringResource(t.label)) }) }
        }
        Spacer(Modifier.height(Space.s))
        PullToRefreshBox(refreshing, { refreshing = true; reload() }, Modifier.weight(1f)) {
            val intro = key(tab) { rememberIntro() }  // each shelf's items come in once, when it first shows
            when {
                m.songs.isEmpty() -> EmptyState(Ic.Library, stringResource(R.string.empty_music), title = stringResource(R.string.empty_music_title),
                    action = stringResource(R.string.reload)) { reload() }
                tab == Shelf.SONGS -> SongList(m.byTitle, snap.song?.id, letters = true)
                tab == Shelf.LIKED -> {
                    val likes = remember { Likes(ctx) }
                    val liked = remember(m, snap.song) { m.songs.filter(likes::has) }
                    if (liked.isEmpty()) EmptyState(Icons.Filled.FavoriteBorder, stringResource(R.string.empty_liked),
                        action = stringResource(R.string.shelf_songs)) { onTab(Shelf.SONGS) }
                    else SongList(liked, snap.song?.id)
                }
                tab == Shelf.ALBUMS -> LazyVerticalGrid(GridCells.Adaptive(150.dp), Modifier.fillMaxSize(),
                    contentPadding = PaddingValues(Space.m), horizontalArrangement = Arrangement.spacedBy(Space.m),
                    verticalArrangement = Arrangement.spacedBy(Space.m)) {
                    itemsIndexed(m.albums, key = { _, it -> it.name + "\u0001" + it.artist }) { i, a ->
                        AlbumTile(a, animateItemIf(motion).intro(intro, i)) { open(Pages.album(a)) }
                    }
                }
                tab == Shelf.ARTISTS -> LazyVerticalGrid(GridCells.Adaptive(104.dp), Modifier.fillMaxSize(),
                    contentPadding = PaddingValues(Space.m), horizontalArrangement = Arrangement.spacedBy(Space.m),
                    verticalArrangement = Arrangement.spacedBy(Space.m)) {
                    itemsIndexed(m.artists, key = { _, it -> it.name }) { i, a ->
                        ArtistTile(a, animateItemIf(motion).intro(intro, i)) { open(Pages.artist(a.name)) }
                    }
                }
                else -> if (m.playlists.isEmpty()) EmptyState(Ic.QueueMusic, stringResource(R.string.empty_playlists))
                else LazyColumn(Modifier.fillMaxSize()) {
                    itemsIndexed(m.playlists, key = { _, it -> it.name }) { i, p ->
                        ListItem(
                            modifier = animateItemIf(motion).intro(intro, i).clickable { open(Pages.playlist(p.name)) },
                            leadingContent = { SongMosaic(p.songs, Modifier.size(56.dp), 8.dp) },
                            headlineContent = { Text(p.name, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                            supportingContent = { Text(pluralStringResource(R.plurals.songs, p.songs.size, p.songs.size)) },
                        )
                    }
                }
            }
        }
    }
}

/** Songs to tap and play, from the one tapped on; [letters] adds the A-Z jump bar. */
@Composable
private fun SongList(list: List<Song>, playingId: Long?, letters: Boolean = false) {
    val ctx = LocalContext.current
    val state = rememberLazyListState()
    val index = remember(list) { if (letters && list.size > 30) letterIndex(list.map { it.title }) else emptyList() }
    val scope = rememberCoroutineScope()
    val intro = rememberIntro()
    Box(Modifier.fillMaxSize()) {
        LazyColumn(Modifier.fillMaxSize().padding(end = if (index.isEmpty()) 0.dp else 20.dp), state) {
            item {
                Row(Modifier.fillMaxWidth().padding(start = Space.m, end = Space.s), verticalAlignment = Alignment.CenterVertically) {
                    Text(pluralStringResource(R.plurals.songs, list.size, list.size), Modifier.weight(1f),
                        style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    TextButton({ PlayerService.play(ctx, balanced(list), 0) }) {
                        Icon(Ic.Shuffle, null, Modifier.size(18.dp)); Spacer(Modifier.width(Space.s)); Text(stringResource(R.string.shuffle))
                    }
                }
            }
            itemsIndexed(list, key = { i, s -> "$i-${s.id}" }) { i, s ->  // a playlist may hold a song twice
                SongRow(s, playingId == s.id, Modifier.intro(intro, i + 1)) { PlayerService.play(ctx, list, i) }
            }
        }
        if (index.isNotEmpty()) FastScroller(index, { i -> scope.launch { state.scrollToItem(i + 1) } }, Modifier.align(Alignment.CenterEnd))
    }
}

/** A song: cover, title, artist and album, length; the playing one in the accent, with the moving bars. */
@Composable
fun SongRow(s: Song, current: Boolean, modifier: Modifier = Modifier, line: String = subtitle(s), onClick: () -> Unit) {
    ListItem(
        modifier = modifier.clickable(onClick = onClick),
        leadingContent = { SongCover(s, 144, Modifier.size(48.dp)) },
        headlineContent = {
            Row(verticalAlignment = Alignment.CenterVertically) {
                if (current) LevelBars(Modifier.padding(end = Space.s))
                Text(s.title, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    color = if (current) MaterialTheme.colorScheme.primary else Color.Unspecified, fontWeight = if (current) FontWeight.SemiBold else null)
            }
        },
        supportingContent = { if (line.isNotEmpty()) Text(line, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        trailingContent = { Text(timeText(s.durationMs), style = MaterialTheme.typography.labelMedium) },
        colors = ListItemDefaults.colors(containerColor = Color.Transparent),
    )
}

/**
 * An album, artist or playlist: a big cover over its own colour that shrinks and fades as the list scrolls, its
 * name, Play and Shuffle, [extra] (an artist's albums), then the songs, numbered for an album.
 */
@Composable
private fun DetailPage(
    title: String, subtitle: String?, songs: List<Song>, snap: Snap, onBack: () -> Unit,
    numbered: Boolean = false, round: Boolean = false, onSubtitle: (() -> Unit)? = null, line: (Song) -> String = ::subtitle,
    extra: LazyListScope.() -> Unit = {}, art: @Composable (Modifier) -> Unit,
) {
    val ctx = LocalContext.current
    val state = rememberLazyListState()
    val image = rememberSongCover(songs.firstOrNull(), 144)
    val tint = rememberTint(image)
    val headerPx = with(LocalDensity.current) { 320.dp.toPx() }
    val k by remember { derivedStateOf { if (state.firstVisibleItemIndex > 0) 1f else (state.firstVisibleItemScrollOffset / headerPx).coerceIn(0f, 1f) } }
    val total = songs.sumOf { it.durationMs }
    Box(Modifier.fillMaxSize()) {
        LazyColumn(Modifier.fillMaxSize(), state, contentPadding = PaddingValues(bottom = Space.l)) {
            item {
                Column(Modifier.fillMaxWidth().tinted(tint, 0.5f).statusBarsPadding().padding(top = 56.dp, start = Space.l, end = Space.l),
                    horizontalAlignment = Alignment.CenterHorizontally) {
                    Box(Modifier.size(232.dp).graphicsLayer {
                        val s = 1f - k * 0.2f; scaleX = s; scaleY = s; alpha = 1f - k; translationY = state.firstVisibleItemScrollOffset * 0.4f
                    }) {
                        art(Modifier.fillMaxSize().then(if (round) Modifier.clip(CircleShape) else Modifier.artShadow()))
                    }
                    Spacer(Modifier.height(20.dp))
                    Text(title, style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold, textAlign = TextAlign.Center,
                        maxLines = 2, overflow = TextOverflow.Ellipsis)
                    if (!subtitle.isNullOrEmpty()) Text(subtitle, Modifier.clip(RoundedCornerShape(8.dp))
                        .then(if (onSubtitle != null) Modifier.clickable(onClick = onSubtitle) else Modifier).padding(horizontal = Space.s, vertical = 2.dp),
                        style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, textAlign = TextAlign.Center)
                    Text(stringResource(R.string.count_and_size, pluralStringResource(R.plurals.songs, songs.size, songs.size), minutes(total)),
                        Modifier.padding(top = Space.xs), style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    PlayShuffle({ PlayerService.play(ctx, songs, 0) }, { PlayerService.play(ctx, balanced(songs), 0) },
                        Modifier.widthIn(max = 420.dp).padding(vertical = Space.m))
                }
            }
            extra()
            if (numbered) itemsIndexed(songs, key = { i, s -> "$i-${s.id}" }) { i, s ->
                TrackRow(i + 1, s, snap.song?.id == s.id, s.artist != subtitle) { PlayerService.play(ctx, songs, i) }
            } else itemsIndexed(songs, key = { i, s -> "$i-${s.id}" }) { i, s ->
                SongRow(s, snap.song?.id == s.id, line = line(s)) { PlayerService.play(ctx, songs, i) }
            }
        }
        // The bar over the page: only the back arrow at first, the name and a background once the cover scrolled away.
        Row(Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.surface.copy(alpha = k)).statusBarsPadding().height(56.dp)
            .padding(horizontal = Space.xs), verticalAlignment = Alignment.CenterVertically) {
            IconButton(onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.back)) }
            Text(title, Modifier.graphicsLayer { alpha = k }, style = MaterialTheme.typography.titleLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}

@Composable
private fun minutes(ms: Long): String {
    val min = ((ms + 30000) / 60000).toInt()
    return pluralStringResource(R.plurals.minutes, min, min)
}

/** An album's song: its number (the moving bars for the playing one), title, the artist when it differs, length. */
@Composable
private fun TrackRow(n: Int, s: Song, current: Boolean, showArtist: Boolean, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth().clickable(onClick = onClick).heightIn(min = 56.dp).padding(horizontal = Space.m, vertical = Space.s),
        verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.width(32.dp), Alignment.CenterStart) {
            if (current) LevelBars(Modifier.size(16.dp))
            else Text("$n", style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Column(Modifier.weight(1f)) {
            Text(s.title, style = MaterialTheme.typography.bodyLarge, maxLines = 1, overflow = TextOverflow.Ellipsis,
                color = if (current) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
                fontWeight = if (current) FontWeight.SemiBold else null)
            if (showArtist && s.artist.isNotEmpty()) Text(s.artist, style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Text(timeText(s.durationMs), style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/** Search across the phone's music: songs, albums and artists whose names hold every word typed. */
@Composable
private fun SearchPage(m: Music, snap: Snap, open: (String) -> Unit, onBack: () -> Unit) {
    val ctx = LocalContext.current
    var query by rememberSaveable { mutableStateOf("") }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    val words = query.lowercase().split(' ').filter(String::isNotEmpty)
    fun hit(vararg s: String) = words.isNotEmpty() && words.all { w -> s.any { it.lowercase().contains(w) } }
    val songs = remember(query, m) { m.byTitle.filter { hit(it.title, it.artist, it.album) }.take(50) }
    val albums = remember(query, m) { m.albums.filter { hit(it.name, it.artist) } }
    val artists = remember(query, m) { m.artists.filter { hit(it.name) } }
    Column(Modifier.fillMaxSize().statusBarsPadding()) {
        Row(Modifier.fillMaxWidth().padding(Space.s), verticalAlignment = Alignment.CenterVertically) {
            IconButton(onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.back)) }
            TextField(query, { query = it }, Modifier.weight(1f).focusRequester(focus), singleLine = true,
                placeholder = { Text(stringResource(R.string.search_phone_hint)) },
                trailingIcon = { if (query.isNotEmpty()) IconButton({ query = "" }) { Icon(Icons.Filled.Close, stringResource(R.string.clear)) } },
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search), shape = CircleShape,
                colors = TextFieldDefaults.colors(focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent))
        }
        if (words.isNotEmpty() && songs.isEmpty() && albums.isEmpty() && artists.isEmpty())
            EmptyState(Icons.Filled.Search, stringResource(R.string.nothing_found))
        val titles = listOf(R.string.shelf_artists, R.string.shelf_albums).map { stringResource(it) }
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = Space.l)) {
            shelf(titles[0], artists) { a -> ArtistTile(a, Modifier.width(104.dp)) { open(Pages.artist(a.name)) } }
            shelf(titles[1], albums) { a -> AlbumTile(a, Modifier.width(140.dp)) { open(Pages.album(a)) } }
            if (songs.isNotEmpty()) item { SectionHeader(stringResource(R.string.shelf_songs)) }
            itemsIndexed(songs, key = { _, s -> s.id }) { i, s -> SongRow(s, snap.song?.id == s.id) { PlayerService.play(ctx, songs, i) } }
        }
    }
}
