package io.github.udaykiriti.offbeat.remote

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class DiscoveryTest {
    private val txt = mapOf("api" to "1", "app" to "offbeat", "version" to "0.4.0", "phone" to "1")

    @Test
    fun txtBytesBecomeText() {
        assertEquals(mapOf("app" to "offbeat", "party" to "", "v" to "é"),
            txtText(mapOf("app" to "offbeat".toByteArray(), "party" to null, "v" to "é".toByteArray(Charsets.UTF_8))))
    }

    @Test
    fun onlyOffbeatApiOne() {
        assertEquals(Found("offbeat on desk", true, "192.168.1.20:8642", "0.4.0", phone = true, party = false),
            foundFrom("offbeat on desk", listOf("192.168.1.20"), 8642, txt))
        assertNull(foundFrom("x", listOf("192.168.1.20"), 8642, txt + ("api" to "2")))
        assertNull(foundFrom("x", listOf("192.168.1.20"), 8642, txt - "app"))
        assertNull(foundFrom("x", listOf("192.168.1.20"), 8642, txt + ("app" to "printer")))
    }

    @Test
    fun onlyPrivateIpv4() {
        // IPv6 and public addresses are passed over for the first home network one.
        assertEquals("10.0.0.5:8642", foundFrom("a", listOf("fe80::1%wlan0", "8.8.8.8", "10.0.0.5"), 8642, txt)!!.address)
        // Resolved, but nowhere this app may send the token.
        val f = foundFrom("a", listOf("8.8.8.8", "127.0.0.1", "169.254.3.3", "fe80::1"), 8642, txt)!!
        assertEquals(true, f.resolved)
        assertNull(f.address)
        assertNull(foundFrom("a", listOf("192.168.1.2"), 0, txt)!!.address)
    }

    @Test
    fun knowsItsComputerAgain() {
        assertTrue(isOffbeatOn("offbeat on desk", "desk"))
        assertTrue(isOffbeatOn("offbeat on desk (2)", "desk"))
        assertFalse(isOffbeatOn("offbeat on desk2", "desk"))
        assertFalse(isOffbeatOn("offbeat on attic", "desk"))
        assertFalse(isOffbeatOn("offbeat on ", ""))
        // Cut to 63 bytes as announce.cpp cuts it (the same strings as test_announce).
        assertTrue(isOffbeatOn("offbeat on " + "h".repeat(48) + " (3)", "h".repeat(80)))
        val emoji = "\uD83C\uDF89".repeat(20)
        assertTrue(isOffbeatOn("offbeat on " + "\uD83C\uDF89".repeat(13), emoji))
        assertFalse(isOffbeatOn("offbeat on " + "\uD83C\uDF89".repeat(12), emoji))
    }

    @Test
    fun oneEntryPerName() {
        var list = listOf<Found>().with(Found("offbeat on desk")).with(Found("offbeat on attic"))
        list = list.with(Found("offbeat on desk", true, "192.168.1.20:8642"))
        assertEquals(listOf("offbeat on attic", "offbeat on desk"), list.map { it.name })
        assertEquals("192.168.1.20:8642", list[1].address)
    }
}
