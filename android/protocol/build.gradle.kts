// Pure Kotlin/JVM module: the protocol core, shared by the Android app (phase 3) and its tests.
plugins {
    kotlin("jvm")
}

kotlin {
    jvmToolchain(17)
}

dependencies {
    testImplementation(kotlin("test"))
}

tasks.test {
    useJUnitPlatform()
    // Same vectors as the Palm C tests: the spec's executable part.
    // -Pvectors=<file> runs another vectors file (e.g. a deliberately broken one).
    val vectors = findProperty("vectors")?.toString() ?: rootProject.file("../protocol/vectors.txt").absolutePath
    inputs.file(vectors) // rerun when the vectors change
    systemProperty("vectors", vectors)
}
