package io.github.udaykiriti.offbeat.remote.player

import kotlin.math.roundToLong

// Lyrics for the player: LRC as offbeat's own reader takes it (src/lyrics), or plain lines.
class Lrc private constructor(val timed: Boolean, val lines: List<Line>) {
    data class Line(val ms: Long, val text: String)

    /** The line being sung at [ms], -1 before the first or when not timed. */
    fun lineAt(ms: Long): Int = if (timed) lines.indexOfLast { it.ms <= ms } else -1

    companion object {
        private val time = Regex("""(\d+):(\d+(?:\.\d+)?)""")
        private val wordTime = Regex("""<\d+:\d+(?:\.\d+)?>""")

        fun plain(text: String) = Lrc(false, text.removePrefix("\uFEFF").lines().map { Line(0, it.trimEnd()) }.dropLastWhile { it.text.isEmpty() })

        /** [mm:ss.xx] tags, several per line; [offset:ms] (positive shows lines sooner); <mm:ss.xx> word times dropped. */
        fun parse(text: String): Lrc {
            var offset = 0L
            val timed = ArrayList<Line>()
            val plain = ArrayList<Line>()
            for (raw in text.removePrefix("\uFEFF").lines()) {
                val line = raw.trim()
                var rest = line
                val times = ArrayList<Long>()
                var info = false  // [ar:...], [by:...] and so on
                while (rest.startsWith("[")) {
                    val close = rest.indexOf(']')
                    if (close < 0) break
                    val tag = rest.substring(1, close)
                    val t = time.matchEntire(tag)
                    if (t != null) {
                        times += t.groupValues[1].toLong() * 60_000 + (t.groupValues[2].toDouble() * 1000).roundToLong()
                    } else {
                        val colon = tag.indexOf(':')
                        if (colon <= 0 || times.isNotEmpty() || !tag.substring(0, colon).all { it in 'a'..'z' || it in 'A'..'Z' || it == '#' }) break
                        if (tag.substring(0, colon) == "offset") offset = tag.substring(colon + 1).trim().toLongOrNull() ?: 0
                        info = true
                    }
                    rest = rest.substring(close + 1).trim()
                }
                for (t in times) timed += Line(t, rest.replace(wordTime, "").trim())
                if (times.isEmpty() && !(info && rest.isEmpty())) plain += Line(0, line)
            }
            if (timed.isNotEmpty()) return Lrc(true, timed.map { it.copy(ms = maxOf(0, it.ms - offset)) }.sortedBy { it.ms })
            return Lrc(false, plain.dropWhile { it.text.isEmpty() }.dropLastWhile { it.text.isEmpty() })
        }
    }
}
