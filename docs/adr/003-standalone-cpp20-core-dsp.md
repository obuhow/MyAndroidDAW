# ADR 003: Standalone C++20 `core-dsp`

- **Status:** Accepted
- **Date:** 2026-12-01

## Context

DSP math, audio routing, and WAV handling are valuable to test without an Android device or
Android build environment. Coupling those operations to the SDK, JNI, or Oboe would slow
deterministic unit testing and make host sanitizers harder to use. The project already
has a CMake-based `core-dsp` library and GoogleTest suite that builds on Linux x86_64.

The audio engine needs both real-time processing and non-real-time media operations. Their
shared math and data types should remain portable, while platform stream management and
Kotlin integration belong in the Android application layer.

## Decision

Keep DSP mathematics, routing, and WAV I/O in a standalone C++20 `core-dsp` module. It
must not include or link Android SDK or Oboe APIs. Build it with CMake on Linux x86_64,
using GoogleTest for deterministic unit tests. Run host tests in Release with strict
warnings and in separate ASan/UBSan and TSan configurations. Android-specific audio
streaming and JNI remain outside this module; callback-facing operations must use prepared
state and avoid dynamic allocation.

## Consequences

- Core behavior can be tested quickly without emulator or device setup.
- ASan/UBSan and TSan can exercise portable code in Linux CI.
- Public APIs remain independent of Android and Oboe types.
- Build configuration and supported compiler behavior are explicit and repeatable.
- Android integration still requires separate device and lifecycle testing.
- WAV file operations remain worker/offline-thread responsibilities, never callback work.
- Future dependencies must preserve standalone host builds and real-time constraints.
