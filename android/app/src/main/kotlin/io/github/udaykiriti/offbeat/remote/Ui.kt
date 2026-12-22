package io.github.udaykiriti.offbeat.remote

import android.graphics.Bitmap
import android.util.LruCache
import androidx.annotation.StringRes
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.Crossfade
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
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

/** Spacing on the 4 dp grid; content never wider than [MaxContent] so lines stay readable on tablets. */
object Space { val xs = 4.dp; val s = 8.dp; val m = 16.dp; val l = 24.dp; val xl = 32.dp }
val MaxContent = 640.dp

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

/** A cover, or a tinted note while there is none; a new cover fades in over the old one. */
@Composable
fun Cover(image: ImageBitmap?, modifier: Modifier, corner: Dp = 8.dp) {
    Box(modifier.clip(RoundedCornerShape(corner)).background(MaterialTheme.colorScheme.secondaryContainer), Alignment.Center) {
        Crossfade(image, label = "cover") { img ->
            if (img != null) Image(img, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
            else Box(Modifier.fillMaxSize(), Alignment.Center) {
                Icon(Ic.Note, null, Modifier.fillMaxSize(0.45f), tint = MaterialTheme.colorScheme.onSecondaryContainer)
            }
        }
    }
}

/** Opens Settings from the gear of every top-level screen; provided by the app. */
val LocalOpenSettings = staticCompositionLocalOf<(() -> Unit)?> { null }

/** A screen of its own under the app bar; the bottom bar is the app's. Top-level screens (no [back]) get the gear. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun Screen(
    title: String,
    back: (() -> Unit)? = null,
    actions: @Composable RowScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    val settings = LocalOpenSettings.current
    Column(Modifier.fillMaxSize()) {
        TopAppBar(
            title = { Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
            navigationIcon = {
                if (back != null) IconButton(back) { Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.back)) }
            },
            actions = {
                actions()
                if (back == null && settings != null) IconButton(settings) { Icon(Icons.Filled.Settings, stringResource(R.string.settings)) }
            },
        )
        Box(Modifier.fillMaxWidth().weight(1f), Alignment.TopCenter) {
            Column(Modifier.widthIn(max = MaxContent).fillMaxSize(), content = content)
        }
    }
}

/** Play or Pause, the icon turning from one to the other. */
@Composable
fun PlayPauseIcon(playing: Boolean, modifier: Modifier = Modifier) {
    AnimatedContent(playing, transitionSpec = { (scaleIn() + fadeIn()) togetherWith (scaleOut() + fadeOut()) }, label = "play") { p ->
        Icon(if (p) Ic.Pause else Icons.Filled.PlayArrow, stringResource(if (p) R.string.pause else R.string.play), modifier)
    }
}

/** A button that switches something on or off, with the toggle tick under the finger. */
@Composable
fun ToggleButton(on: Boolean, onClick: () -> Unit, enabled: Boolean = true, content: @Composable () -> Unit) {
    val haptic = LocalHapticFeedback.current
    IconButton({ haptic.performHapticFeedback(if (on) HapticFeedbackType.ToggleOff else HapticFeedbackType.ToggleOn); onClick() },
        enabled = enabled, content = content)
}

/** What plays, its controls and volume: the same for offbeat (Remote) and this phone (Player). Two panes when wide. */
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
    val controls: @Composable ColumnScope.() -> Unit = {
        Text(title, style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.SemiBold,
            textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
        if (subtitle.isNotEmpty()) Text(subtitle, style = MaterialTheme.typography.bodyLarge, color = off,
            textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
        Spacer(Modifier.size(Space.m))
        val shown = seeking ?: posMs.coerceAtMost(durMs).toFloat()
        val position = stringResource(R.string.position)
        val at = stringResource(R.string.time_of, timeText(shown.toLong()), timeText(durMs))
        Slider(shown, { seeking = it }, Modifier.fillMaxWidth().semantics { contentDescription = position; stateDescription = at },
            valueRange = 0f..durMs.coerceAtLeast(1).toFloat(), enabled = durMs > 0,
            onValueChangeFinished = { seeking?.let { onSeek(it.toLong()) }; seeking = null })
        Row(Modifier.fillMaxWidth()) {
            Text(timeText(shown.toLong()), style = MaterialTheme.typography.labelMedium, color = off)
            Spacer(Modifier.weight(1f))
            Text(timeText(durMs), style = MaterialTheme.typography.labelMedium, color = off)
        }
        Row(Modifier.fillMaxWidth(), Arrangement.SpaceEvenly, Alignment.CenterVertically) {
            ToggleButton(shuffle, onShuffle) {
                Icon(Ic.Shuffle, stringResource(if (shuffle) R.string.shuffle_on else R.string.shuffle_off), tint = if (shuffle) on else off)
            }
            IconButton(onPrev, Modifier.size(56.dp)) { Icon(Ic.Previous, stringResource(R.string.previous), Modifier.size(36.dp)) }
            FilledIconButton(onToggle, Modifier.size(76.dp)) { PlayPauseIcon(playing, Modifier.size(40.dp)) }
            IconButton(onNext, Modifier.size(56.dp)) { Icon(Ic.Next, stringResource(R.string.next), Modifier.size(36.dp)) }
            ToggleButton(repeat != "off", onRepeat) {
                Icon(if (repeat == "one") Ic.RepeatOne else Ic.Repeat,
                    stringResource(when (repeat) { "one" -> R.string.repeat_one; "all" -> R.string.repeat_all; else -> R.string.repeat_off }),
                    tint = if (repeat == "off") off else on)
            }
        }
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            if (volume != null) {
                Icon(Ic.Volume, null, tint = off)
                val vol = stringResource(R.string.volume)
                Slider(turning ?: volume, { turning = it }, Modifier.weight(1f).padding(horizontal = Space.s)
                    .semantics { contentDescription = vol }, onValueChangeFinished = { turning?.let(onVolume); turning = null })
            } else Spacer(Modifier.weight(1f))
            extra()
        }
    }
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        if (maxWidth >= 600.dp) Row(Modifier.fillMaxWidth().padding(horizontal = Space.l), Arrangement.spacedBy(Space.xl), Alignment.CenterVertically) {
            Box(Modifier.weight(1f), Alignment.Center) { cover(Modifier.widthIn(max = 420.dp).fillMaxWidth().aspectRatio(1f)) }
            Column(Modifier.weight(1f), horizontalAlignment = Alignment.CenterHorizontally, content = controls)
        } else Column(Modifier.fillMaxWidth().padding(horizontal = Space.l), horizontalAlignment = Alignment.CenterHorizontally) {
            cover(Modifier.widthIn(max = 360.dp).fillMaxWidth().aspectRatio(1f))
            Spacer(Modifier.size(20.dp))
            controls()
        }
    }
}

/** A friendly card with an icon, a few words and a button or two. */
@Composable
fun InfoCard(icon: ImageVector, title: String, text: String, modifier: Modifier = Modifier, buttons: @Composable RowScope.() -> Unit = {}) {
    androidx.compose.material3.ElevatedCard(modifier.fillMaxWidth().padding(Space.m)) {
        Column(Modifier.padding(20.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Icon(icon, null, Modifier.size(40.dp), tint = MaterialTheme.colorScheme.primary)
            Text(title, style = MaterialTheme.typography.titleLarge)
            if (text.isNotEmpty()) Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(Space.s, Alignment.End), content = buttons)
        }
    }
}

/** Nothing to show: an icon in a soft circle, one line, and the thing to do about it. */
@Composable
fun EmptyState(icon: ImageVector, text: String, modifier: Modifier = Modifier, action: String? = null, onAction: () -> Unit = {}) {
    Column(modifier.fillMaxWidth().padding(Space.xl), horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(Space.m)) {
        Surface(Modifier.size(72.dp), RoundedCornerShape(36.dp), MaterialTheme.colorScheme.secondaryContainer) {
            Box(contentAlignment = Alignment.Center) { Icon(icon, null, Modifier.size(36.dp), tint = MaterialTheme.colorScheme.primary) }
        }
        Text(text, style = MaterialTheme.typography.bodyLarge, textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant)
        if (action != null) Button(onAction) { Text(action) }
    }
}

/** A network problem in plain words. */
@StringRes
fun NetProblem.words(): Int = when (this) {
    NetProblem.OFF_WIFI -> R.string.err_off_wifi
    NetProblem.NO_ANSWER -> R.string.err_no_answer
    NetProblem.SLOW -> R.string.err_slow
    NetProblem.NOT_PAIRED -> R.string.err_not_paired
    NetProblem.TOO_MANY -> R.string.err_too_many
    NetProblem.REFUSED -> R.string.err_refused
    NetProblem.OTHER -> R.string.err_other
}

/** What went wrong, and Retry. */
@Composable
fun ProblemCard(problem: NetProblem, onRetry: () -> Unit) {
    InfoCard(Ic.Computer, stringResource(R.string.cant_reach), stringResource(problem.words())) {
        Button(onRetry) { Text(stringResource(R.string.retry)) }
    }
}

/** A gently pulsing block standing in for something still loading; still when animations are off. */
@Composable
fun Placeholder(modifier: Modifier) {
    val alpha = if (LocalMotion.current) {
        val t = rememberInfiniteTransition(label = "shimmer")
        t.animateFloat(0.35f, 0.8f, infiniteRepeatable(tween(800), RepeatMode.Reverse), label = "alpha").value
    } else 0.5f
    Box(modifier.graphicsLayer { this.alpha = alpha }.clip(RoundedCornerShape(8.dp)).background(MaterialTheme.colorScheme.surfaceVariant))
}

/** Rows of placeholders while a list loads. */
@Composable
fun PlaceholderRows(rows: Int = 6) {
    Column(Modifier.padding(Space.m), verticalArrangement = Arrangement.spacedBy(Space.m)) {
        repeat(rows) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Space.m)) {
                Placeholder(Modifier.size(48.dp))
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(Space.s)) {
                    Placeholder(Modifier.fillMaxWidth(0.7f).height(14.dp))
                    Placeholder(Modifier.fillMaxWidth(0.4f).height(12.dp))
                }
            }
        }
    }
}

/** A thin bar over the content: shown while the phone is off Wi-Fi, where nothing talks to offbeat. */
@Composable
fun OfflineBanner() {
    Surface(color = MaterialTheme.colorScheme.errorContainer, modifier = Modifier.fillMaxWidth()) {
        Row(Modifier.padding(horizontal = Space.m, vertical = Space.s), verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(Space.s)) {
            Icon(Ic.WifiOff, null, Modifier.size(20.dp))
            Text(stringResource(R.string.banner_off_wifi), style = MaterialTheme.typography.bodyMedium)
        }
    }
}
