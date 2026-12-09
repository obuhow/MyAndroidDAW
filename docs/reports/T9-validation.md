# T9 — Spec 014 validation acceptance

## Status

**T9 host acceptance passed.** Stages A → B → C and the final local matrix
passed. This report records local evidence; the pushed SHA, remote Actions
result and APK artifact can be verified on the branch's push run.

## Repository integrity

- Branch: `feat/m4-spec014-t8-intensity`
- Starting implementation HEAD: `cd1ea005f45a3e9b1088c5cf3164466958336657`
- `origin/feat/m4-spec014-t8-intensity` matched that SHA at inspection.
- History from `4e96a84b36855503c0fccab19a54688705f3baf0` to the current HEAD:
  `0b2061a` and `cd1ea00`.
- `git archive` of the historical base was extracted under ignored
  `build/t9/historical-src/`. Both historical and current builds used the CI
  Release options (`CORE_DSP_BUILD_TESTS=ON`, `-Wall -Wextra -Wpedantic -Werror`).
- The historical full `ctest -N` list contains **289** tests. The current list
  contains **296**: all historical test names are retained, with seven new
  `NativeStyleValidation`, `AtomicStylePresetApplication`,
  `StylePresetInactiveBands`, `StyleSnapshotNeverMixesPresets`, and
  `NativeStyleValidationRejectsMalformedPayload` cases. The extra tests are
  inserted before the existing PitchTracker/VoiceAnalyzer/reverb parameterized
  tests, so later ordinal numbers shift; no historical names are lost.
- Both complete Release suites passed (289/289 historical; 296/296 current).
  The previously reported 190-test count is not reproducible using the
  specified clean archive and CI configuration.
- `docs/M5_ADAPTIVE_ACOUSTICS.md` and `docs/M6_VOICE_TO_CONTROL.md` predate
  T9-CORE (`4ef4464`/`6ba35d4`) and were subsequently modified in `0b2061a`.
  They were not modified or restored during this acceptance.

## JSON validation finding

Existing Kotlin coverage exercises malformed JSON, missing required data,
type errors, fractional/unsupported schema versions, invalid numeric ranges,
capacity overflow, unknown fields, all four factory JSONs, and whole-preset
rejection. Existing parser bounds for unmasking bands did not match Spec 012:
they allowed frequency 20–20000 Hz, Q 0.1–20, ratio 0.1–20, attack 0.1–200 ms,
release 1–2000 ms, and max reduction −24–0 dB. Spec 012 requires frequency
200–8000 Hz, Q 0.5–10, ratio 1–20, attack 0.5–200 ms, release 5–1000 ms,
and max reduction −18–0 dB.

Stage C aligned Kotlin JSON parsing, validation of constructed Kotlin models,
and the common native transaction. Static Carve uses the same frequency and
Q ranges, and maps `maxReductionDb` to static gain (−12–0 dB in Spec 012).
Threshold, ratio, attack and release affect the sidechain detector only;
they are checked in both modes because the authored v4 record carries them
in both modes. No DSP formulas or factory assets changed.

RED → GREEN: native accepted previously out-of-Spec fields in the sixth
record; Kotlin model validation accepted out-of-Spec values despite the
stricter JSON parser, Static Carve accepted −12.01 dB, and string parsing
accepted a second JSON document after the preset. Logs/results:
`build/t9/{native-red.log,native-green.log,parser-red.xml,parser-green.xml}`.
Targeted results: 8/8 native, 16/16 Kotlin. Tests cover type/enum errors,
non-finite values, `isActive`, shape/capacity and late-record rejection
without publishing. All four factory JSONs were accepted, including Wide
Ambient +2 dB, in Kotlin and the native PCM harness. The rerun of the
16 PCM comparisons after the validation change remained bit-exact.
The JNI length guard calls the same tested native shape validator; JNI
execution is outside the host test scope.

## Persistence

Stage B: 8/8 targeted JVM tests passed (`build/t9/project-green/`).
Schema-v1 M2/M3 fixtures are read by the real `ProjectStore`; round-trips use
its atomic filesystem save. The tests call the same restore gate as
`StudioApp.openProject` and Undo/Redo, with a recording native bridge. They
cover legacy defaults (no style, 100%), a single atomic clear after a
styled project, 175% through style changes, history and clear, and
ChannelEq, StereoReverb settings, gain, pan, roles and sends.

Previously, an unresolved preset was treated as a request to clear, and a
native rejection occurred after the active project had already changed.
The restore gate resolves the name and requires acceptance before project
identity, settings or history change. A rejected candidate leaves its
`project.json` byte-for-byte intact. RED with the former missing-name
fallback reproduced one unexpected native call (`build/t9/project-red.xml`);
GREEN after distinguishing a missing preset from an unstyled project.

## PCM comparison

Stage A passed before production edits. The archive was checked against
`git archive 4e96a84` (file content matched; extracted ownership differs).
`build/t9/pcm/run.sh` reuses the T5 asset fixture generator and the T5/AUD-11
measurement approach, compiling the production `AudioEngine` preset mapping
methods from each revision against its own Release core. This is a host core
DSP comparison, without Android JNI.

Input: independent deterministic Vocal and Keys, 48 kHz, blocks of 256.
Each comparison covers 65,536 input frames and 32,768 frames of zero input
for the tail. CSVs in `build/t9/pcm/` include steady-state and tail peak/RMS
and per-band detector/reduction at frame positions 32768, 65536, 65792,
73728 and 98304. Telemetry matched at every recorded position. Live/Float32
Export max error was 0 in both revisions for all rows (limit 2e-6), over
the same comparison window. Targeted Release parity checks: 20/20.

| Preset | Intensity | Max abs error | RMS error | Different samples | Output peak | Output RMS |
|---|---:|---:|---:|---:|---:|---:|
| Dry Punchy | 0% | 0 | 0 | 0 | .667759 | .182874 |
| Dry Punchy | 50% | 0 | 0 | 0 | .640475 | .172691 |
| Dry Punchy | 100% | 0 | 0 | 0 | .618666 | .165265 |
| Dry Punchy | 200% | 0 | 0 | 0 | .601964 | .162385 |
| Intimate Vocal | 0% | 0 | 0 | 0 | .667759 | .182874 |
| Intimate Vocal | 50% | 0 | 0 | 0 | .605895 | .164251 |
| Intimate Vocal | 100% | 0 | 0 | 0 | .562639 | .150193 |
| Intimate Vocal | 200% | 0 | 0 | 0 | .551545 | .147745 |
| Vintage Warmth | 0% | 0 | 0 | 0 | .667759 | .182874 |
| Vintage Warmth | 50% | 0 | 0 | 0 | .645944 | .173216 |
| Vintage Warmth | 100% | 0 | 0 | 0 | .632539 | .165205 |
| Vintage Warmth | 200% | 0 | 0 | 0 | .608380 | .159031 |
| Wide Ambient | 0% | 0 | 0 | 0 | .667759 | .182874 |
| Wide Ambient | 50% | 0 | 0 | 0 | .637691 | .170028 |
| Wide Ambient | 100% | 0 | 0 | 0 | .608815 | .160659 |
| Wide Ambient | 200% | 0 | 0 | 0 | .601011 | .154268 |

## Executed checks

| Check | Result |
|---|---|
| Historical Release `ctest` | 289/289 passed in the previous cycle; no rerun |
| Final Release `ctest`, CI flags including `-Werror` | 297/297 passed |
| Final ASan + UBSan, CI flags | 297/297 passed |
| Final TSan configure/build/ctest via `setarch "$(uname -m)" -R`, CI flags | 297/297 passed |
| Kotlin `testDebugUnitTest` | 121 tests in 17 XML files; 0 failures, errors or skips |
| `assembleDebug` | Succeeded; APK at `app/build/outputs/apk/debug/app-debug.apk` |
| CI-equivalent clang-format dry run | Passed |
| `git diff --check` | Passed |

The final C++ lists preserve all 296 starting test names and add one test.
Kotlin preserves the 114 starting tests and adds seven. Logs and XML are
under `build/t9/final-{release,asan,tsan,android}/`.

The Kotlin tests use the real filesystem store and production style restore gate,
with a test bridge at native apply. They do not execute Compose, Android JNI
end-to-end, or HIL. The host PCM harness uses the production core DSP and
compares a fixed tail window, rather than the full automatically extended export
tail. The project round-trip does not serialize author preset JSON.

## Files changed

- `app/src/main/java/com/daw/ui/StudioApp.kt`
- `app/src/main/java/com/daw/ui/studio/ProjectStore.kt`
- `app/src/main/java/com/daw/ui/studio/StudioSession.kt`
- `app/src/main/java/com/daw/ui/studio/StylePreset.kt`
- `app/src/main/java/com/daw/ui/studio/StylePresetApplication.kt`
- `app/src/main/java/com/daw/ui/studio/UndoRedoManager.kt`
- `app/src/test/java/com/daw/ui/studio/ProjectStyleCompatibilityTest.kt`
- `app/src/test/java/com/daw/ui/studio/T9StylePresetValidationTest.kt`
- `core-dsp/src/StylePresetTransaction.cpp`
- `core-dsp/tests/StylePresetTransactionTest.cpp`
- `docs/specs/014-smart-mixing-integration.md`
- `docs/reports/T9-validation.md`
