import java.time.Instant

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

val buildTimeUtc = Instant.now().toString()
val buildGitSha = providers.environmentVariable("BUILD_GIT_SHA").orNull
    ?.take(7)
    ?: providers.environmentVariable("GITHUB_SHA").orNull
        ?.take(7)
    ?: runCatching {
        ProcessBuilder("git", "rev-parse", "--short=7", "HEAD")
            .directory(rootProject.projectDir)
            .start()
            .inputStream.bufferedReader()
            .use { it.readText().trim() }
    }.getOrNull()?.takeIf { it.isNotBlank() } ?: "unknown"

android {
    namespace = "com.daw"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.daw"
        minSdk = 29
        targetSdk = 35
        versionCode = 2
        versionName = "0.4.0-m4-rc1"
        buildConfigField("String", "BUILD_TIME_UTC", "\"$buildTimeUtc\"")
        buildConfigField("String", "BUILD_GIT_SHA", "\"$buildGitSha\"")

        ndk {
            abiFilters += listOf("arm64-v8a", "x86_64")
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++20", "-Wall", "-Wextra", "-Wpedantic", "-Werror")
                arguments += listOf(
                    "-DCMAKE_CXX_STANDARD=20",
                    "-DCORE_DSP_BUILD_TESTS=OFF",
                    "-DANDROID_STL=c++_shared",
                )
            }
        }
    }

    buildFeatures {
        buildConfig = true
        compose = true
        prefab = true
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.activity:activity-compose:1.10.0")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.9.0")
    implementation(platform("androidx.compose:compose-bom:2025.01.00"))
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("androidx.compose.material3:material3")
    implementation("com.google.oboe:oboe:1.9.3")
    testImplementation("junit:junit:4.13.2")
    // The Android stub of org.json throws "not mocked" in JVM unit tests: the real
    // implementation is needed to cover the JSON parsing of the project files.
    testImplementation("org.json:json:20240303")
    debugImplementation("androidx.compose.ui:ui-tooling")
}
