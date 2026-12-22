package io.github.udaykiriti.offbeat.remote

import androidx.activity.compose.PredictiveBackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.CancellationException
import kotlin.math.roundToInt

/** A page over another (album, artist, settings): Back with the predictive gesture shrinks it toward the edge first. */
@Composable
fun BackPage(onBack: () -> Unit, content: @Composable () -> Unit) {
    var progress by remember { mutableFloatStateOf(0f) }
    var edgeLeft by remember { mutableStateOf(true) }
    PredictiveBackHandler { events ->
        try {
            events.collect { progress = it.progress; edgeLeft = it.swipeEdge == androidx.activity.BackEventCompat.EDGE_LEFT }
            onBack()
        } catch (e: CancellationException) {
            progress = 0f
            throw e
        }
    }
    Box(Modifier.fillMaxSize().graphicsLayer {
        val s = 1f - progress * 0.1f
        scaleX = s; scaleY = s
        translationX = progress * 32.dp.toPx() * if (edgeLeft) 1 else -1
        shape = RoundedCornerShape(progress * 32.dp.toPx())
        clip = progress > 0f
    }) { content() }
}

/** A heading over a shelf or a list, with an optional action at its end. */
@Composable
fun SectionHeader(title: String, modifier: Modifier = Modifier, action: String? = null, onAction: () -> Unit = {}) {
    Row(modifier.fillMaxWidth().padding(start = Space.m, end = Space.xs, top = Space.l, bottom = Space.s),
        verticalAlignment = Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f), style = MaterialTheme.typography.titleLarge)
        if (action != null) androidx.compose.material3.TextButton(onAction) { Text(action) }
    }
}

/** A horizontal row of tiles under a heading. Tiles go by place, so a song played just now shows first, not off to the left. */
fun <T> LazyListScope.shelf(title: String, items: List<T>, tile: @Composable (T) -> Unit) {
    if (items.isEmpty()) return
    item(key = "h-$title") { SectionHeader(title) }
    item(key = "s-$title") {
        LazyRow(contentPadding = PaddingValues(horizontal = Space.m), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            items(items.size) { tile(items[it]) }
        }
    }
}

/** A square cover (or [round] avatar) with one or two lines under it; the size of shelves and grids. */
@Composable
fun Tile(title: String, subtitle: String?, onClick: () -> Unit, modifier: Modifier = Modifier, round: Boolean = false,
         art: @Composable (Modifier) -> Unit) {
    Column(modifier.clip(RoundedCornerShape(12.dp)).clickable(onClick = onClick).padding(bottom = Space.xs),
        horizontalAlignment = if (round) Alignment.CenterHorizontally else Alignment.Start) {
        art(Modifier.fillMaxWidth().aspectRatio(1f).then(if (round) Modifier.clip(CircleShape) else Modifier))
        Spacer(Modifier.height(Space.s))
        Text(title, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis,
            textAlign = if (round) TextAlign.Center else TextAlign.Start)
        if (!subtitle.isNullOrEmpty()) Text(subtitle, style = MaterialTheme.typography.bodySmall, maxLines = 1,
            overflow = TextOverflow.Ellipsis, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/** Up to four covers as one: a 2 × 2 grid from four, else the first alone, else [icon] on a tinted square. */
@Composable
fun Mosaic(images: List<ImageBitmap?>, modifier: Modifier, corner: androidx.compose.ui.unit.Dp = 12.dp, icon: ImageVector = Ic.QueueMusic) {
    Box(modifier.clip(RoundedCornerShape(corner))) {
        if (images.size >= 4) Column(Modifier.fillMaxSize()) {
            for (r in 0..1) Row(Modifier.weight(1f)) {
                for (c in 0..1) Cover(images[r * 2 + c], Modifier.weight(1f).fillMaxHeight(), 0.dp)
            }
        } else if (images.isNotEmpty()) Cover(images[0], Modifier.fillMaxSize(), 0.dp)
        else Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.primaryContainer), Alignment.Center) {
            Icon(icon, null, Modifier.fillMaxSize(0.4f), tint = MaterialTheme.colorScheme.primary)
        }
    }
}

/** Play and Shuffle, side by side, for an album, artist or list. */
@Composable
fun PlayShuffle(onPlay: () -> Unit, onShuffle: () -> Unit, modifier: Modifier = Modifier) {
    val haptic = LocalHapticFeedback.current
    Row(modifier, Arrangement.spacedBy(12.dp)) {
        Button({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); onPlay() }, Modifier.weight(1f).height(48.dp)) {
            Icon(Icons.Filled.PlayArrow, null)
            Spacer(Modifier.width(Space.s))
            Text(stringResource(R.string.play))
        }
        FilledTonalButton({ haptic.performHapticFeedback(HapticFeedbackType.ContextClick); onShuffle() }, Modifier.weight(1f).height(48.dp)) {
            Icon(Ic.Shuffle, null)
            Spacer(Modifier.width(Space.s))
            Text(stringResource(R.string.shuffle))
        }
    }
}

/**
 * Letters down the right edge of a long list: touch or slide over them to jump. [letters] are the first letters
 * in list order with the index where each starts. A bubble shows the letter under the finger.
 */
@Composable
fun FastScroller(letters: List<Pair<Char, Int>>, onJump: (Int) -> Unit, modifier: Modifier = Modifier) {
    if (letters.size < 2) return
    var at by remember { mutableStateOf<Int?>(null) }
    var height by remember { mutableFloatStateOf(1f) }
    val haptic = LocalHapticFeedback.current
    fun pick(y: Float) {
        val i = (y / height * letters.size).toInt().coerceIn(0, letters.size - 1)
        if (i != at) { at = i; haptic.performHapticFeedback(HapticFeedbackType.SegmentTick); onJump(letters[i].second) }
    }
    Box(modifier.fillMaxHeight().width(28.dp)) {
        Column(Modifier.fillMaxHeight().width(28.dp).padding(vertical = Space.s)
            .clearAndSetSemantics {}  // TalkBack users scroll the list itself; letters would only be noise
            .pointerInput(letters) {
                height = size.height.toFloat()
                detectTapGestures(onPress = { pick(it.y); tryAwaitRelease(); at = null })
            }
            .pointerInput(letters) {
                detectVerticalDragGestures(onDragStart = { pick(it.y) }, onDragEnd = { at = null }, onDragCancel = { at = null }) { c, _ ->
                    c.consume(); pick(c.position.y)
                }
            },
            verticalArrangement = Arrangement.SpaceEvenly, horizontalAlignment = Alignment.CenterHorizontally) {
            for ((i, l) in letters.withIndex()) Text(l.first.toString(), style = MaterialTheme.typography.labelSmall,
                color = if (i == at) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
        }
        at?.let { i ->
            Surface(Modifier.size(56.dp).offset { IntOffset(-64.dp.roundToPx(), ((i + 0.5f) / letters.size * height - 28.dp.toPx()).roundToInt()) },
                CircleShape, MaterialTheme.colorScheme.primary) {
                Box(contentAlignment = Alignment.Center) {
                    Text(letters[i].first.toString(), style = MaterialTheme.typography.headlineSmall, color = MaterialTheme.colorScheme.onPrimary)
                }
            }
        }
    }
}

/** The first letter a list sorts under: A to Z, or # for the rest. */
fun indexLetter(s: String): Char = s.trimStart().firstOrNull()?.uppercaseChar()?.takeIf { it in 'A'..'Z' } ?: '#'

/** A to Z by [name] as [indexLetter] files it, then # (digits, signs, other scripts), so the bar shows each letter once. */
fun <T> byLetter(name: (T) -> String): Comparator<T> =
    compareBy<T> { indexLetter(name(it)) == '#' }.thenBy(String.CASE_INSENSITIVE_ORDER) { name(it).trimStart() }

/** [names] in order -> each letter's first index. */
fun letterIndex(names: List<String>): List<Pair<Char, Int>> {
    val out = ArrayList<Pair<Char, Int>>()
    names.forEachIndexed { i, n -> val l = indexLetter(n); if (out.lastOrNull()?.first != l) out += l to i }
    return out
}
