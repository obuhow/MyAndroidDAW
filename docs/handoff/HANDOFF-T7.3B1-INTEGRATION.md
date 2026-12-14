# M5-T7.3b.1 — Integration Gate

Status: `T7_3B_1_SUBMITTED_FOR_CI` (integration gate in progress; independent
acceptance audit pending).

Branch: `feat/m5-spec021-signal-path-integration`

Original accepted code SHA: `dff9658bd154804db50ef9dfb6f03e6e823d9219`

Formatting correction SHA: `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`

Formatting-corrected code diff (formatting only):

```diff
diff --git a/app/src/main/cpp/AudioEngine.cpp b/app/src/main/cpp/AudioEngine.cpp
@@ -36,7 +36,7 @@ namespace daw {
 #ifdef AUDIO_ENGINE_HOST_TEST
 namespace test {
 ...
-}
+} // namespace test
 #endif
diff --git a/core-dsp/tests/AudioEngineRecordingTest.cpp b/core-dsp/tests/AudioEngineRecordingTest.cpp
@@ -41,7 +41,7 @@ namespace daw::test {
 extern void (*afterM5ShutdownInvalidation)();
-}
+} // namespace daw::test
```

The change is limited to namespace-closing comments required by the CI
clang-format configuration. No executable code, test behavior, DSP routing,
ownership, synchronization, or acceptance tolerance changed.

## Consolidated verification evidence

- Full-repository clang-format (`core-dsp` and `app/src/main/cpp`, all `*.h`/`*.cpp`): PASS.
- `git diff --check`: PASS.
- Incremental Release build with `-Wall -Wextra -Wpedantic -Werror`, `-j2`: PASS.
- CTest registration count: 714.
- Full Release CTest, `-j1`: 714/714 PASS.
- Formatting-corrected candidate retains all six accepted checkpoint commits as
  ancestors.

Historical numerical evidence preserved from the accepted code SHA:

- M4 parity: 245,760 finite samples, peak 0.909931123, `maxAbs = 0`
  (required `<= 2e-6`).
- Live M5 PCM stopped-boundary case: full CTest pass, including
  `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency`.
- Bass replacement: expected 0.176776692, M4 0.176776692, M5 0.176776692,
  delta 0.
- Callback lifetime / RT allocation cases: included in the 714/714 CTest pass.

## Source audit summary

- Lock order observed in `AudioEngine`: `m5OperationMutex_` →
  `streamOperationMutex_` → `controlMutex_` → worker mutex.
- RT callback remains allocation/mutex/IO/JNI/join free in the host-tested
  paths; host instrumentation does not establish sanitizer or device acceptance.
- Stopped-boundary activation requires proven callback quiescence through
  `closeOutputStream()` (`requestStop()` then `close()`), not merely an
  `isPlaying_`/`playbackActive_` flag.
- No new functionality was added by this integration gate.

## Publication

The final publication candidate is the documentation commit that contains this
handoff. Its SHA is recorded in the final integration report.

Remote ancestry was re-verified before push: the remote feature tip
`5e2cde0f90fbfcc01dee78d0aafde5843de0166d` remains an ancestor of the local
branch. Push is normal (non-force).

## Explicitly open

- Exact-SHA GitHub Actions results on the publication candidate.
- T7.3b.2 / T7.3b.3 (running playback replacement, seek, PDC).
- T7.3c (Kotlin/JNI cache-root wiring).
- Aggregate memory compliance (T7.4).
- Android runtime / HIL acceptance.
- Independent architect acceptance of T7.3b.1.

No main merge, release tag, or T7.3b.2/T7.3b.3/T7.3c work is authorized by
this handoff.
