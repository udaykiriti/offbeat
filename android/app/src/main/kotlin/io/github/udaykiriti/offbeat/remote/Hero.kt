package io.github.udaykiriti.offbeat.remote

import android.graphics.Bitmap
import android.os.SystemClock
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.basicMarquee
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ColorMatrix
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.roundToInt

/** [b] at 24 × 24, as docs/themes.md "Cover colours" reads a cover. Blocking. */
fun pixels24(b: Bitmap): IntArray {
    val soft = if (b.config == Bitmap.Config.HARDWARE) b.copy(Bitmap.Config.ARGB_8888, false) else b
    val small = Bitmap.createScaledBitmap(soft, 24, 24, true)
    return IntArray(24 * 24).also { small.getPixels(it, 0, 24, 0, 0, 24, 24) }
}

/** The cover's own colour for this mode (the Cover colours pick), or null for a grey cover or none. */
@Composable
fun rememberTint(image: ImageBitmap?): Color? {
    val mode = resolvedMode(LocalMode.current)
    return produceState<Color?>(null, image, mode) {
        value = image?.let { io { coverAccent(pixels24(it.asAndroidBitmap()), mode) }.getOrNull()?.let(::Color) }
    }.value
}

/** [tint] faded into the background by [strength]; the background without a tint. */
@Composable
fun tintColor(tint: Color?, strength: Float = 0.38f): Color {
    val bg = MaterialTheme.colorScheme.background
    val c by animateColorAsState(tint?.let { Color(mix(bg.toArgb(), it.toArgb(), strength.toDouble())) } ?: bg,
        motion(tween(600, easing = FastOutSlowInEasing)), label = "tint")
    return c
}

/** The page behind a cover: its colour at the top fading into the background; plain background without one. */
@Composable
fun Modifier.tinted(tint: Color?, strength: Float = 0.38f): Modifier {
    val top = tintColor(tint, strength)
    return background(Brush.verticalGradient(0f to top, 0.75f to MaterialTheme.colorScheme.background))
}

/** A colour strip's bytes (docs/protocol-sync.md) as a picture one pixel high, for the seek bar; null for none or a broken one. */
fun stripImage(rgb: ByteArray?): ImageBitmap? =
    rgb?.let(::stripColors)?.let { Bitmap.createBitmap(it, it.size, 1, Bitmap.Config.ARGB_8888).asImageBitmap() }

/**
 * A thin track that thickens under the finger. Drag or tap to set it; [onSet] gets the fraction (0 to 1) on release.
 * TalkBack reads it as a slider, with [label] and [state], and can set it.
 */
@Composable
fun ThinBar(frac: Float, onSet: (Float) -> Unit, label: String, state: (Float) -> String, modifier: Modifier = Modifier,
            enabled: Boolean = true, color: Color = MaterialTheme.colorScheme.onSurface, onDrag: (Float?) -> Unit = {},
            strip: ImageBitmap? = null) {
    var drag by remember { mutableStateOf<Float?>(null) }
    val f = drag ?: frac.coerceIn(0f, 1f)
    val thick by animateDpAsState(if (strip != null) (if (drag != null) 14.dp else 10.dp) else if (drag != null) 8.dp else 4.dp,
        motion(spring()), label = "thick")
    // The strip fades in once read; on a light page its colours darken to 70 %, as offbeat paints it.
    val shown by animateFloatAsState(if (strip != null) 1f else 0f, motion(tween(400)), label = "strip")
    val dim = if (MaterialTheme.colorScheme.background.luminance() > 0.5f)
        ColorFilter.colorMatrix(ColorMatrix().apply { setToScale(0.7f, 0.7f, 0.7f, 1f) }) else null
    fun set(v: Float?) { drag = v; onDrag(v) }
    Box(modifier.fillMaxWidth().height(32.dp)
        .semantics {
            contentDescription = label; stateDescription = state(f)
            progressBarRangeInfo = ProgressBarRangeInfo(f, 0f..1f)
            if (enabled) setProgress { v -> onSet(v.coerceIn(0f, 1f)); true }
        }
        .then(if (!enabled) Modifier else Modifier
            .pointerInput(Unit) { detectTapGestures { o -> onSet((o.x / size.width).coerceIn(0f, 1f)) } }
            .pointerInput(Unit) {
                detectHorizontalDragGestures(
                    onDragStart = { o -> set((o.x / size.width).coerceIn(0f, 1f)) },
                    onDragEnd = { drag?.let(onSet); set(null) },
                    onDragCancel = { set(null) },
                ) { c, dx -> c.consume(); set(((drag ?: 0f) + dx / size.width).coerceIn(0f, 1f)) }
            })
        .drawBehind {
            val h = thick.toPx()
            val y = size.height / 2 - h / 2
            val r = CornerRadius(h / 2)
            drawRoundRect(color.copy(alpha = 0.18f), Offset(0f, y), Size(size.width, h), r)
            val head = Offset(size.width * f, size.height / 2)
            val dot = (if (drag != null) 9.dp else 6.dp).toPx()
            if (strip == null) {
                drawRoundRect(color, Offset(0f, y), Size(size.width * f, h), r)
                drawCircle(color, dot, head)
                return@drawBehind
            }
            // Drawn here, not composed: only the picture is scaled, the played part at full strength, the rest at 38 %.
            val at = IntOffset(0, y.roundToInt())
            val to = IntSize(size.width.roundToInt(), h.roundToInt().coerceAtLeast(1))
            clipPath(Path().apply { addRoundRect(androidx.compose.ui.geometry.RoundRect(0f, y, size.width, y + h, r)) }) {
                drawImage(strip, dstOffset = at, dstSize = to, alpha = 0.38f * shown, colorFilter = dim)
                clipRect(right = head.x) { drawImage(strip, dstOffset = at, dstSize = to, alpha = shown, colorFilter = dim) }
            }
            // White with a dark ring, so it shows on any colour.
            drawCircle(Color.Black.copy(alpha = 0.55f), dot + 2.dp.toPx(), head)
            drawCircle(Color.White, dot, head)
        })
}

/** The seek bar with the times under it; the position is only sent on release. */
@Composable
fun SeekBar(posMs: Long, durMs: Long, onSeek: (Long) -> Unit, modifier: Modifier = Modifier, strip: ImageBitmap? = null) {
    val dur = durMs.coerceAtLeast(1)
    var drag by remember { mutableStateOf<Float?>(null) }
    val off = MaterialTheme.colorScheme.onSurfaceVariant
    val shown = ((drag ?: (posMs.coerceIn(0, dur).toFloat() / dur)) * dur).toLong()
    val res = androidx.compose.ui.platform.LocalResources.current
    Column(modifier) {
        ThinBar(posMs.coerceIn(0, dur).toFloat() / dur, { onSeek((it * dur).toLong()) }, stringResource(R.string.position),
            { res.getString(R.string.time_of, timeText((it * dur).toLong()), timeText(durMs)) }, enabled = durMs > 0, onDrag = { drag = it }, strip = strip)
        Row(Modifier.fillMaxWidth()) {
            Text(timeText(shown), style = MaterialTheme.typography.labelMedium, color = off)
            Spacer(Modifier.weight(1f))
            Text(if (durMs > 0) timeText(durMs) else "", style = MaterialTheme.typography.labelMedium, color = off)
        }
    }
}

/**
 * A cover that follows the finger sideways: past a third of its width it flies out and the next or previous song
 * comes in from the other side; less, and it springs back. A tap is [onTap]. When [song] changes some other way (the
 * buttons, the song ending, the computer) the new cover slides in from the side [travel] says: 1 from the right (next),
 * -1 from the left (previous). After a swipe the swipe has moved it already, so it does not slide twice.
 */
@Composable
fun SwipeArt(song: Any?, travel: () -> Int, onNext: () -> Unit, onPrev: () -> Unit, onTap: (() -> Unit)?, modifier: Modifier,
             content: @Composable (Modifier) -> Unit) {
    val x = remember { Animatable(0f) }
    val scope = rememberCoroutineScope()
    val motion = LocalMotion.current
    val haptic = LocalHapticFeedback.current
    var width by remember { mutableIntStateOf(0) }
    var swipedAt by remember { mutableLongStateOf(0L) }
    var shown by remember { mutableStateOf(song) }
    LaunchedEffect(song) {
        if (shown == song) return@LaunchedEffect
        shown = song
        // The computer answers a swipe a moment later: a change that soon after one is the swipe's own.
        if (!motion || SystemClock.uptimeMillis() - swipedAt < 2500) return@LaunchedEffect
        x.snapTo(travel() * width * 0.4f)
        x.animateTo(0f, tween(340, easing = FastOutSlowInEasing))
    }
    Box(modifier.onSizeChanged { width = it.width }
        .pointerInput(onTap) { if (onTap != null) detectTapGestures { onTap() } }
        .pointerInput(Unit) {
            detectHorizontalDragGestures(
                onDragEnd = {
                    val w = size.width.toFloat()
                    scope.launch {
                        if (abs(x.value) < w / 3) { if (motion) x.animateTo(0f) else x.snapTo(0f); return@launch }
                        val forward = x.value < 0
                        haptic.performHapticFeedback(HapticFeedbackType.SegmentTick)
                        swipedAt = SystemClock.uptimeMillis()
                        if (forward) onNext() else onPrev()
                        if (!motion) { x.snapTo(0f); return@launch }
                        x.animateTo(if (forward) -w * 1.2f else w * 1.2f, tween(160))
                        x.snapTo(if (forward) w * 1.2f else -w * 1.2f)
                        x.animateTo(0f, tween(260, easing = FastOutSlowInEasing))
                    }
                },
                onDragCancel = { scope.launch { if (motion) x.animateTo(0f) else x.snapTo(0f) } },
            ) { c, dx -> c.consume(); scope.launch { x.snapTo(x.value + dx) } }
        }, Alignment.Center) {
        content(Modifier.graphicsLayer {
            translationX = x.value
            val k = (abs(x.value) / size.width.coerceAtLeast(1f)).coerceAtMost(1f)
            alpha = 1f - k * 0.5f; rotationZ = x.value / size.width.coerceAtLeast(1f) * 4f
        })
    }
}

/** The big cover with its soft shadow and rounded corners. */
fun Modifier.artShadow() = shadow(24.dp, RoundedCornerShape(20.dp), clip = false, ambientColor = Color.Black, spotColor = Color.Black)

/** Title and artist, gliding sideways when too long (still when animations are off). */
@Composable
fun TitleBlock(title: String, subtitle: String, modifier: Modifier = Modifier) {
    val motion = LocalMotion.current
    Column(modifier) {
        Text(title, Modifier.then(if (motion) Modifier.basicMarquee(initialDelayMillis = 2000) else Modifier),
            style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold, maxLines = 1,
            overflow = if (motion) TextOverflow.Clip else TextOverflow.Ellipsis)
        if (subtitle.isNotEmpty()) Text(subtitle, Modifier.then(if (motion) Modifier.basicMarquee(initialDelayMillis = 2000) else Modifier),
            style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1,
            overflow = if (motion) TextOverflow.Clip else TextOverflow.Ellipsis)
    }
}

/** Shuffle, previous, the big play button, next, repeat. */
@Composable
fun Transport(
    playing: Boolean, shuffle: Boolean, repeat: String,
    onToggle: () -> Unit, onPrev: () -> Unit, onNext: () -> Unit, onShuffle: () -> Unit, onRepeat: () -> Unit,
) {
    val on = MaterialTheme.colorScheme.primary
    val off = MaterialTheme.colorScheme.onSurfaceVariant
    val haptic = LocalHapticFeedback.current
    // The big button sinks a little under the finger and springs back.
    val press = remember { MutableInteractionSource() }
    val down by press.collectIsPressedAsState()
    val scale by animateFloatAsState(if (down) 0.88f else 1f,
        motion(spring(Spring.DampingRatioMediumBouncy, Spring.StiffnessMedium)), label = "press")
    Row(Modifier.fillMaxWidth(), Arrangement.SpaceBetween, Alignment.CenterVertically) {
        ToggleButton(shuffle, onShuffle) {
            Icon(Ic.Shuffle, stringResource(if (shuffle) R.string.shuffle_on else R.string.shuffle_off), tint = if (shuffle) on else off)
        }
        IconButton({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); onPrev() }, Modifier.size(64.dp)) {
            Icon(Ic.Previous, stringResource(R.string.previous), Modifier.size(40.dp))
        }
        FilledIconButton({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); onToggle() },
            Modifier.size(80.dp).graphicsLayer { scaleX = scale; scaleY = scale }, shape = CircleShape, interactionSource = press) {
            PlayPauseIcon(playing, Modifier.size(40.dp))
        }
        IconButton({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); onNext() }, Modifier.size(64.dp)) {
            Icon(Ic.Next, stringResource(R.string.next), Modifier.size(40.dp))
        }
        ToggleButton(repeat != "off", onRepeat) {
            Icon(if (repeat == "one") Ic.RepeatOne else Ic.Repeat,
                stringResource(when (repeat) { "one" -> R.string.repeat_one; "all" -> R.string.repeat_all; else -> R.string.repeat_off }),
                tint = if (repeat == "off") off else on)
        }
    }
}

/** Volume, 0 to 1, as a quieter thin bar with the speaker icon; set on release. */
@Composable
fun VolumeRow(volume: Float, onVolume: (Float) -> Unit) {
    val muted = MaterialTheme.colorScheme.onSurfaceVariant
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Icon(Ic.Volume, null, Modifier.size(20.dp), tint = muted)
        ThinBar(volume, onVolume, stringResource(R.string.volume), { "${(it * 100).roundToInt()} %" }, Modifier.weight(1f).padding(start = 12.dp),
            color = muted)
    }
}

/**
 * Now playing, the same for offbeat (Remote) and this phone: [top] (a bar of its own), the big cover that swipes to
 * the next or previous song, title and artist with [titleAction] beside them, the seek bar, the controls, volume and
 * [actions] (lyrics, queue...). Background tinted by [tint]. Side by side when wider than tall.
 */
@Composable
fun NowPlaying(
    art: @Composable (Modifier) -> Unit,
    tint: Color?,
    top: @Composable RowScope.() -> Unit,
    title: String, subtitle: String, posMs: Long, durMs: Long, playing: Boolean, shuffle: Boolean, repeat: String, volume: Float?,
    onSeek: (Long) -> Unit, onToggle: () -> Unit, onPrev: () -> Unit, onNext: () -> Unit,
    onShuffle: () -> Unit, onRepeat: () -> Unit, onVolume: (Float) -> Unit,
    onArtTap: (() -> Unit)? = null,
    titleAction: @Composable () -> Unit = {},
    actions: @Composable RowScope.() -> Unit = {},
    fullScreen: Boolean = true,
    strip: ImageBitmap? = null,
) {
    // Which way the last button or swipe went, for the cover's slide; a change long after one is the song ending: forward.
    var asked by remember { mutableStateOf(1 to 0L) }
    val travel = { if (SystemClock.uptimeMillis() - asked.second < 3000) asked.first else 1 }
    val next = { asked = 1 to SystemClock.uptimeMillis(); onNext() }
    val prev = { asked = -1 to SystemClock.uptimeMillis(); onPrev() }
    val controls: @Composable ColumnScope.() -> Unit = {
        Row(verticalAlignment = Alignment.CenterVertically) {
            TitleBlock(title, subtitle, Modifier.weight(1f))
            titleAction()
        }
        Spacer(Modifier.height(Space.m))
        SeekBar(posMs, durMs, onSeek, strip = strip)
        Spacer(Modifier.height(Space.s))
        Transport(playing, shuffle, repeat, onToggle, prev, next, onShuffle, onRepeat)
        if (volume != null) { Spacer(Modifier.height(Space.s)); VolumeRow(volume, onVolume) }
        Row(Modifier.fillMaxWidth().padding(top = Space.xs), Arrangement.SpaceBetween, Alignment.CenterVertically, content = actions)
    }
    val artBox: @Composable (Modifier) -> Unit = { m ->
        SwipeArt(title to subtitle, travel, next, prev, onArtTap, m) { inner -> art(inner.aspectRatio(1f).artShadow()) }
    }
    BoxWithConstraints(Modifier.fillMaxSize().tinted(tint).then(if (fullScreen) Modifier.systemBarsPadding() else Modifier.statusBarsPadding())) {
        if (maxWidth > maxHeight) Column(Modifier.fillMaxSize()) {
            Row(Modifier.fillMaxWidth().height(56.dp).padding(horizontal = Space.xs), verticalAlignment = Alignment.CenterVertically, content = top)
            Row(Modifier.fillMaxSize().padding(horizontal = Space.l, vertical = Space.s), Arrangement.spacedBy(Space.xl), Alignment.CenterVertically) {
                artBox(Modifier.fillMaxHeight().aspectRatio(1f))
                Column(Modifier.weight(1f).widthIn(max = 520.dp), content = controls)
            }
        } else Column(Modifier.fillMaxSize()) {
            Row(Modifier.fillMaxWidth().height(56.dp).padding(horizontal = Space.xs), verticalAlignment = Alignment.CenterVertically, content = top)
            Column(Modifier.fillMaxSize().padding(horizontal = Space.l).padding(bottom = Space.m), horizontalAlignment = Alignment.CenterHorizontally) {
                // The cover takes what the controls leave, so large fonts shrink it instead of pushing the buttons off.
                artBox(Modifier.weight(1f).fillMaxWidth().padding(vertical = Space.m))
                Column(Modifier.widthIn(max = 520.dp), content = controls)
            }
        }
    }
}

/** "Playing on …": where the sound comes from, as a soft pill. */
@Composable
fun SourceChip(text: String, icon: androidx.compose.ui.graphics.vector.ImageVector, modifier: Modifier = Modifier) {
    Row(modifier.background(MaterialTheme.colorScheme.onSurface.copy(alpha = 0.08f), CircleShape)
        .padding(horizontal = 12.dp, vertical = 6.dp), verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Icon(icon, null, Modifier.size(16.dp), tint = MaterialTheme.colorScheme.primary)
        Text(text, style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

