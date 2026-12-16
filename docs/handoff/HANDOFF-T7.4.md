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

## Implementation checkpoint — awaiting exact-SHA verification

| Criteria | Evidence in this checkpoint | Status |
|---|---|---|
| C01–C04 | Shared native memory ledger through entry, reclamation and export pins; overlapping prepared generations in the instrumented host witness; quota admission below, at and above 1 GiB across coordinator replacement. The fixed engine DSP/PDC baseline is measured separately by the existing preparation witness. Source PCM pre-existing in the project is borrowed, and excluded from incremental allocation totals. | Native checks pending |
| C05–C06 | `AudioEngineM5ProductionParity`: production callback and float export at 48 kHz. Full fixture: four deterministic stereo tracks, 16,384 frames, silence after frame 8191, all four prepared streams, enabled limiter and nonzero PDC. Compares 128/128 and 128/257 partitions; disabled and failed-cache M4 cases include ordinary reverb decay. The existing 128-sample and 17-frame focused witnesses remain. | Numerical results UNKNOWN |
| C07 | Seeks after source silence into the prepared Keys decay, compares cold-start Live and Export, repeats the seek, then replaces the generation and repeats. This covers prepared wet history and stopped reset; equivalence to an uninterrupted adaptive DSP run has not been established. | Numerical results UNKNOWN |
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
| Local QA regressions | 9 Python tests and storage wrapper regression passed |
| Production owned/category peaks and process RSS | UNKNOWN — extended witness pending |
| Live/Export peak, max error, RMS error, non-finite count | UNKNOWN — numerical artifact pending |
| Native Release, sanitizers, Android APK and Kotlin | UNKNOWN — candidate CI pending |
| Extended 5- and 30-minute duration evidence | UNKNOWN — candidate CI pending |
