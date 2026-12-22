plugins {
    id("com.android.application")
}

android {
    namespace = "io.github.udaykiriti.offbeat.remote"
    compileSdk = 36
    buildToolsVersion = "36.0.0"

    defaultConfig {
        applicationId = "io.github.udaykiriti.offbeat.remote"
        minSdk = 26
        targetSdk = 36
        versionCode = 1
        versionName = "0.1.0"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
    // The platform's org.json is only a stub in JVM tests; this is the same library.
    testImplementation("org.json:json:20250517")
}
