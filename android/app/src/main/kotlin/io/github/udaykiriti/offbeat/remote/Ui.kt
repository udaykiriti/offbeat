package io.github.udaykiriti.offbeat.remote

import android.graphics.Bitmap
import android.util.LruCache
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.util.Collections

/** Runs blocking [work] (network, files) off the main thread. */
suspend fun <T> io(work: () -> T): Result<T> = try {
    Result.success(withContext(Dispatchers.IO) { work() })
} catch (e: CancellationException) {
    throw e
} catch (e: Exception) {
    Result.failure(e)
}

fun timeText(ms: Long) = "%d:%02d".format(ms / 60000, ms / 1000 % 60)

/** Covers and thumbnails, from offbeat or from the phone, kept while the app runs. */
object Covers {
    private val cache = object : LruCache<String, Bitmap>(24 shl 20) {
        override fun sizeOf(key: String, value: Bitmap) = value.byteCount
    }
    private val none = Collections.synchronizedSet(HashSet<String>())

    /** [load] gives null for "no cover", remembered; when it throws (offline) the next call tries again. */
    fun get(key: String, load: () -> Bitmap?): Bitmap? {
        cache.get(key)?.let { return it }
        if (key in none) return null
        val b = try { load() } catch (e: Exception) { return null }
        if (b == null) none += key else cache.put(key, b)
        return b
    }
}

@Composable
fun rememberCover(key: String?, load: () -> Bitmap?): ImageBitmap? {
    val image by produceState<ImageBitmap?>(null, key) {
        value = key?.let { k -> io { Covers.get(k, load)?.asImageBitmap() }.getOrNull() }
    }
    return image
}

/** A cover, or a tinted note while there is none. */
@Composable
fun Cover(image: ImageBitmap?, modifier: Modifier, corner: Dp = 8.dp) {
    Box(modifier.clip(RoundedCornerShape(corner)).background(MaterialTheme.colorScheme.secondaryContainer), Alignment.Center) {
        if (image != null) Image(image, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
        else Icon(Ic.Note, null, Modifier.fillMaxSize(0.45f), tint = MaterialTheme.colorScheme.onSecondaryContainer)
    }
}

/** A screen of its own under the app bar; the bottom bar is the app's. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun Screen(
    title: String,
    back: (() -> Unit)? = null,
    actions: @Composable RowScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    Column(Modifier.fillMaxSize()) {
        TopAppBar(
            title = { Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
            navigationIcon = {
                if (back != null) IconButton(back) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
            },
            actions = actions,
        )
        content()
    }
}

/** What plays, its controls and volume: the same for offbeat (Remote) and this phone (Player). */
@Suppress("DEPRECATION")  // shortcut: the value-based Slider; the SliderState one needs its state hoisted out of here
@Composable
fun NowPlaying(
    cover: @Composable (Modifier) -> Unit,
    title: String,
    subtitle: String,
    posMs: Long,
    durMs: Long,
    playing: Boolean,
    shuffle: Boolean,
    repeat: String,
    volume: Float?,
    onSeek: (Long) -> Unit,
    onToggle: () -> Unit,
    onPrev: () -> Unit,
    onNext: () -> Unit,
    onShuffle: () -> Unit,
    onRepeat: () -> Unit,
    onVolume: (Float) -> Unit,
    extra: @Composable RowScope.() -> Unit = {},
) {
    var seeking by remember { mutableStateOf<Float?>(null) }
    var turning by remember { mutableStateOf<Float?>(null) }
    val on = MaterialTheme.colorScheme.primary
    val off = MaterialTheme.colorScheme.onSurfaceVariant
    Column(Modifier.fillMaxWidth().padding(horizontal = 24.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        cover(Modifier.widthIn(max = 360.dp).fillMaxWidth().aspectRatio(1f))
        Spacer(Modifier.size(20.dp))
        Text(title, style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.SemiBold,
            textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
        if (subtitle.isNotEmpty()) Text(subtitle, style = MaterialTheme.typography.bodyLarge, color = off,
            textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
        Spacer(Modifier.size(12.dp))
        val shown = seeking ?: posMs.coerceAtMost(durMs).toFloat()
        Slider(shown, { seeking = it }, Modifier.fillMaxWidth().semantics { contentDescription = "Position" },
            valueRange = 0f..durMs.coerceAtLeast(1).toFloat(), enabled = durMs > 0,
            onValueChangeFinished = { seeking?.let { onSeek(it.toLong()) }; seeking = null })
        Row(Modifier.fillMaxWidth()) {
            Text(timeText(shown.toLong()), style = MaterialTheme.typography.labelMedium, color = off)
            Spacer(Modifier.weight(1f))
            Text(timeText(durMs), style = MaterialTheme.typography.labelMedium, color = off)
        }
        Row(Modifier.fillMaxWidth(), Arrangement.SpaceEvenly, Alignment.CenterVertically) {
            IconButton(onShuffle) { Icon(Ic.Shuffle, if (shuffle) "Shuffle is on" else "Shuffle is off", tint = if (shuffle) on else off) }
            IconButton(onPrev, Modifier.size(56.dp)) { Icon(Ic.Previous, "Previous", Modifier.size(36.dp)) }
            FilledIconButton(onToggle, Modifier.size(76.dp)) {
                Icon(if (playing) Ic.Pause else Icons.Filled.PlayArrow,
                    if (playing) "Pause" else "Play", Modifier.size(40.dp))
            }
            IconButton(onNext, Modifier.size(56.dp)) { Icon(Ic.Next, "Next", Modifier.size(36.dp)) }
            IconButton(onRepeat) {
                Icon(if (repeat == "one") Ic.RepeatOne else Ic.Repeat, "Repeat: $repeat", tint = if (repeat == "off") off else on)
            }
        }
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            if (volume != null) {
                Icon(Ic.Volume, null, tint = off)
                Slider(turning ?: volume, { turning = it }, Modifier.weight(1f).padding(horizontal = 8.dp)
                    .semantics { contentDescription = "Volume" }, onValueChangeFinished = { turning?.let(onVolume); turning = null })
            } else Spacer(Modifier.weight(1f))
            extra()
        }
    }
}

/** A friendly card with an icon, a few words and a button or two. */
@Composable
fun InfoCard(icon: ImageVector, title: String, text: String, modifier: Modifier = Modifier, buttons: @Composable RowScope.() -> Unit = {}) {
    androidx.compose.material3.ElevatedCard(modifier.fillMaxWidth().padding(16.dp)) {
        Column(Modifier.padding(20.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Icon(icon, null, Modifier.size(40.dp), tint = MaterialTheme.colorScheme.primary)
            Text(title, style = MaterialTheme.typography.titleLarge)
            if (text.isNotEmpty()) Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp, Alignment.End), content = buttons)
        }
    }
}
