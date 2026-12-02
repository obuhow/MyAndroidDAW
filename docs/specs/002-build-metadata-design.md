# Build metadata in the app UI

## Goal

Make it possible to identify which APK is installed when several debug builds share the same Android version. This is diagnostic metadata only; it does not change audio behavior or BUG-001 routing.

## Proposed design

Generate three values for each Android build: the existing `versionName` and `versionCode`, a UTC ISO-8601 build timestamp, and a short Git commit SHA. Add them to the app's generated `BuildConfig` and render a compact, selectable text line near the bottom of the existing Audio Harness screen. Suggested format:

`Build: v0.1.0 (1) · 2026-12-02T12:34:56Z · fd2555d`

The Android job should set `BUILD_GIT_SHA` to the PR head SHA for pull-request builds or `github.sha` for push builds. Gradle should prefer `BUILD_GIT_SHA`, then `GITHUB_SHA`, then local Git HEAD; use `unknown` only if none is available. The timestamp is generated during Gradle configuration/build in UTC. Keep the existing Android version values unchanged for this diagnostic patch.

## Alternatives considered

- Version and timestamp only: simple, but cannot tie the installed binary to a source revision.
- Build metadata embedded in APK filename only: useful in Actions, but unavailable once installed on a device.
- **Version, timestamp, and short SHA (selected):** visible on device and ties the binary to the commit that produced it.

## Scope and constraints

- Modify Gradle build metadata, the Android build-job environment, and the Compose harness UI.
- Do not change audio engine behavior, permissions, or routing.
- Keep the label small and unobtrusive; place it alongside existing take/build diagnostics.
- Render UTC timestamp exactly as generated; do not format it with device-local timezone.

## Verification

- Confirm generated metadata is present in the debug BuildConfig and displayed by the Compose screen.
- Run the GitHub Actions `Android debug APK` job and verify it uploads `app-debug-apk`.
- Read the displayed version, timestamp, and SHA from the APK on the target device; verify the SHA matches the PR head or pushed commit that produced it.
- Local APK compilation may be unavailable if the Android SDK is absent; the Android CI job is the build gate.

## Known limitation

Build metadata distinguishes binaries but does not prove that the input channels are isolated. Use the existing stream diagnostics and Raw L/R/Routed meters to localize the remaining BUG-001 failure, then repeat the controlled HIL test.
