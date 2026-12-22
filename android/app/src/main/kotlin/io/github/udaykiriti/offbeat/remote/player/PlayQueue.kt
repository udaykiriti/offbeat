package io.github.udaykiriti.offbeat.remote.player

import kotlin.random.Random

// Queue order, shuffle and repeat. No Android types, so it is tested on the JVM.
class PlayQueue<T>(private val random: Random = Random.Default) {
    enum class Repeat { OFF, ALL, ONE }

    var items: List<T> = emptyList(); private set
    private var order: List<Int> = emptyList()  // play order: indices into items
    var pos = -1; private set                    // index into order
    var shuffle = false; private set
    var repeat = Repeat.OFF

    val current: T? get() = order.getOrNull(pos)?.let { items[it] }
    /** The current song's place in [items]; -1 when there is none. */
    val currentIndex: Int get() = order.getOrNull(pos) ?: -1

    fun set(list: List<T>, start: Int) {
        items = list
        order = list.indices.toList()
        pos = if (list.isEmpty()) -1 else start.coerceIn(0, list.size - 1)
        if (shuffle) reshuffle()
    }

    fun setShuffle(on: Boolean) {
        if (on == shuffle) return
        shuffle = on
        if (on) reshuffle()
        else { val at = order.getOrNull(pos); order = items.indices.toList(); pos = at ?: -1 }
    }

    // The current song stays first; the rest follow in random order.
    private fun reshuffle() {
        val at = order.getOrNull(pos) ?: return
        order = listOf(at) + items.indices.filter { it != at }.shuffled(random)
        pos = 0
    }

    // What plays after the current song when it ends by itself; null: stop. `user` is a press of Next,
    // which leaves Repeat ONE.
    fun peekNext(user: Boolean = false): Int? = when {
        pos < 0 -> null
        repeat == Repeat.ONE && !user -> pos
        pos + 1 < order.size -> pos + 1
        repeat != Repeat.OFF -> 0
        else -> null
    }

    fun next(user: Boolean = false): T? = peekNext(user)?.let { pos = it; current }

    /** Previous starts the song again past 3 s, or on the first song with nowhere to go back to, like offbeat on the computer. */
    fun restartsOnPrevious(positionMs: Long): Boolean = positionMs > 3000 || (pos == 0 && repeat == Repeat.OFF)

    fun previous(): T? {
        if (pos < 0) return null
        pos = if (pos > 0) pos - 1 else if (repeat != Repeat.OFF) order.size - 1 else 0
        return current
    }

    fun peekNextItem(): T? = peekNext()?.let { items[order[it]] }

    /** The songs after the current one, in the order they will play. */
    fun upcoming(): List<T> = if (pos < 0) emptyList() else order.drop(pos + 1).map { items[it] }

    /** Moves on to the [k]th of [upcoming], as if Next were pressed k + 1 times. */
    fun jump(k: Int): T? {
        if (pos < 0 || k < 0 || pos + 1 + k >= order.size) return null
        pos += 1 + k
        return current
    }
}
