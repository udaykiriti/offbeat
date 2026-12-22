package io.github.udaykiriti.offbeat.remote.player

import java.io.File

/**
 * The phone player's queue as it was, so a crash or a reboot never loses it: queue.txt in the app's files.
 * [ids] are MediaStore ids in queue order, [index] the current one's place in them.
 */
data class SavedQueue(val ids: List<Long>, val index: Int, val posMs: Long, val shuffle: Boolean, val repeat: PlayQueue.Repeat) {
    fun text() = "offbeat-queue 1\nindex=$index\npos=$posMs\nshuffle=$shuffle\nrepeat=${repeat.name}\nids=${ids.joinToString(",")}\n"

    /** Written whole or not at all: a crash mid-write leaves the last good one. */
    fun write(file: File) {
        val tmp = File(file.path + ".tmp")
        tmp.writeText(text())
        if (!tmp.renameTo(file)) tmp.delete()
    }

    companion object {
        /** Null for anything but a whole, sensible file. */
        fun parse(text: String): SavedQueue? {
            val lines = text.lines()
            if (lines.firstOrNull() != "offbeat-queue 1") return null
            val kv = lines.drop(1).filter { '=' in it }.associate { it.substringBefore('=') to it.substringAfter('=') }
            val ids = kv["ids"]?.split(',')?.filter(String::isNotEmpty)?.map { it.toLongOrNull() ?: return null } ?: return null
            val index = kv["index"]?.toIntOrNull() ?: return null
            if (ids.isEmpty() || index !in ids.indices) return null
            return SavedQueue(ids, index, kv["pos"]?.toLongOrNull()?.coerceAtLeast(0) ?: 0, kv["shuffle"] == "true",
                PlayQueue.Repeat.entries.firstOrNull { it.name == kv["repeat"] } ?: PlayQueue.Repeat.OFF)
        }

        fun read(file: File): SavedQueue? = runCatching { parse(file.readText()) }.getOrNull()

        /** The saved songs that are still on the phone, and where to start; null when none of them is. */
        fun <T> restore(saved: SavedQueue, byId: Map<Long, T>): Pair<List<T>, Int>? {
            val kept = saved.ids.withIndex().filter { it.value in byId }
            if (kept.isEmpty()) return null
            // The current song may be gone: start at the next one still there, else the last.
            val start = kept.indexOfFirst { it.index >= saved.index }.let { if (it < 0) kept.size - 1 else it }
            return kept.map { byId.getValue(it.value) } to start
        }
    }
}
