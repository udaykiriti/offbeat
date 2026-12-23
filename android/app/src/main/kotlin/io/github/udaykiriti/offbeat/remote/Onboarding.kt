package io.github.udaykiriti.offbeat.remote

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch

private class Page(val icon: ImageVector, val title: Int, val text: Int)

private val pages = listOf(
    Page(Ic.Note, R.string.onboard_1_title, R.string.onboard_1_text),
    Page(Ic.Shield, R.string.onboard_2_title, R.string.onboard_2_text),
    Page(Ic.Computer, R.string.onboard_3_title, R.string.onboard_3_text),
)

/** The first run: three short pages, Skip on each. [onDone] once, after which they never show again. */
@Composable
fun Onboarding(onDone: () -> Unit) {
    val pager = rememberPagerState { pages.size }
    val scope = rememberCoroutineScope()
    val motion = LocalMotion.current
    val last = pager.currentPage == pages.size - 1
    Column(Modifier.fillMaxSize().systemBarsPadding().padding(Space.m), horizontalAlignment = Alignment.CenterHorizontally) {
        Row(Modifier.fillMaxWidth(), Arrangement.End) {
            if (!last) TextButton(onDone) { Text(stringResource(R.string.skip)) }
        }
        HorizontalPager(pager, Modifier.weight(1f).widthIn(max = MaxContent)) { i ->
            val p = pages[i]
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(Space.l),
                horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(Space.l, Alignment.CenterVertically)) {
                Surface(Modifier.size(120.dp), CircleShape, MaterialTheme.colorScheme.primaryContainer) {
                    Box(contentAlignment = Alignment.Center) { Icon(p.icon, null, Modifier.size(56.dp), tint = MaterialTheme.colorScheme.primary) }
                }
                Text(stringResource(p.title), style = MaterialTheme.typography.headlineMedium, textAlign = TextAlign.Center)
                Text(stringResource(p.text), style = MaterialTheme.typography.bodyLarge, textAlign = TextAlign.Center,
                    color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
        val where = stringResource(R.string.onboard_page, pager.currentPage + 1, pages.size)
        Row(Modifier.padding(Space.m).clearAndSetSemantics { contentDescription = where }, Arrangement.spacedBy(Space.s)) {
            for (i in pages.indices) Box(Modifier.size(if (i == pager.currentPage) 10.dp else 8.dp).clip(CircleShape)
                .background(if (i == pager.currentPage) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outline))
        }
        Button({ if (last) onDone() else scope.launch { if (motion) pager.animateScrollToPage(pager.currentPage + 1) else pager.scrollToPage(pager.currentPage + 1) } },
            Modifier.widthIn(max = MaxContent).fillMaxWidth().padding(bottom = Space.s)) {
            Text(stringResource(if (last) R.string.get_started else R.string.next_page))
        }
    }
}
