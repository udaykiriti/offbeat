package io.github.udaykiriti.offbeat.remote

import android.graphics.Bitmap
import android.util.LruCache
import androidx.annotation.StringRes
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.Crossfade
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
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
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.lazy.LazyItemScope
import androidx.compose.foundation.lazy.grid.LazyGridItemScope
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
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.withFrameNanos
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asAndroidBitmap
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
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.util.Collections
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.sin

/** Runs blocking [work] (network, files) off the main thread. */
suspend fun <T> io(on: CoroutineDispatcher = Dispatchers.IO, work: () -> T): Result<T> = try {
    Result.success(withContext(on) { work() })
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
    // An eighth of what the app may use, as Android's own guide sizes a bitmap cache: 32 MB on a 256 MB heap.
    private val cache = object : LruCache<String, Bitmap>((Runtime.getRuntime().maxMemory() / 8).toInt()) {
        override fun sizeOf(key: String, value: Bitmap) = value.byteCount
    }
    private val none = Collections.synchronizedSet(HashSet<String>())

    /** Only what is in memory already; never loads. */
    fun peek(key: String): Bitmap? = cache.get(key)

    /** [load] gives null for "no cover", remembered; when it throws (offline) the next call tries again. */
    fun get(key: String, load: () -> Bitmap?): Bitmap? {
        cache.get(key)?.let { return it }
        if (key in none) return null
        val b = try { load() } catch (e: Exception) { return null }
        if (b == null) none += key else cache.put(key, b)
        return b
    }
}

// A few covers at a time: a fast fling no longer queues dozens, and those scrolled away before their turn never load.
private val coverIo = Dispatchers.IO.limitedParallelism(4)

@Composable
fun rememberCover(key: String?, load: () -> Bitmap?): ImageBitmap? {
    // A cover already in memory shows on the first frame, without the placeholder and the fade.
    val image by produceState(remember(key) { key?.let(Covers::peek)?.asImageBitmap() }, key) {
        if (key == null) { value = null; return@produceState }
        Covers.peek(key)?.let { b -> if (value?.asAndroidBitmap() !== b) value = b.asImageBitmap(); return@produceState }
        value = io(coverIo) { Covers.get(key, load)?.asImageBitmap() }.getOrNull()
    }
    return image
}

/** A cover, or a tinted note while there is none; a new cover fades in over the old one. */
@Composable
fun Cover(image: ImageBitmap?, modifier: Modifier, corner: Dp = 8.dp) {
    Box(modifier.clip(RoundedCornerShape(corner)).background(MaterialTheme.colorScheme.secondaryContainer), Alignment.Center) {
        Crossfade(image, animationSpec = motion(tween()), label = "cover") { img ->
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

/** Play or Pause, one shrinking and fading as the other grows in; a plain swap when animations are off. */
@Composable
fun PlayPauseIcon(playing: Boolean, modifier: Modifier = Modifier) {
    val motion = LocalMotion.current
    AnimatedContent(playing, transitionSpec = {
        if (!motion) EnterTransition.None togetherWith ExitTransition.None
        else (scaleIn(tween(220), 0.5f) + fadeIn(tween(220))) togetherWith (scaleOut(tween(180), 0.5f) + fadeOut(tween(180)))
    }, label = "play") { p ->
        Icon(if (p) Ic.Pause else Icons.Filled.PlayArrow, stringResource(if (p) R.string.pause else R.string.play), modifier)
    }
}

/**
 * The place in a loop of 1.8 s that every [LevelBars] on screen reads: one clock for all of them, moved by the app only
 * while the phone plays (and animations are on), so a paused song's bars stand still where they were.
 */
val LocalBeat = compositionLocalOf<androidx.compose.runtime.State<Float>> { mutableFloatStateOf(0f) }

/** [LocalBeat]'s clock: frame by frame while [on], still otherwise. */
@Composable
fun rememberBeat(on: Boolean): androidx.compose.runtime.State<Float> {
    val beat = remember { mutableFloatStateOf(0f) }
    LaunchedEffect(on) {
        if (!on) return@LaunchedEffect
        var last = withFrameNanos { it }
        while (true) withFrameNanos { n -> beat.floatValue = (beat.floatValue + (n - last) / 1.8e9f) % 1f; last = n }
    }
    return beat
}

/** Bar [i]'s height (0 to 1) at [beat]: bounces 2, 3 and 4 times a loop, so the loop never shows a seam. */
fun level(beat: Float, i: Int) = 0.3f + 0.7f * abs(sin((beat * (i + 2) + i * 0.27f) * PI)).toFloat()

/**
 * Three small bars in the accent beside the playing song. Only for show: they are not the sound (that would need
 * the microphone permission). Drawn from [LocalBeat] in the draw phase, so a row never composes again for them.
 */
@Composable
fun LevelBars(modifier: Modifier = Modifier) {
    val beat = LocalBeat.current
    val color = MaterialTheme.colorScheme.primary
    Spacer(modifier.size(14.dp).drawBehind {
        val w = size.width / 5
        for (i in 0..2) {
            val h = size.height * level(beat.value, i)
            drawRoundRect(color, Offset(i * 2 * w, size.height - h), Size(w, h), CornerRadius(w / 2))
        }
    })
}

/** A list item that fades and slides into place when the list changes; simply there when animations are off. */
fun LazyItemScope.animateItemIf(on: Boolean) = if (on) Modifier.animateItem() else Modifier

/** The same for a grid item. */
fun LazyGridItemScope.animateItemIf(on: Boolean) = if (on) Modifier.animateItem() else Modifier

private const val INTRO_MS = 12 * 35f + 220f

/** Time since a list first showed, for [intro]; already over when animations are off. */
@Composable
fun rememberIntro(): androidx.compose.runtime.State<Float> {
    val motion = LocalMotion.current
    val t = remember { Animatable(if (motion) 0f else INTRO_MS) }
    LaunchedEffect(Unit) { t.animateTo(INTRO_MS, tween(INTRO_MS.toInt(), easing = LinearEasing)) }
    return t.asState()
}

/**
 * Item [i] of a list fades and rises in, a little after the one before, while [t] (from [rememberIntro]) runs: only
 * the items there when the list first shows; those scrolled in later are simply there.
 */
fun Modifier.intro(t: androidx.compose.runtime.State<Float>, i: Int) = graphicsLayer {
    val a = ((t.value - minOf(i, 12) * 35f) / 220f).coerceIn(0f, 1f)
    if (a < 1f) { alpha = a; translationY = (1f - a) * 16.dp.toPx() }
}

/** A button that switches something on or off, with the toggle tick under the finger. */
@Composable
fun ToggleButton(on: Boolean, onClick: () -> Unit, enabled: Boolean = true, content: @Composable () -> Unit) {
    val haptic = LocalHapticFeedback.current
    IconButton({ haptic.performHapticFeedback(if (on) HapticFeedbackType.ToggleOff else HapticFeedbackType.ToggleOn); onClick() },
        enabled = enabled, content = content)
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

/** Nothing to show: an icon in a soft circle, an optional [title], one line, and the thing to do about it. */
@Composable
fun EmptyState(icon: ImageVector, text: String, modifier: Modifier = Modifier, title: String? = null, action: String? = null,
               onAction: () -> Unit = {}) {
    Column(modifier.fillMaxWidth().padding(Space.xl), horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(Space.m)) {
        Surface(Modifier.size(88.dp), CircleShape, MaterialTheme.colorScheme.primaryContainer) {
            Box(contentAlignment = Alignment.Center) { Icon(icon, null, Modifier.size(40.dp), tint = MaterialTheme.colorScheme.primary) }
        }
        if (title != null) Text(title, style = MaterialTheme.typography.titleLarge, textAlign = TextAlign.Center)
        Text(text, style = MaterialTheme.typography.bodyLarge, textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant)
        if (action != null) Button(onAction, Modifier.heightIn(min = 48.dp)) { Text(action) }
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
    EmptyState(if (problem == NetProblem.OFF_WIFI) Ic.WifiOff else Ic.Computer, stringResource(problem.words()),
        Modifier.padding(top = Space.xl), title = stringResource(R.string.cant_reach), action = stringResource(R.string.retry), onAction = onRetry)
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
