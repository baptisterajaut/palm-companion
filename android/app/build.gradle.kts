// The Android companion app. Framework APIs only, no AndroidX: nothing here needs it.
plugins {
    id("com.android.application")
}

android {
    namespace = "palmcompanion.app"
    compileSdk = 37

    defaultConfig {
        applicationId = "palmcompanion.app"
        minSdk = 33 // CBA: Android 13+, for the CDM callbacks and POST_NOTIFICATIONS; lower it if the Centro's phone is older
        targetSdk = 37
        versionCode = 1
        versionName = "0.1"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

kotlin {
    jvmToolchain(17)
}

dependencies {
    implementation(project(":protocol"))
}
