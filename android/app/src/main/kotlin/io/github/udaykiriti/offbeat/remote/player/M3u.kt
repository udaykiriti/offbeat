package io.github.udaykiriti.offbeat.remote.player

import java.io.File

object M3u {
    // Song paths of an .m3u8, resolved against its folder, in order. Comments and #EXT lines are skipped,
    // backslashes are taken as separators, and "file://" urls are stripped.
    fun parse(text: String, dir: File): List<File> =
        text.removePrefix("\uFEFF").lineSequence().map { it.trim() }
            .filter { it.isNotEmpty() && !it.startsWith("#") }
            .map { line ->
                val p = (if (line.startsWith("file://"))
                    java.net.URLDecoder.decode(line.removePrefix("file://").replace("+", "%2B"), "UTF-8") else line)
                    .replace('\\', '/')
                val f = File(p)
                (if (f.isAbsolute) f else File(dir, p)).normalize()
            }.toList()

    fun read(file: File): List<File> = parse(file.readText(Charsets.UTF_8), file.parentFile ?: File("."))
}
