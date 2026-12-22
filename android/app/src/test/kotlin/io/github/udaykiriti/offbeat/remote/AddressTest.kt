package io.github.udaykiriti.offbeat.remote

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class AddressTest {
    @Test
    fun privateAddressesPass() {
        assertEquals("http://192.168.1.20:8765", baseUrlFor(" 192.168.1.20:8765 "))
        assertEquals("http://10.0.0.1:80", baseUrlFor("10.0.0.1:80"))
        assertEquals("http://172.16.0.1:1", baseUrlFor("172.16.0.1:1"))
        assertEquals("http://172.31.255.255:65535", baseUrlFor("172.31.255.255:65535"))
        assertEquals("http://10.0.0.8:8765", baseUrlFor("010.000.0.08:8765")) // no octal surprises
    }

    @Test
    fun everythingElseIsRefused() {
        for (a in listOf(
            "8.8.8.8:80", "172.15.0.1:80", "172.32.0.1:80", "192.169.0.1:80", "127.0.0.1:80",
            "169.254.1.1:80", "100.64.0.1:80", "192.168.1.20", "192.168.1.20:0", "192.168.1.20:70000",
            "192.168.1.256:80", "offbeat.local:8765", "http://192.168.1.20:8765", "192.168.1.20:80/x", "",
        )) assertNull(a, baseUrlFor(a))
    }
}
