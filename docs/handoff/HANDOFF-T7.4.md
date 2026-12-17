# M5-T7.4 — Production resource accounting and numerical verification

Base: `0f658a858e58537a32932a4af9256429acae314c`. The [integration run](https://github.com/obuhow/MyAndroidDAW/actions/runs/49721512400) passed all five mandatory jobs on that SHA. Candidate branch: `feat/m5-spec021-t7.4-resources-parity`.

## M5-AUTONOMOUS-03 — production ownership correction

**SELF-VERIFIED on host; independent acceptance pending.** This commit is the
candidate. Push selects the five [mandatory jobs](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml)
and the six [extended jobs](https://github.com/obuhow/MyAndroidDAW/actions/workflows/dsp-extended.yml)
(`full`, both sanitizers). The CI outcome and artifact contents must be tracked on this exact SHA.

| ID | Evidence on this correction |
|---|---|
| T74-C01 | The instrumented host witness uses `AudioEngine::submitCurrentM5Preparation`, real worker preparation, publication, stopped activation, and production export capture, with only the device boundary stubbed. Simultaneous owned and reserved peaks are under 234,881,024 B in this fixture. Process RSS is reported separately. |
| T74-C02 | PCM and timeline prefetch are measured with their respective resident pools; timeline providers are measured with the timeline pool. The store indexes are arithmetic and file-backed. The worker subtotal conservatively includes generation/store metadata alongside analysis, tuner and wet workspaces. One byte below, exactly at, and one byte above each category boundary are tested at coordinator admission with rollback checks. An overlapping request also tests aggregate exhaustion. |
| T74-C03 | Admission boundary for the shared 1 GiB disk ledger plus real finalized files with overlapping reservations. The witness replaces the engine with an old export pin outstanding, injects a filesystem error on the last pin release, verifies the disk charge remains, then retries removal on the next production admission. |
| T74-C04 | The production witness overlaps Active with prepared-but-unpublished worker resources, then holds cancellation at the worker barrier with a deferred intent and verifies both owners remain charged. It checks stale detached + Ready before reclamation, Export-only, replacement and final release. The multi-stream refresh now compares completed **count** with required **popcount**; the old comparison stopped Active unexpectedly. Export-only metadata is measured heap ownership; the export has a disk charge and no remaining worker/Live charges. |
| T74-C05 / C07 | Four-stream Live/Export fixture with independently excited A4 resonance; nonzero on/off peaks and zero observed parity error at full start and the off-hop stopped seek. The disk PCM oracle and Spec 019 Tremolo anchor remain covered. |
| T74-C06 / C08 | Focused host runs include complete M4 comparison, production cache failures and stopped recovery. |
| T74-C09 / C10 | The report now validates both direct and production memory measurements from the SHA-bound log. Full Release, sanitizer, Android/Kotlin and 5/30-minute extended archive evidence is UNKNOWN pending candidate CI. The short local run cannot supply a `PASS` artifact for the extended report. |

### Task Metrics Report — Stage A1–A4

| Metric | Host result |
|---|---:|
| Fixture | 48 kHz, 16,384 frames, 4 streams; 3 distinct sources shared across 6 clip descriptors |
| Simultaneous incremental owned heap peak (C++ allocator requests plus witness overhead) | 12,569,262 B |
| Owned peaks by budget group: worker and metadata / PCM+prefetch / timelines+prefetch | 1,400,550 / 8,458,168 / 4,088,984 B |
| Reservations at aggregate peak: worker / PCM / timelines / total | 4,194,304 / 8,403,424 / 4,067,296 / 16,665,024 B |
| Capture heap peak / borrowed pre-existing source ownership | 1,948 / 393,912 B; no project PCM copied in capture |
| Export-only backing heap / inline snapshot / Live pool+prefetch | 6,620 / 880 / 0 B |
| Disk ledger: overlap / one pinned generation / final release | 548,256 / 274,128 / 0 B |
| Process RSS, short preparation witness | 33,884 KiB |
| Focused host checks / CI numerical filter | 200/200 in 3.46 s (49,688 KiB RSS); 8/8 in 2.38 s (31,924 KiB RSS) |
| Harmonic delta, full / stopped seek at frame 9263 | 0.00456881151 / 0.00497764349 in each path; 32,768 / 14,262 interleaved samples per setting; zero max abs, RMS, bit differences and non-finite; 59 frames PDC |
| Local QA | 10 Python tests, storage wrapper, profile resolver, formatting and diff checks passed |

The owned peak is a simultaneous heap measurement, not a sum of category
maxima. The fixed engine and DSP/PDC baseline, worker stack, and allocator/OS
memory outside the instrumented C++ allocations are separate. The existing
DSP/PDC probe reports 3,034,600 B prepared and 40 B heap allocation peak; it is
not part of the two-generation incremental peak. There is no whole-app RSS
claim. Review C01–C10 on this SHA, prioritizing C01/C02/C04/C05/C07/C09.

## M5-AUTONOMOUS-02 — ownership and harmonic-return follow-up

Baseline `1beee25c0a76689a6a3496d0e9861b88195f0f59` passed [mandatory CI](https://github.com/obuhow/MyAndroidDAW/actions/runs/49760605756) (5/5) and [full extended verification](https://github.com/obuhow/MyAndroidDAW/actions/runs/49760605942) (6/6). Exact `head_sha` and job outcomes were verified via REST. Archive contents are UNKNOWN; the successful runs apply to the baseline SHA.

**Local follow-up: SELF-VERIFIED.** Independent review is pending. The working tree has no follow-up commit or CI run.

| ID | Follow-up disposition |
|---|---|
| T74-C01 | PARTIAL — the short instrumented witness measured two overlapping generations using the coordinator and direct preparation. Production capture/worker owned-byte measurement remains outstanding. |
| T74-C02 | PARTIAL — exact and over-limit admission passed for all categories. The host allocation instrument counts prefetch in its non-pool peak; production admission includes prefetch with the corresponding resident pool. A production reconciliation is still needed. |
| T74-C03 | Host checks passed at the 1 GiB admission boundary and across engine replacement. Preparation-only timelines release quota after successful removal; the backing-store directory remains charged through the last pin. Full extended evidence is pending for this follow-up. |
| T74-C04 | SELF-VERIFIED — atomic admission splits worker and Live resident charges. The stopped barrier releases the worker charge; reclamation releases the Live charge. Production Export pins immutable stores and their directory; two-generation instrumentation checks that pins keep no Live pool/prefetch allocations. Host tests exercise multiple pins, replacement, cancellation and failed reads. |
| T74-C05 | SELF-VERIFIED — the A4 Keys / independent E5 Vocal fixture asserts an active A4 note and measures an enabled/disabled resonator delta in each path. Live and Export matched bitwise for both settings. |
| T74-C06 | Existing host Policy C/M4 comparison retained. |
| T74-C07 | SELF-VERIFIED for the excited harmonic case — Live and Export match bitwise after the off-hop stopped seek, with a measured resonator delta in both. The existing disk PCM oracle and Tremolo coverage remain. |
| T74-C08 | Existing host cache-failure and stopped recovery coverage retained. |
| T74-C09 | PARTIAL — exact-SHA metadata of baseline verified; follow-up full extended evidence outstanding. |
| T74-C10 | Baseline mandatory CI passed; follow-up requires its own exact-SHA mandatory run. |

### Task Metrics Report — M5-AUTONOMOUS-02

| Metric | Measured result |
|---|---|
| Focused host checks | 169/169 passed, 0 disabled, 4.73 s; peak process RSS 48,532 KiB. The 8 tests selected by the CI numerical-evidence filter also passed on a separate run. Changed translation units linked with the existing base archive under strict C++20 and `-Werror`. |
| Harmonic full start, 128/257 partitions, 59 frames PDC | 32,768 interleaved samples compared per setting; Live/Export max absolute and RMS error 0, 0 bit differences and 0 non-finite. Peak 0.50118720531463623 in both settings; on/off peak delta 0.00456881151 in each path. |
| Harmonic stopped seek, project frame 9,263, 128/257 partitions, 59 frames PDC | 14,262 interleaved samples compared per setting; max absolute and RMS error 0, 0 bit differences and 0 non-finite. Peak off 0.34791159629821777, on 0.35074689984321594; on/off peak delta 0.00497764349 in each path. |
| Short preparation witness (two generations, 96,000 frames apiece) | Owned peaks: non-pool 1,388,050 B, PCM pool 8,448,800 B, timeline pool 4,078,880 B; simultaneous aggregate 12,555,456 B. Peaks by category may occur at different instants. Process RSS 19,572 KiB. |
| Reservations at short witness aggregate peak | Worker 4,194,304 B, PCM 8,403,424 B, timeline 4,067,296 B; total 16,665,024 B. |
| Export lifetime in short witness | 14,152 B tracked store/directory metadata; 0 B Live pool/prefetch allocations and 0 B Live reservations after reclamation. After final release, 0 incremental tracked bytes remained. |
| Production PCM-only snapshot, disk ledger | 139,296 B reserved during preparation; 131,344 B while pinned after preparation, including after engine teardown. Last pin release returned the ledger to its starting value. |
| Synthetic acceptance boundaries | Worker 134,217,728 B; PCM 67,108,864 B; timeline 33,554,432 B; aggregate 234,881,024 B; disk 1,073,741,824 B. Exact-limit admission and above-limit rejection passed. |
| Local QA | 10 Python tests and 2 shell regressions passed. |
| Production capture/worker owned-byte peak, original CI archive values, follow-up full Release/ASan+UBSan/TSan/Android and extended duration evidence | UNKNOWN. The short instrumented witness excludes the length-scaling runs. |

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
