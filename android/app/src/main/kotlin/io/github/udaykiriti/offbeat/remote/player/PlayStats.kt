package io.github.udaykiriti.offbeat.remote.player

import java.io.File

/**
 * How often and when each song was played on this phone, for Home's "Recently played" and "Most played".
 * Unlike history.jsonl it stays after offbeat took the plays. plays.txt: "id count lastPlayedAt score" a line;
 * files from before the score have three fields, and their score is the count.
 */
class PlayStats(private val file: File) {
    /** [score]: plays weighted by how much was heard, halved every 30 days, as of [last] (docs/algorithms.md). */
    data class Entry(val count: Int, val last: Long, val score: Double = count.toDouble())

    fun read(): Map<Long, Entry> = synchronized(lock) { if (file.exists()) parse(file.readText()) else emptyMap() }

    /** [at] and [heardMs] in milliseconds; [finished]: it ran to its end. */
    fun record(id: Long, at: Long, heardMs: Long = 0, finished: Boolean = true) = synchronized(lock) {
        val all = read().toMutableMap()
        val old = all[id]
        val last = maxOf(at, old?.last ?: 0)
        // Played to the end counts whole, a part counts half, gone within 30 s not at all.
        val weight = if (finished) 1.0 else if (heardMs < 30_000) 0.0 else 0.5
        val score = (old?.let { fade(it.score, last - it.last) } ?: 0.0) + fade(weight, last - at)
        all[id] = Entry((old?.count ?: 0) + 1, last, score)
        val tmp = File(file.path + ".tmp")
        tmp.writeText(all.entries.joinToString("") { (k, v) -> "$k ${v.count} ${v.last} ${v.score}\n" })
        if (!tmp.renameTo(file)) tmp.delete()
    }

    companion object {
        private val lock = Any()
        private const val HALF_LIFE_MS = 30 * 86_400_000.0

        private fun fade(score: Double, ageMs: Long) = score * Math.pow(2.0, -maxOf(0L, ageMs) / HALF_LIFE_MS)

        /** Broken lines are left out. */
        fun parse(text: String): Map<Long, Entry> = text.lines().mapNotNull { line ->
            val p = line.trim().split(' ')
            val id = p.getOrNull(0)?.toLongOrNull(); val n = p.getOrNull(1)?.toIntOrNull(); val t = p.getOrNull(2)?.toLongOrNull()
            val score = if (p.size == 4) p[3].toDoubleOrNull()?.takeIf { it.isFinite() && it >= 0 } else n?.toDouble()
            if ((p.size == 3 || p.size == 4) && id != null && n != null && t != null && score != null) id to Entry(n, t, score) else null
        }.toMap()

        /** Newest first. */
        fun recent(stats: Map<Long, Entry>, n: Int) = stats.entries.sortedByDescending { it.value.last }.take(n).map { it.key }

        /** Highest score first, faded to the newest play so that all compare at one time; ties by the newest. */
        fun most(stats: Map<Long, Entry>, n: Int): List<Long> {
            val now = stats.values.maxOfOrNull { it.last } ?: 0
            return stats.entries.sortedWith(compareByDescending<Map.Entry<Long, Entry>> { fade(it.value.score, now - it.value.last) }
                .thenByDescending { it.value.last }).take(n).map { it.key }
        }
    }
}
