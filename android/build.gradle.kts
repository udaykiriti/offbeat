plugins {
    id("com.android.application") version "9.4.1" apply false
    // Must be the Kotlin that AGP 9.4.1 builds with (its built-in Kotlin is 2.2.10).
    id("org.jetbrains.kotlin.plugin.compose") version "2.2.10" apply false
}
