# In-App Build Metadata Implementation Plan

> **For agentic workers:** Follow this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Show the installed APK's version, UTC build timestamp, and short Git SHA in the Audio Harness UI.

**Architecture:** Generate metadata in the Android Gradle module as BuildConfig constants. Compose renders one small selectable line so the installed APK can be identified without changing audio behavior.

**Tech Stack:** Gradle Kotlin DSL, Android BuildConfig, Kotlin, Jetpack Compose, GitHub Actions.

## Global Constraints

- Keep `versionCode = 1` and `versionName = "0.1.0"` unchanged for this diagnostic patch.
- Format the timestamp as ISO-8601 UTC and do not convert it to device-local time.
- Set Android-job `BUILD_GIT_SHA` to the PR head SHA on pull requests or `github.sha` on pushes; Gradle prefers that, then `GITHUB_SHA`, then local Git HEAD; use `unknown` only if none is available.
- Do not change audio engine behavior, permissions, routing, or the existing diagnostics.
- Validate by building `app-debug.apk` in the enabled GitHub Actions Android job.

---

### Task 1: Generate build metadata constants

**Files:**
- Modify: `app/build.gradle.kts`

**Interfaces:**
- Produces `BuildConfig.BUILD_TIME_UTC: String` and `BuildConfig.BUILD_GIT_SHA: String`.
- Uses the existing generated `BuildConfig.VERSION_NAME` and `BuildConfig.VERSION_CODE`.

- [ ] Enable BuildConfig generation in `buildFeatures`:

```kotlin
buildFeatures {
    buildConfig = true
    compose = true
    prefab = true
}
```

- [ ] Before the `android {}` block, compute the timestamp and source revision:

```kotlin
import java.time.Instant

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
```

- [ ] Add these fields inside `defaultConfig`:

```kotlin
buildConfigField("String", "BUILD_TIME_UTC", "\"$buildTimeUtc\"")
buildConfigField("String", "BUILD_GIT_SHA", "\"$buildGitSha\"")
```

- [ ] Run `./gradlew assembleDebug --no-daemon`. If the local Android SDK is unavailable, record that blocker and use the GitHub Actions Android job for the actual build.

### Task 2: Display the APK identity in the harness

**Files:**
- Modify: `app/src/main/java/com/daw/MainActivity.kt`

**Interfaces:**
- Consumes the generated fields from `com.daw.BuildConfig`.
- Adds no new JNI or audio-engine API.

- [ ] Import `androidx.compose.foundation.text.selection.SelectionContainer` and `com.daw.BuildConfig`.
- [ ] Near the bottom of the existing `Column`, after the take-file line, add a selectable small-text row:

```kotlin
SelectionContainer {
    Text(
        "Build: v${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE}) · " +
            "${BuildConfig.BUILD_TIME_UTC} · ${BuildConfig.BUILD_GIT_SHA}",
        style = MaterialTheme.typography.bodySmall,
    )
}
```

- [ ] Keep all existing Raw L, Raw R, Routed, and stream diagnostics visible and unchanged.

### Task 3: Pass the source revision from Actions

**Files:**
- Modify: `.github/workflows/ci.yml`

- [ ] Add this environment block to `android-build` so PR artifacts identify the proposed branch commit and main artifacts identify the pushed commit:

```yaml
    env:
      BUILD_GIT_SHA: ${{ github.event.pull_request.head.sha || github.sha }}
```

### Task 4: Verify the generated APK identity

**Files:**
- No additional source files.

- [ ] Run `git diff --check` and confirm only the planned workflow, Gradle, and Kotlin files change.
- [ ] Push the feature branch and confirm the GitHub Actions `Android debug APK` job succeeds and uploads `app-debug-apk`.
- [ ] Verify the displayed short SHA matches the first seven characters of the PR head SHA or pushed commit SHA for that run.
- [ ] On the tablet, read the displayed version, UTC timestamp, and SHA; compare the SHA with the Actions run commit before repeating the controlled mono-isolation HIL test.
