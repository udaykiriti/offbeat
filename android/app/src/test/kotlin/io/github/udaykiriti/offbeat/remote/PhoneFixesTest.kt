package io.github.udaykiriti.offbeat.remote

import io.github.udaykiriti.offbeat.remote.player.PlayQueue
import io.github.udaykiriti.offbeat.remote.player.SavedQueue
import io.github.udaykiriti.offbeat.remote.player.writeWhole
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files

class PhoneFixesTest {
    // The A to Z bar showed "L # A B … Z #": a title with leading spaces sorted first, and # came twice.
    @Test fun songsSortSoEachLetterShowsOnce() {
        val titles = listOf("  leading spaces", "#hash first", "0 starts with digit", "beta", "Alpha", "ünïcödé",
            "日本語の歌", "🎧 Emoji", "سلام", "zed", "Zebra", "apple")
        val sorted = titles.sortedWith(byLetter { it })
        val bar = letterIndex(sorted).map { it.first }
        assertEquals(listOf('A', 'B', 'L', 'Z', '#'), bar)
        assertEquals(listOf("Alpha", "apple", "beta", "  leading spaces", "Zebra", "zed"), sorted.take(6))
        assertEquals(bar.size, bar.toSet().size)
    }

    @Test fun fileWrittenWholeReplacesTheOldOne() {
        val dir = Files.createTempDirectory("whole").toFile()
        val f = File(dir, "queue.txt").apply { writeText("old") }
        assertTrue(f.writeWhole("new"))
        assertEquals("new", f.readText())
        assertEquals(listOf("queue.txt"), dir.list()!!.toList())  // no temporary file left behind
        // A file that cannot be replaced (a folder in its place) stays as it was, and so does nothing else.
        val blocked = File(dir, "blocked").apply { mkdir(); File(this, "x").writeText("x") }
        assertFalse(blocked.writeWhole("new"))
        assertTrue(blocked.isDirectory)
        assertFalse(File(dir, "blocked.tmp").exists())
        dir.deleteRecursively()
    }

    @Test fun savedQueueStillWrittenWhole() {
        val f = File.createTempFile("queue", ".txt").apply { deleteOnExit() }
        val q = SavedQueue(listOf(5, 6, 7), 1, 1234, true, PlayQueue.Repeat.ONE)
        q.write(f)
        assertEquals(q, SavedQueue.read(f))
    }
}
