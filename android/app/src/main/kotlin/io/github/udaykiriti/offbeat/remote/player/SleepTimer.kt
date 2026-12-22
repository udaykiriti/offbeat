package io.github.udaykiriti.offbeat.remote.player

/**
 * The phone player's sleep timer, without Android types so it is tested on the JVM: a stop [set] minutes from
 * [now], or at the end of the song playing. The last [FADE_MS] of a timed stop fade the volume down to nothing.
 */
class SleepTimer(private val now: () -> Long) {
    private var endsAt = 0L  // 0: no timed stop
    var endOfSong = false; private set

    /** Stops [minutes] from now; 0 turns the timer off. */
    fun set(minutes: Int) { endsAt = if (minutes > 0) now() + minutes * 60_000L else 0; endOfSong = false }
    fun setEndOfSong() { endsAt = 0; endOfSong = true }
    fun cancel() { endsAt = 0; endOfSong = false }

    val on get() = endsAt > 0 || endOfSong

    /** What is left of a timed stop; null without one. */
    fun leftMs(): Long? = if (endsAt > 0) (endsAt - now()).coerceAtLeast(0) else null

    /** 1 until the last [FADE_MS], then down to 0 at the stop. */
    fun volume(): Float = leftMs()?.let { (it.toFloat() / FADE_MS).coerceIn(0f, 1f) } ?: 1f

    /** The timed stop is reached: pause now. */
    fun due() = endsAt > 0 && now() >= endsAt

    /** At a song's end: true, once, when the player should pause there instead of going on. */
    fun stopsAtSongEnd(): Boolean = endOfSong.also { if (it) cancel() }

    companion object {
        const val FADE_MS = 10_000L
        /** The bottom sheet's choices in minutes; 0 is Off. End of this song is its own. */
        val CHOICES = listOf(0, 15, 30, 45, 60, 120)
    }
}
