package io.github.udaykiriti.offbeat.remote

import io.github.udaykiriti.offbeat.remote.player.PlayQueue
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class HandoffTest {
    private val here = mapOf(1L to "a", 3L to "c", 4L to "d", 6L to "f")  // offbeat id -> song on this phone

    @Test
    fun missingSongsAreLeftOutInOrder() {
        val m = mapQueue(listOf(1L, 2L, 3L, 4L, 5L), 2, here::get)!!
        assertEquals(listOf("a", "c", "d"), m.items)
        assertEquals(1, m.start)
        assertFalse(m.moved)
    }

    @Test
    fun aMissingCurrentSongStartsTheNextOneHere() {
        val m = mapQueue(listOf(1L, 2L, 5L, 4L, 6L), 1, here::get)!!
        assertEquals(listOf("a", "d", "f"), m.items)
        assertEquals("d", m.items[m.start])
        assertTrue(m.moved)
        assertNull(mapQueue(listOf(1L, 2L, 5L), 1, here::get))  // nothing here from the current one on
        assertNull(mapQueue(listOf(2L, 5L), 0, here::get))
        assertNull(mapQueue(listOf(1L), 1, here::get))  // an index out of range
        assertNull(mapQueue(listOf(1L), -1, here::get))
    }

    @Test
    fun aLongQueueIsCutAroundTheCurrentSong() {
        val m = Mapped((0 until 5000).toList(), 3000, false).window()
        assertEquals(2000, m.items.size)
        assertEquals(3000, m.items[m.start])
        assertEquals(2800, m.items.first())
        val end = Mapped((0 until 5000).toList(), 4990, true).window()
        assertEquals(4990, end.items[end.start])
        assertEquals(4999, end.items.last())
        assertTrue(end.moved)
        val short = Mapped(listOf(7, 8), 1, false)
        assertEquals(short, short.window())
    }

    @Test
    fun parsesTheAnswerAndWritesTheRequest() {
        val h = parseHandoff(JSONObject("""{"queue":[17,18,19],"index":1,"position_ms":61500,"playing":true,"shuffle":true,"repeat":"one"}"""))
        assertEquals(Handoff(listOf(17L, 18L, 19L), 1, 61500, shuffle = true, repeat = "one", playing = true), h)
        val nothing = parseHandoff(JSONObject("""{"queue":[],"index":-1,"position_ms":-5,"playing":false,"shuffle":false,"repeat":"off"}"""))
        assertEquals(-1, nothing.index)
        assertEquals(0L, nothing.positionMs)
        val o = handoffJson(Handoff(listOf(4L, 6L), 1, 2500, shuffle = false, repeat = "all"))
        assertEquals(JSONObject("""{"queue":[4,6],"index":1,"position_ms":2500,"shuffle":false,"repeat":"all"}""").toString(), o.toString())
    }

    @Test
    fun aQueueFromElsewhereKeepsItsOrder() {
        val q = PlayQueue<Int>()
        q.setAsIs(listOf(5, 3, 9), 1, shuffled = true)
        assertTrue(q.shuffle)
        assertEquals(3, q.current)
        assertEquals(listOf(9), q.upcoming())
        assertEquals(listOf(5, 3, 9), q.playOrder())
        q.setShuffle(false)
        assertEquals(listOf(5, 3, 9), q.playOrder())
        assertEquals(3, q.current)
    }
}
