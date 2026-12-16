# M5-T7.4 — Production resource accounting and numerical verification

Base: `0f658a858e58537a32932a4af9256429acae314c`. The [integration run](https://github.com/obuhow/MyAndroidDAW/actions/runs/49721512400) passed all five mandatory jobs on that SHA. Candidate branch: `feat/m5-spec021-t7.4-resources-parity`.

## Acceptance criteria

These supplement Spec 021 §§4, 8, 10–11 and the existing M5-T7 acceptance record. The original T73C-C01–C14 definitions in `HANDOFF-T7.3C.md` remain authoritative.

| ID | Required evidence | T7.3c evidence carried forward |
|---|---|---|
| T74-C01 | Measured simultaneous incremental M5 ownership and reservations within 234881024 bytes. Separately report process RSS. | C14 |
| T74-C02 | Worker/temp ≤128 MiB, resident PCM/prefetch ≤64 MiB, timelines/indexes ≤32 MiB; reject above each limit. | C14 |
| T74-C03 | Production 1 GiB cache: below, at, and above admission boundaries, including pinned resources across coordinator replacement. | C14 |
| T74-C04 | Charge each owned allocation once across pending, active, retiring, cancelled-running, and export-pinned lifetimes; verify releases and rollback. | C14 |
| T74-C05 | Production Live/Export parity: disabled and full M5, modulation/harmonics, Keys wet, PDC, tails, range, partitions and prepared identity. Require bitwise equality where operation order matches; otherwise justify the Spec 018/019 bound of 2e-6 absolute. | C09 (retain the existing stricter 1e-6 focused checks) |
| T74-C06 | Compare complete Policy C production fallback directly with M4 export. | C10 |
| T74-C07 | Non-zero stopped seek: reset, PDC, causal history, tails, repeat and replacement through production transport. | C11; capture overlap remains T9 |
| T74-C08 | Host production cache and preparation failures select complete M4; no hot recovery; valid stopped recovery. | C05 |
| T74-C09 | SHA-bound measured artifacts, strict validation of required metrics; actual five- and thirty-minute extended runs and preparation witness kept separate from mandatory CI. | C14 and CI-01 |
| T74-C10 | Exact-SHA format, strict Release, ASan+UBSan, TSan, Android APK and Kotlin, with existing regression/RT coverage preserved. | C12/C13; runtime and HIL remain T9 |

## Pre-implementation inventory

- Existing: focused 128-sample and 17-frame production comparisons; small-quota and real export disk-pin lifecycle checks; instrumented preparation and extended storage witnesses.
- Missing: simultaneous production memory ownership measurements, exact production quota admission, full production numerical matrix, stopped-seek reconstruction, cache failure variants, and validated artifact provenance.
- Production seam: the coordinator's entry-local memory counters drop reservations before export pins or deferred reclamation release resources. Extend the native coordinator/resource ownership seam; keep the Kotlin/JNI configuration ABI stable.
- Tests: exercise bounded admission/lifetimes, the production callback and export, and the extended artifact validator. T8 may overlap only if it edits native coordination or changes its resource assumptions; keep T8 status, UI, presets and persistence separate.

## Failed candidate and correction

Candidate `60c5a1de6d9b64439ef93635f3b989ca7b7560be` failed
[mandatory CI](https://github.com/obuhow/MyAndroidDAW/actions/runs/49726416555)
and [extended CI](https://github.com/obuhow/MyAndroidDAW/actions/runs/49726416433).
The available Release, ASan+UBSan and TSan logs identify the same two failing
tests: `FullBundleAndNonzeroStoppedSeek` and `DisabledAndCacheFailureMatchCompleteM4`.
The sanitizer logs contain no ASan, UBSan, leak or TSan diagnostics. The Release
manifest step was skipped after CTest failed, so the aggregate report also
lacked the manifest.

A reused `SignalPath` kept limiter release gain across output preparation. The
first fresh start passed; after playback, the stopped seek differed from a
cold export by `0.00094619393348693848`, and the subsequent M4 fallback differed
from M4 export by `2.3245811462402344e-06`. An isolated same-rate preparation
probe reproduced residual gain (`0.0102933` maximum absolute difference).
Output preparation now clears streaming state before activation. The first
causal modulation frame after reset supplies the rate for Tremolo's Spec 019
absolute phase anchor. Later context changes keep continuous phase.

Extended CI captures the registration manifest before CTest and reports
sanitizer job outcomes separately from diagnostics.

## Correction checkpoint — exact-SHA verification

| Criteria | Evidence in this checkpoint | Status |
|---|---|---|
| C01–C04 | Shared native memory ledger through entry, reclamation and export pins; overlapping prepared generations in the instrumented host witness; quota admission below, at and above 1 GiB across coordinator replacement. The fixed engine DSP/PDC baseline is measured separately by the existing preparation witness. Source PCM pre-existing in the project is borrowed, and excluded from incremental allocation totals. | Native checks pending |
| C05–C06 | `AudioEngineM5ProductionParity`: production callback and float export at 48 kHz. Full fixture: four deterministic stereo tracks, 16,384 frames, silence after frame 8191, all four prepared streams, enabled limiter and nonzero PDC. Compares 128/128 and 128/257 partitions; disabled and failed-cache M4 cases include ordinary reverb decay. The existing 128-sample and 17-frame focused witnesses remain. | Numerical results UNKNOWN |
| C07 | The full graph checks playhead position, prepared Keys decay, cold Live/Export parity, repeated seek and replacement. A separate production test reads Bass and Keys from disk at an off-hop target and computes the 12-frame parallel delay, cold Glue and limiter independently of live and export routing. A focused test checks the causal-tempo Tremolo phase anchor. Streaming DSP restarts cold; Spec 019's seek anchor does not replay an uninterrupted rate trajectory. | Numerical results UNKNOWN |
| C08 | Missing, truncated and malformed wet files exercise complete M4, zero effective latency, no hot recovery, and stopped recovery. Tests cover resident pages masking a now-invalid backing store. | Native checks pending |
| C09 | Report requires SHA-bound, log-validated artifacts for the selected storage durations and overlapping preparation measurement. The 1 GiB production admission and 32 GiB extended capacity are reported separately. Python parser and shell wrapper regressions pass locally. | Extended runs pending |
| C10 | Standard feature-branch CI plus a Release numerical artifact carrying the tested SHA and GoogleTest properties. | CI pending |

Resource Guard denied full local native builds and long witnesses. Local checks
are limited to strict C++ syntax, formatting, and QA regressions. Mandatory CI
and the `full` profile of DSP Extended Verification provide runtime evidence;
acceptance requires the same candidate SHA for both. Android runtime and HIL
remain T9.

### Task Metrics Report

| Metric | Result |
|---|---|
| Local QA regressions | 10 Python tests and storage wrapper regression passed |
| Production owned/category peaks and process RSS | UNKNOWN — extended witness pending |
| Live/Export peak, max error, RMS error, non-finite count | UNKNOWN — numerical artifact pending |
| Native Release, sanitizers, Android APK and Kotlin | UNKNOWN — candidate CI pending |
| Extended 5- and 30-minute duration evidence | UNKNOWN — candidate CI pending |

Historical measurements from `60c5a1d` (baseline only):

| Metric | Measured |
|---|---:|
| Strict Release | 779 / 781 passed; 0 skipped |
| Full bundle, 128/128 and 128/257 partitions | 32,768 samples each; max abs and RMS error 0; peak 0.50118720531463623; 0 non-finite; 59 frames of PDC |
| Stopped seek, 113/257 partitions | 15,360 samples; max abs 0.00094619393348693848; RMS 0.00019374729922616021; peak 0.029964061453938484; 0 non-finite; 59 frames of PDC |
| Disabled M4 and each of three failed-cache variants | 93,440 samples each; disabled max abs and RMS error 0; fallback max abs 2.3245811462402344e-06, RMS 3.707422398247787e-08; peak 0.50118720531463623; 0 non-finite; 0 additional frames |
| Two-generation preparation, owned worker / PCM / timelines / aggregate (bytes) | 1,388,022 / 8,448,800 / 4,078,880 / 12,555,154 |
| Two-generation preparation, reserved worker / PCM / timelines / aggregate (bytes) | 8,388,608 / 8,403,424 / 4,067,296 / 20,859,328 |
| Preparation RSS / retained bytes after release | 31,968 KiB / 0 bytes |
| Boundary-test peak reserved memory | 234,881,024 bytes; category and 1 GiB quota assertions passed |
| 5-minute storage (1 GiB quota) | 14,400,000 frames; 244,349,888 peak reserved disk bytes; 22,976 KiB RSS |
| 30-minute storage (32 GiB witness capacity) | 86,400,000 frames; 1,466,099,888 peak reserved disk bytes; 24,168 KiB RSS |
