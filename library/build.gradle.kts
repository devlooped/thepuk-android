plugins {
    id("com.android.library")
    id("org.jetbrains.kotlin.plugin.compose")
}

// libthepuk.so comes from port/build.ps1, which the build runs first (incremental: seconds when nothing changed).
// Gradle properties (-P<name>=..., or gradle.properties):
//   thepuk.core     another checkout to build from (a working copy of the core, or a project with its own
//                   cmake/thepuk_core.cmake); default: the core submodule
//   thepuk.abis     the ABIs, comma-separated; default: armeabi-v7a,arm64-v8a
//   thepuk.noun     what the settings page calls the device; default: device
//   thepuk.wakeword the wake words, manifests (JSON) separated by ; ("off": none); default: none
//                   (this repository has no trained model: port/wakeword/train has the recipe)
//   thepuk.cmake    the cmake executable to build with; default: the newest one build.ps1 finds
//   thepuk.native   "skip": don't run build.ps1, pack whatever port/build/out has (CI builds it in its own step)
// Paths in these properties are relative to the root project: the one that includes this module, which may be
// another app's (include(":thepuk"); project(":thepuk").projectDir = file("thepuk-android/library")).
fun setting(name: String): String? = providers.gradleProperty(name).orNull?.trim()?.takeIf { it.isNotEmpty() }
val port = project.file("../port")
val abis = (setting("thepuk.abis") ?: "armeabi-v7a,arm64-v8a").split(',').map { it.trim() }.filter { it.isNotEmpty() }

android {
    namespace = "bot.puk.android"
    compileSdk = 37

    defaultConfig {
        minSdk = 29  // Android 10: AAudio's input presets and the network callbacks thepuk uses
        consumerProguardFiles("consumer-rules.pro")
        ndk { abiFilters += abis }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures {
        compose = true
    }
    sourceSets {
        getByName("main") {
            jniLibs.srcDir(port.resolve("build/out"))
        }
    }
}

if (setting("thepuk.native") != "skip") {
    val buildThepuk = tasks.register<Exec>("buildThepuk") {
        description = "Builds libthepuk.so (port/build.ps1)"
        workingDir = port
        commandLine(buildList {
            addAll(listOf("pwsh", "-NoProfile", "-File", port.resolve("build.ps1").path, "-Abi", abis.joinToString(",")))
            setting("thepuk.core")?.let { addAll(listOf("-Core", rootProject.file(it).path)) }
            setting("thepuk.noun")?.let { addAll(listOf("-DeviceNoun", it)) }
            setting("thepuk.wakeword")?.let { list ->
                val manifests = list.split(';').map { it.trim() }.filter { it.isNotEmpty() }
                val resolved = manifests.joinToString(";") { if (it == "off") it else rootProject.file(it).path }
                addAll(listOf("-WakeWord", resolved))
            }
            setting("thepuk.cmake")?.let { addAll(listOf("-CMake", rootProject.file(it).path)) }
        })
    }
    tasks.named("preBuild") { dependsOn(buildThepuk) }
}

dependencies {
    implementation("androidx.core:core-ktx:1.19.1")
    implementation("androidx.activity:activity-compose:1.13.0")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.11.0")
    implementation(platform("androidx.compose:compose-bom:2026.09.00"))
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.foundation:foundation")
}
