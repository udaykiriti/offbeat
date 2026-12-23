package io.github.udaykiriti.offbeat.remote

import android.content.Context
import android.content.Intent
import android.os.Build
import android.provider.Settings as SystemSettings
import android.text.format.Formatter
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import io.github.udaykiriti.offbeat.remote.player.SoundMode
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import java.io.File

private fun ThemeMode.label() = when (this) {
    ThemeMode.SYSTEM -> R.string.mode_system; ThemeMode.LIGHT -> R.string.mode_light
    ThemeMode.DARK -> R.string.mode_dark; ThemeMode.BLACK -> R.string.mode_black
}

private fun Accent.label() = when (this) {
    Accent.OFFBEAT -> R.string.accent_offbeat; Accent.BLUE -> R.string.accent_blue; Accent.TEAL -> R.string.accent_teal
    Accent.GREEN -> R.string.accent_green; Accent.AMBER -> R.string.accent_amber; Accent.ROSE -> R.string.accent_rose
    Accent.COVER -> R.string.accent_cover; Accent.WALLPAPER -> R.string.accent_wallpaper
}

private fun sizeOf(f: File): Long = if (f.isDirectory) f.listFiles().orEmpty().sumOf(::sizeOf) else f.length()

/** Settings: appearance, sync, player, the paired computer, notifications, storage and about. Changes apply at once. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun SettingsScreen(
    settings: Settings, onChange: (Settings) -> Unit, link: Link?, onClose: () -> Unit,
    onForget: (String) -> Unit, snack: (String) -> Unit,
) {
    val ctx = LocalContext.current
    val res = LocalResources.current
    val prefs = remember { ctx.applicationContext.getSharedPreferences("offbeat", Context.MODE_PRIVATE) }
    val scope = rememberCoroutineScope()
    var askForget by remember { mutableStateOf(false) }
    var licences by remember { mutableStateOf(false) }
    var cleared by remember { mutableIntStateOf(0) }
    val sizes by produceState<Pair<Long, Long>?>(null, cleared) {
        value = io {
            val d = ctx.filesDir
            sizeOf(File(d, "lyrics")) to listOf("sync-index.json", "synced-lists.json", "history.jsonl", "queue.txt", "plays.txt").sumOf { sizeOf(File(d, it)) }
        }.getOrNull()
    }
    val version = remember { runCatching { ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName }.getOrNull() ?: "" }
    if (askForget && link != null) ForgetDialog(link.client, { askForget = false }) { onForget(it); snack(it) }
    if (licences) AlertDialog(
        onDismissRequest = { licences = false },
        title = { Text(stringResource(R.string.licences)) },
        text = { Text(stringResource(R.string.licences_text)) },
        confirmButton = { TextButton({ licences = false }) { Text(stringResource(R.string.close)) } },
    )

    Screen(stringResource(R.string.settings), back = onClose) {
        LazyColumn(Modifier.fillMaxWidth()) {
            item { Section(Ic.Palette, R.string.set_appearance) }
            item {
                Text(stringResource(R.string.set_mode), Modifier.padding(horizontal = Space.m, vertical = Space.s),
                    style = MaterialTheme.typography.titleSmall)
                Box(Modifier.selectableGroup()) {
                    androidx.compose.foundation.layout.Column {
                        for (m in ThemeMode.entries) Row(Modifier.fillMaxWidth().heightIn(min = 48.dp)
                            .selectable(settings.mode == m, role = Role.RadioButton) { onChange(settings.copy(mode = m)) }
                            .padding(horizontal = Space.m), verticalAlignment = Alignment.CenterVertically) {
                            RadioButton(settings.mode == m, null)
                            Text(stringResource(m.label()), Modifier.padding(start = Space.m), style = MaterialTheme.typography.bodyLarge)
                        }
                    }
                }
            }
            item {
                Text(stringResource(R.string.set_accent), Modifier.padding(start = Space.m, end = Space.m, top = Space.m, bottom = Space.s),
                    style = MaterialTheme.typography.titleSmall)
                val dark = isDark(settings.mode)
                FlowRow(Modifier.fillMaxWidth().padding(horizontal = Space.m).selectableGroup(),
                    horizontalArrangement = Arrangement.spacedBy(Space.s), verticalArrangement = Arrangement.spacedBy(Space.s)) {
                    for (a in Accent.entries.take(6)) {
                        val on = settings.accent == a
                        val name = stringResource(a.label())
                        Box(Modifier.size(48.dp).clip(CircleShape).background(Color(if (dark) a.dark else a.light))
                            .then(if (on) Modifier.border(3.dp, MaterialTheme.colorScheme.onSurface, CircleShape) else Modifier)
                            .selectable(on, role = Role.RadioButton) { onChange(settings.copy(accent = a)) }
                            .semantics { contentDescription = name }, Alignment.Center) {
                            if (on) Icon(Icons.Filled.Check, null, tint = Color(onAccent(if (dark) a.dark else a.light, !dark)))
                        }
                    }
                }
                FlowRow(Modifier.fillMaxWidth().padding(horizontal = Space.m, vertical = Space.s), horizontalArrangement = Arrangement.spacedBy(Space.s)) {
                    FilterChip(settings.accent == Accent.COVER, { onChange(settings.copy(accent = Accent.COVER)) },
                        { Text(stringResource(R.string.accent_cover)) })
                    if (Build.VERSION.SDK_INT >= 31) FilterChip(settings.accent == Accent.WALLPAPER,
                        { onChange(settings.copy(accent = Accent.WALLPAPER)) }, { Text(stringResource(R.string.accent_wallpaper)) })
                }
                if (settings.accent == Accent.COVER) Hint(R.string.accent_cover_hint)
            }
            item {
                SwitchRow(stringResource(R.string.set_animations), stringResource(R.string.set_animations_text), settings.animations) {
                    onChange(settings.copy(animations = it))
                }
            }

            item { Section(Ic.Sync, R.string.set_sync) }
            item { Row2(stringResource(R.string.set_wifi_only), stringResource(R.string.set_wifi_only_text)) }
            item {
                SwitchRow(stringResource(R.string.set_sync_lyrics), stringResource(R.string.set_sync_lyrics_text), settings.syncLyrics) {
                    onChange(settings.copy(syncLyrics = it))
                }
            }
            item {
                Row2(stringResource(R.string.set_sync_defaults), stringResource(R.string.set_sync_defaults_text)) {
                    TextButton({ prefs.edit().remove("sync_chosen").apply(); snack(res.getString(R.string.set_sync_defaults_done)) }) {
                        Text(stringResource(R.string.reset))
                    }
                }
            }

            item { Section(Icons.Filled.PlayArrow, R.string.set_player) }
            item {
                SwitchRow(stringResource(R.string.set_gapless), stringResource(R.string.set_gapless_text), settings.gapless) {
                    onChange(settings.copy(gapless = it))
                }
            }
            item {
                SwitchRow(stringResource(R.string.set_even_volume), stringResource(R.string.set_even_volume_text), settings.evenVolume) {
                    onChange(settings.copy(evenVolume = it))
                }
            }
            item {
                Text(stringResource(R.string.set_sound_mode), Modifier.padding(start = Space.m, end = Space.m, top = Space.m, bottom = Space.s),
                    style = MaterialTheme.typography.titleSmall)
                Box(Modifier.selectableGroup()) {
                    androidx.compose.foundation.layout.Column {
                        for (m in SoundMode.available()) Row(Modifier.fillMaxWidth().heightIn(min = 48.dp)
                            .selectable(settings.soundMode == m, role = Role.RadioButton) { onChange(settings.copy(soundMode = m)) }
                            .padding(horizontal = Space.m), verticalAlignment = Alignment.CenterVertically) {
                            RadioButton(settings.soundMode == m, null)
                            Text(stringResource(m.label()), Modifier.padding(start = Space.m), style = MaterialTheme.typography.bodyLarge)
                        }
                    }
                }
                if (settings.soundMode != SoundMode.OFF) {
                    val name = stringResource(R.string.set_sound_strength, settings.soundStrength)
                    Text(name, Modifier.padding(start = Space.m, end = Space.m, top = Space.s), style = MaterialTheme.typography.bodyMedium)
                    androidx.compose.material3.Slider(settings.soundStrength.toFloat(),
                        { onChange(settings.copy(soundStrength = kotlin.math.round(it).toInt())) },
                        Modifier.padding(horizontal = Space.m).semantics { contentDescription = name }, valueRange = 0f..100f, steps = 19)
                }
                Hint(R.string.set_sound_mode_hint)
            }
            item {
                SwitchRow(stringResource(R.string.set_resume), stringResource(R.string.set_resume_text), settings.resume) {
                    onChange(settings.copy(resume = it))
                }
            }

            item { Section(Ic.Computer, R.string.set_computer) }
            item {
                if (link == null) Row2(stringResource(R.string.set_not_paired), stringResource(R.string.set_not_paired_text))
                else Row2(link.host.ifEmpty { stringResource(R.string.app_name) }, prefs.getString("address", "") ?: "") {
                    OutlinedButton({ askForget = true }) { Text(stringResource(R.string.forget)) }
                }
            }

            item { Section(Icons.Filled.Notifications, R.string.set_notifications) }
            item {
                Row2(stringResource(R.string.set_notifications_text), "") {
                    TextButton({
                        ctx.startActivity(Intent(SystemSettings.ACTION_APP_NOTIFICATION_SETTINGS)
                            .putExtra(SystemSettings.EXTRA_APP_PACKAGE, ctx.packageName))
                    }) { Text(stringResource(R.string.open_settings)) }
                }
            }

            item { Section(Ic.Storage, R.string.set_storage) }
            item {
                val s = sizes
                Row2(stringResource(R.string.set_lyrics_cache),
                    if (s == null) "…" else Formatter.formatShortFileSize(ctx, s.first)) {
                    TextButton({
                        scope.launch {
                            io { File(ctx.filesDir, "lyrics").deleteRecursively() }
                            cleared++
                            snack(res.getString(R.string.set_lyrics_cleared))
                        }
                    }, enabled = (s?.first ?: 0) > 0) { Text(stringResource(R.string.clear)) }
                }
                Row2(stringResource(R.string.set_index), if (s == null) "…" else Formatter.formatShortFileSize(ctx, s.second))
            }

            item { Section(Icons.Filled.Info, R.string.set_about) }
            item { Row2(stringResource(R.string.app_name), stringResource(R.string.version, version)) }
            item {
                var crash by remember { mutableStateOf<String?>(null) }
                LaunchedEffect(Unit) { crash = io { CrashLog.file(ctx).takeIf { it.exists() }?.readText() }.getOrNull() }
                crash?.let { text ->
                    Row2(stringResource(R.string.crash_last), text.lineSequence().first()) {
                        Row {
                            TextButton({
                                ctx.getSystemService(android.content.ClipboardManager::class.java)
                                    .setPrimaryClip(android.content.ClipData.newPlainText("offbeat crash", text))
                                snack(res.getString(R.string.crash_copied))
                            }) { Text(stringResource(R.string.copy)) }
                            TextButton({ scope.launch { io { CrashLog.file(ctx).delete() }; crash = null } }) { Text(stringResource(R.string.clear)) }
                        }
                    }
                    Hint(R.string.crash_hint)
                }
            }
            item { Row2(stringResource(R.string.privacy), stringResource(R.string.privacy_text)) }
            item {
                Row2(stringResource(R.string.licences), stringResource(R.string.licences_short)) {
                    TextButton({ licences = true }) { Text(stringResource(R.string.show)) }
                }
            }
        }
    }
}

private fun SoundMode.label() = when (this) {
    SoundMode.OFF -> R.string.sound_off
    SoundMode.VOCAL -> R.string.sound_vocal
    SoundMode.NIGHT -> R.string.sound_night
}

@Composable
private fun Section(icon: ImageVector, title: Int) {
    HorizontalDivider(Modifier.padding(top = Space.s))
    Row(Modifier.fillMaxWidth().padding(start = Space.m, end = Space.m, top = Space.m, bottom = Space.xs),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Space.m)) {
        Icon(icon, null, Modifier.size(20.dp), tint = MaterialTheme.colorScheme.primary)
        Text(stringResource(title), Modifier.semantics { heading() }, style = MaterialTheme.typography.titleMedium,
            color = MaterialTheme.colorScheme.primary)
    }
}

@Composable
private fun Hint(text: Int) {
    Text(stringResource(text), Modifier.padding(horizontal = Space.m, vertical = Space.xs), style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant)
}

/** A setting's name, a line under it and an optional button. */
@Composable
private fun Row2(title: String, text: String, trailing: (@Composable () -> Unit)? = null) {
    ListItem(
        headlineContent = { Text(title) },
        supportingContent = if (text.isEmpty()) null else ({ Text(text) }),
        trailingContent = trailing,
    )
}

/** A whole row that switches, with the toggle tick. */
@Composable
private fun SwitchRow(title: String, text: String, on: Boolean, onChange: (Boolean) -> Unit) {
    val haptic = LocalHapticFeedback.current
    ListItem(
        modifier = Modifier.toggleable(on, role = Role.Switch) {
            haptic.performHapticFeedback(if (it) HapticFeedbackType.ToggleOn else HapticFeedbackType.ToggleOff)
            onChange(it)
        },
        headlineContent = { Text(title) },
        supportingContent = { Text(text) },
        trailingContent = { Switch(on, null) },
    )
}
