package io.github.udaykiriti.offbeat.remote

import android.content.Context
import android.os.Build
import java.io.File

/**
 * The last crash, kept on this phone only (files/crash.txt) and never sent anywhere: Settings → About shows it, so it
 * can be copied and passed on by hand. Release builds are shrunk by R8: its mapping.txt turns the names back.
 */
object CrashLog {
    fun file(ctx: Context) = File(ctx.filesDir, "crash.txt")

    fun install(ctx: Context) {
        val app = ctx.applicationContext
        val version = runCatching { app.packageManager.getPackageInfo(app.packageName, 0).versionName }.getOrNull() ?: "?"
        val before = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, e ->
            runCatching { file(app).writeText(report(version, Build.VERSION.RELEASE, Build.VERSION.SDK_INT, thread.name, e, System.currentTimeMillis())) }
            before?.uncaughtException(thread, e)  // Android's own: the "app keeps stopping" dialog and the log
        }
    }

    fun report(version: String, android: String, sdk: Int, thread: String, e: Throwable, at: Long): String =
        ("offbeat $version on Android $android (API $sdk), thread $thread, at ${java.time.Instant.ofEpochMilli(at)}\n" +
            e.stackTraceToString()).take(32_000)
}
