package io.github.udaykiriti.offbeat.remote

import org.junit.Assert.assertTrue
import org.junit.Test

class CrashLogTest {
    @Test fun reportNamesTheVersionAndHoldsTheTrace() {
        val r = CrashLog.report("0.3.2", "16", 36, "main", IllegalStateException("broken file"), 0)
        assertTrue(r.startsWith("offbeat 0.3.2 on Android 16 (API 36), thread main, at 1970-01-01T00:00:00Z\n"))
        assertTrue(r.contains("IllegalStateException: broken file"))
        assertTrue(CrashLog.report("x", "x", 1, "t", RuntimeException("y".repeat(100_000)), 0).length <= 32_000)
    }
}
