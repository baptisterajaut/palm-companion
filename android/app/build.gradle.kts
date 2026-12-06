// The Android companion app. Framework APIs only, no AndroidX: nothing here needs it.
plugins {
    id("com.android.application")
}

// Release key (ci/make-release-key.sh): ~/.gradle/gradle.properties locally, environment in CI. With it, debug and
// release builds both carry it, so a local build and a GitHub release install over each other. Without it, debug
// builds keep the debug key and release builds come out unsigned.
val pcStoreFile = providers.gradleProperty("pcStoreFile").orElse(providers.environmentVariable("PC_STORE_FILE")).orNull
val pcStorePassword =
    providers.gradleProperty("pcStorePassword").orElse(providers.environmentVariable("PC_STORE_PASSWORD")).orNull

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

    if (pcStoreFile != null) {
        val key = signingConfigs.create("release") {
            storeFile = file(pcStoreFile)
            storePassword = pcStorePassword
            keyAlias = "palm-companion"
            keyPassword = pcStorePassword // PKCS12: one password for the store and the key
        }
        buildTypes {
            getByName("debug").signingConfig = key
            getByName("release").signingConfig = key
        }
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
