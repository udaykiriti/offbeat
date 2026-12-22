package io.github.udaykiriti.offbeat.remote.player

import java.io.File

/**
 * How often and when each song was played on this phone, for Home's "Recently played" and "Most played".
 * Unlike history.jsonl it stays after offbeat took the plays. plays.txt: "id count lastPlayedAt" a line.
 */
class PlayStats(private val file: File) {
    data class Entry(val count: Int, val last: Long)

    fun read(): Map<Long, Entry> = synchronized(lock) { if (file.exists()) parse(file.readText()) else emptyMap() }

    fun record(id: Long, at: Long) = synchronized(lock) {
        val all = read().toMutableMap()
        all[id] = Entry((all[id]?.count ?: 0) + 1, maxOf(at, all[id]?.last ?: 0))
        val tmp = File(file.path + ".tmp")
        tmp.writeText(all.entries.joinToString("") { (k, v) -> "$k ${v.count} ${v.last}\n" })
        if (!tmp.renameTo(file)) tmp.delete()
    }

    companion object {
        private val lock = Any()

        /** Broken lines are left out. */
        fun parse(text: String): Map<Long, Entry> = text.lines().mapNotNull { line ->
            val p = line.trim().split(' ')
            val id = p.getOrNull(0)?.toLongOrNull(); val n = p.getOrNull(1)?.toIntOrNull(); val t = p.getOrNull(2)?.toLongOrNull()
            if (p.size == 3 && id != null && n != null && t != null) id to Entry(n, t) else null
        }.toMap()

        /** Newest first. */
        fun recent(stats: Map<Long, Entry>, n: Int) = stats.entries.sortedByDescending { it.value.last }.take(n).map { it.key }

        /** Most plays first; ties by the newest. */
        fun most(stats: Map<Long, Entry>, n: Int) =
            stats.entries.sortedWith(compareByDescending<Map.Entry<Long, Entry>> { it.value.count }.thenByDescending { it.value.last })
                .take(n).map { it.key }
    }
}
