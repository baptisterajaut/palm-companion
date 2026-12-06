// Versions checked on 2026-12-06 against the official compatibility tables:
// Kotlin Gradle plugin 2.4.21 supports Gradle 7.6.3–9.7.0 and AGP 8.5.2–9.3.1 (kotlinlang.org gradle-configure-project).
// AGP 9.3: Gradle >= 9.5.0, JDK 17, compileSdk up to 37 (developer.android.com agp-9-3-0-release-notes).
// AGP 9 has Kotlin built in: :app applies no Kotlin plugin, and Gradle aligns it on the kotlin("jvm") version below.
plugins {
    id("com.android.application") version "9.3.1" apply false
    kotlin("jvm") version "2.4.21" apply false
}
