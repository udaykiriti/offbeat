package io.github.udaykiriti.offbeat.remote

import android.content.SharedPreferences
import io.github.udaykiriti.offbeat.remote.player.SoundMode

/** Strings by key: SharedPreferences in the app, a map in tests. */
interface Store {
    fun get(key: String): String?
    fun set(key: String, value: String?)
}

class PrefsStore(private val prefs: SharedPreferences) : Store {
    override fun get(key: String): String? = prefs.all[key]?.toString()
    override fun set(key: String, value: String?) { prefs.edit().apply { if (value == null) remove(key) else putString(key, value) }.apply() }
}

/** What Settings changes. Theme keys and values are docs/themes.md's; the rest is the phone's own. */
data class Settings(
    val mode: ThemeMode = ThemeMode.SYSTEM,
    val accent: Accent = Accent.OFFBEAT,
    val syncLyrics: Boolean = true,
    val gapless: Boolean = true,
    val resume: Boolean = true,
    val animations: Boolean = true,
    val evenVolume: Boolean = true,
    val soundMode: SoundMode = SoundMode.OFF,
    val soundStrength: Int = 70,  // per cent
) {
    fun save(s: Store) {
        s.set(MODE, mode.key)
        s.set(ACCENT, accent.key)
        s.set(LYRICS, syncLyrics.toString())
        s.set(GAPLESS, gapless.toString())
        s.set(RESUME, resume.toString())
        s.set(ANIMATIONS, animations.toString())
        s.set(EVEN_VOLUME, evenVolume.toString())
        s.set(SOUND_MODE, soundMode.key)
        s.set(SOUND_STRENGTH, soundStrength.toString())
    }

    companion object {
        const val MODE = "theme_mode"
        const val ACCENT = "theme_accent"
        const val LYRICS = "sync_lyrics"
        const val GAPLESS = "gapless"
        const val RESUME = "resume"
        const val ANIMATIONS = "animations"
        const val EVEN_VOLUME = "even_volume"
        const val SOUND_MODE = "sound_mode"
        const val SOUND_STRENGTH = "sound_strength"
        const val ONBOARDED = "onboarded"

        fun read(s: Store) = Settings(themeModeOf(s.get(MODE)), accentOf(s.get(ACCENT)),
            s.get(LYRICS) != "false", s.get(GAPLESS) != "false", s.get(RESUME) != "false",
            s.get(ANIMATIONS) != "false", s.get(EVEN_VOLUME) != "false", SoundMode.of(s.get(SOUND_MODE)),
            s.get(SOUND_STRENGTH)?.toIntOrNull()?.coerceIn(0, 100) ?: 70)

        /** The first-run pages: once, and not for someone who paired before they existed (an update from 0.2). */
        fun showOnboarding(s: Store) = s.get(ONBOARDED) == null && s.get("token") == null

        fun onboarded(s: Store) = s.set(ONBOARDED, "true")
    }
}
