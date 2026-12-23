package io.github.udaykiriti.offbeat.remote.player

import kotlin.random.Random

// Queue order, shuffle and repeat. No Android types, so it is tested on the JVM.
// `artist` and `album` let shuffle keep songs of one artist and of one album apart; blank: a group of its own.
class PlayQueue<T>(
    private val random: Random = Random.Default,
    private val artist: (T) -> String = { "" },
    private val album: (T) -> String = { "" },
) {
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

    /** Another device's queue in its own play order; [shuffled] only says that it was shuffled there. */
    fun setAsIs(list: List<T>, start: Int, shuffled: Boolean) {
        shuffle = false
        set(list, start)
        shuffle = shuffled  // turning it off later keeps this order
    }

    /** Every song in the order it plays; [pos] is the current one's place in it. */
    fun playOrder(): List<T> = order.map { items[it] }

    fun setShuffle(on: Boolean) {
        if (on == shuffle) return
        shuffle = on
        if (on) reshuffle()
        else { val at = order.getOrNull(pos); order = items.indices.toList(); pos = at ?: -1 }
    }

    // The current song stays first; the rest follow in a balanced shuffle.
    private fun reshuffle() {
        val at = order.getOrNull(pos) ?: return
        val rest = items.indices.filter { it != at }
        order = listOf(at) + balanced(rest.map { items[it] }, random, artist, album).map { rest[it] }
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

    /** Back to the first song of the play order, for Play after the queue ran out. */
    fun rewind() { if (order.isNotEmpty()) pos = 0 }

    fun peekNextItem(): T? = peekNext()?.let { items[order[it]] }

    /** The songs after the current one, in the order they will play. */
    fun upcoming(): List<T> = if (pos < 0) emptyList() else order.drop(pos + 1).map { items[it] }

    /** Moves on to the [k]th of [upcoming], as if Next were pressed k + 1 times. */
    fun jump(k: Int): T? {
        if (pos < 0 || k < 0 || pos + 1 + k >= order.size) return null
        pos += 1 + k
        return current
    }

    companion object {
        /**
         * Balanced shuffle, as offbeat's desktop `spread` in src/recommend (docs/algorithms.md): each artist's songs
         * at evenly spaced places with a random start and a little jitter, albums spread the same way inside an
         * artist, all merged by place; then a song next to one by the same artist swaps with a nearby one that fits.
         * Returns a permutation of the indices of [items]. O(n log n).
         */
        fun <T> balanced(items: List<T>, random: Random, artist: (T) -> String, album: (T) -> String): List<Int> {
            val keys = items.map(artist)
            val order = spread(items.indices.toList(), keys, random) { members ->
                spread(members, members.map { album(items[it]) }, random) { it.shuffled(random) }
            }.toMutableList()
            val a = { i: Int -> keys[order[i]].ifBlank { null } }
            for (i in 1 until order.size) {
                if (a(i) == null || a(i) != a(i - 1)) continue
                // shortcut: looks 32 places ahead; one artist with most of the list keeps a few clumps
                val j = (i + 1 until minOf(order.size, i + 33)).firstOrNull { j ->
                    a(j) != a(i - 1) && (j + 1 >= order.size || a(j + 1) != a(i)) && a(j - 1) != a(i) && (i + 1 >= order.size || a(j) != a(i + 1))
                } ?: continue
                order[i] = order[j].also { order[j] = order[i] }
            }
            return order
        }

        // `members` grouped by `keys` (blank: alone), each group's songs at (j + start ± jitter) / size, merged.
        private fun spread(members: List<Int>, keys: List<String>, random: Random, inner: (List<Int>) -> List<Int>): List<Int> {
            val groups = members.indices.groupBy { k -> keys[k].ifBlank { "\u0000$k" } }
            val place = ArrayList<Pair<Double, Int>>(members.size)
            for ((_, idx) in groups.toSortedMap()) {
                val inGroup = if (idx.size > 1) inner(idx.map { members[it] }) else idx.map { members[it] }
                val start = random.nextDouble()
                inGroup.forEachIndexed { j, m -> place += (j + start + 0.2 * (random.nextDouble() - 0.5)) / inGroup.size to m }
            }
            return place.sortedWith(compareBy({ it.first }, { it.second })).map { it.second }
        }
    }
}
