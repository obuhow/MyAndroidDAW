# M5-T7.3b.3 — Architect Acceptance Summary

**Label:** This is the independent architect acceptance record for T7.3b.3
only. It does not accept full M5, T7.3c, T7.4, Android/HIL, a release, or a
merge to `main`.

Status: `T7_3B_3_ACCEPTED_AND_INTEGRATED`.

## 1. Accepted identity and scope

- Accepted implementation SHA: `cbd58d755265bebda7dbdac33c224c523c77bd47`.
- Accepted tree: `a9e7d85399b8a4500f29605195ae8cacc82332ce`.
- R1 parent: `04a6378d7295c755a493bb0ffaa6c408d83ca62e`.
- Integration base: `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`.
- Expected unchanged `main`: `8e4b0454335d7c4005952a02d694ab482914a09b`.
- Acceptance documentation SHA: the direct child of the accepted
  implementation produced by
  `docs(m5): accept seek coherence and sticky fallback (#T7.3b.3)`; the exact
  SHA is reported in the integration result because a commit cannot contain
  its own SHA.

The R1→R2 diff was reviewed completely: six files, +388/-16. The only
production file is `core-dsp/src/m5/M5SignalPath.cpp` (+10/-2). Its only
behavioral correction clamps the harmonic context exclusive end to the
remaining signed 64-bit project interval. `KeysTailControl::kMaxProjectSample`
is an int32 prepared-tail limit, not the general project-coordinate domain.
No DSP topology, resource ownership, failure classification, transport,
latency, synchronization, or publication contract was changed.

## 2. Focused R2 findings

| Finding | Independent reconciliation | Disposition |
| --- | --- | --- |
| Harmonic exclusive-end overflow | `HarmonicValidityClampsAtRepresentableProjectEndpoint` uses enabled harmonic processing, real modulation/harmony providers, an ordinary-coordinate independent reference, and a ghost-bypassed contrast. The accepted tail is `[INT64_MAX-511, INT64_MAX)`. It proves provider reads, nonzero harmonic contribution, finite PCM, reference peak > `1e-3`, and endpoint/reference `maxAbs <= 2e-6`; the exhausted cursor is rejected before lookup. | CLOSED |
| Rejected-coordinate graph state | `InvalidCoordinateDoesNotLatchResourceFallback` preserves the original assertions and additionally observes Tap samples/frame count, audible and observable style smoothing, read coordinates/counts, repeated malformed position, and two accepted continuation blocks against an uninterrupted reference (`maxAbs <= 2e-6`). Status remains Ready and no resource fallback is latched. | CLOSED |
| Stale restoration metric | Saved `/tmp/opencode/t733-r1/targeted.log` was recomputed across every restored row. Status 2 has values `0, 0, 1.49012e-8, 1.49012e-8`; statuses 3–5 also have a worst `1.49012e-8`. The affected R1 table now records `1.49012e-8`, within `2e-6`. | CLOSED |

The endpoint coordinate contract is therefore explicit: block intervals and
selector validity use signed-int64 project coordinates with an exclusive end;
an accepted interval may end at `INT64_MAX`, but no non-empty interval starts
there. The int32 Keys prepared-tail bound does not narrow this domain.

## 3. Independent I01–I16 reconciliation

| Gate | Accepted evidence | Disposition |
| --- | --- | --- |
| I01 | Candidate, tree, parent, integration base and unchanged main identified exactly. | PASS |
| I02 | Complete R1→R2 diff reviewed; production scope is the harmonic endpoint correction only. | PASS |
| I03 | Valid seek/reset publication and consumption evidence from checkpoint A remains applicable; R2 does not touch transport. | PASS |
| I04 | Invalid coordinates are rejected before reads, do not advance project position, and do not establish the resource-failure latch. | PASS |
| I05 | Genuine Missing/Stale/Invalid/Unavailable resource failures retain sticky complete-M4 fallback. | PASS |
| I06 | Only a valid stopped activation clears fallback and establishes fresh history. | PASS |
| I07 | Physical PDC, bypass and effective-latency contracts are unchanged; the emergency initial L→0 transition remains an explicit limitation. | PASS |
| I08 | Rejected calls preserve Tap and style state and accepted continuation matches an uninterrupted graph. | PASS |
| I09 | Prepared-read ownership, status classification, read counts and coordinates remain coherent. | PASS |
| I10 | Changed callback path is bounded arithmetic/control flow; measured C++ allocations/frees are 0/0. | PASS |
| I11 | Harmonic exclusive-end arithmetic is representable and preserves exclusive interval semantics. | PASS |
| I12 | Existing partition and supported-block invariance registrations remain present and pass. | PASS |
| I13 | Historical M4 parity evidence remains applicable: R2 changes neither `AudioEngine.cpp` nor the M4 `SignalPath` path. | PASS |
| I14 | Strict Release, complete regression, format and whitespace gates pass. | PASS |
| I15 | Exact candidate CI run `49486074752` has all five mandatory jobs successful, including APK and Kotlin execution. | PASS |
| I16 | The original P1 classification defect, W06 diagnostic defect and all three R2 focused findings are closed; no unresolved P0/P1 remains. | PASS |

No mandatory I gate is `NOT VERIFIED`.

## 4. A01–A16 and B01–B12 reconciliation

All A01–A16 remain PASS. The R2 production delta is downstream of valid
coordinate preflight and does not change seek publication/consumption,
AudioEngine ownership, reset, PDC, arbitration, recording, or M4 rendering.
A15 reuses the saved historical M4 witness: 245,760 finite samples,
`maxAbs=0`, bitwise identical. Reuse is justified because the R1→R2 diff is
empty for `app/src/main/cpp/AudioEngine.cpp`, `core-dsp/src/SignalPath.cpp`,
and the M4 ownership path. A16 is additionally supported by the endpoint and
seek RT witnesses with measured C++ allocations/frees 0/0.

All B01–B12 remain PASS. R2 preserves Policy C and every resource-failure
transition. B02 is strengthened: malformed coordinates now have direct
Ready/no-read/no-latch, Tap/style and uninterrupted-reference evidence. B11
retains the measured callback evidence and source audit; the correction adds
only subtraction, `min`, addition and a branch. The exact A and B matrices in
`HANDOFF-T7.3B3-A.md` and `HANDOFF-T7.3B3-B3.md` remain the authoritative
per-row witnesses, with R1/R2 evidence supplementing I04, I10, I11 and I16.

## 5. Independent local verification

- Incremental C++20 Release build in `build/m5-t7/release`, `-j2`, strict
  `-Wall -Wextra -Wpedantic -Werror`: PASS (`ninja: no work to do` on the exact
  already-built candidate).
- Focused endpoint, invalid-coordinate and seek/endpoint allocation witnesses:
  4/4 PASS. The seek witnesses printed allocations 0, frees 0.
- Separate Breath Glue and Harmonic Returns RT allocation witnesses: 3/3 PASS;
  their asserted measured allocation/free counts are 0/0.
- Fresh `ctest --show-only=json-v1`: 770 unique registrations. Set comparison
  against the saved R1 manifest preserves all 769 names and adds exactly
  `M5SignalPathTest.HarmonicValidityClampsAtRepresentableProjectEndpoint`.
- Full `ctest --test-dir build/m5-t7/release -j1 --output-on-failure`: 770/770
  PASS, 0 failures, 0 errors, 0 skipped, 0 disabled. Inspected JUnit SHA-256:
  `da4dbb6cf33826ac6115554bbf1a20b1fe26b1a3ba3d553dd4075637c01cd3df`.
- Full CI formatting scope (`core-dsp`, plus `app/src/main/cpp`) passes
  clang-format 18.1.8 `--dry-run --Werror`; `git diff --check` passes.

No local sanitizer or Android build was run, per `RESOURCE-GUARD-02`.

## 6. Exact-candidate CI and artifacts

Required run:
https://github.com/obuhow/MyAndroidDAW/actions/runs/49486074752

Head SHA is exactly `cbd58d755265bebda7dbdac33c224c523c77bd47`.
All five mandatory jobs succeeded:

- core-dsp ASan + UBSan: job `152340999352` (configure, build, test PASS).
- core-dsp Release: job `152340999722` (configure, build, full CTest PASS).
- core-dsp TSan: job `152340999776` (configure, build, test PASS).
- Android debug APK: job `152340999840`; both `Build debug APK` and
  `Run Kotlin unit tests` PASS.
- clang-format: job `152340999937`, full workflow scope PASS.

The new functional test is a `TEST` in `M5SignalPathTest.cpp`, is the sole new
CTest registration, and is therefore included in the Release, ASan/UBSan and
TSan suites that execute CTest.

Artifact **metadata** (contents were not inspected because unauthenticated ZIP
download returned 401):

- [app-debug-apk](https://github.com/obuhow/MyAndroidDAW/actions/runs/49486074752/artifacts/16854300505):
  id `16854300505`, 11,367,800 bytes,
  `sha256:1b6b09e89e5bb54501f6cd16c5f59e9cc2837f11c2f24e7fab8072eeab8ac5c1`,
  expires 2026-12-29.
- [kotlin-junit-xml](https://github.com/obuhow/MyAndroidDAW/actions/runs/49486074752/artifacts/16854215666):
  id `16854215666`, 15,780 bytes,
  `sha256:3f5880dd5b4e483d33b017244fd95c755d1d9dbae0c3fcc089573a8ed86eedcd`,
  expires 2026-12-29.

Artifact existence, size, digest, candidate association and upload-step
success are verified metadata. APK ABI/content and Kotlin XML contents/counts
are not claimed as inspected.

## 7. Extended workflows and preserved obligations

- Storage Witness Fast Feedback run
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49486074835: SUCCESS.
- DSP Extended Verification run
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49486074845: Resolve,
  Strict Release + manifest, ASan + UBSan, TSan and Storage Witness jobs all
  SUCCESS. `Aggregate report` failed only at `Generate report`.
- The smoke profile produced no `witness-metrics` artifact. The evidence
  collector intentionally exits nonzero when required report inputs are
  incomplete. Its generated `verification-report` metadata exists, but its ZIP
  contents and raw logs could not be inspected without authentication.

This is the already-recorded aggregate-evidence infrastructure limitation, not
a hidden success. `QA-INFRA-ASAN-EVIDENCE-01` remains open and final aggregate
measurement/report correction remains a T7.4 obligation. T7.3b.3 does not
claim measured 224 MiB aggregate compliance.

## 8. Preserved limitations and boundaries

- Preserve `M5-RT-CALLBACK-SERIALIZATION-01`.
- Preserve `M5-TRANSPORT-PROVISIONAL-AUDIO-01`.
- Preserve `QA-INFRA-ASAN-EVIDENCE-01`.
- The first genuine emergency fallback may transition declared latency L to
  zero effective latency; this accepted limitation is unchanged.
- Host PCM/RT evidence is not Android hardware or audible HIL acceptance.
- Raw sanitizer logs and artifact contents are not independently inspected.
- T7.3c was not begun. T7.4, full Live/Export acceptance, main merge, release
  and tags remain open and require separate authorization.

No unresolved P0/P1 finding remains for T7.3b.3.
