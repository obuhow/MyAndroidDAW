# M5-T7.3b.1 — Architect Acceptance Summary

**Label:** This document is an explicitly labelled architect acceptance summary.
The original independent audit report is not available in this local session or
filesystem; no independent report is fabricated here. All evidence below is taken
from the task specification, repository history, local verification records, and
the CI references cited in section 9.

Status: `T7_3B_1_ACCEPTED_AND_INTEGRATED` (limited to T7.3b.1 only).
Do not claim full M5 acceptance.

## 1. Accepted SHAs

- Accepted implementation SHA: `dff9658bd154804db50ef9dfb6f03e6e823d9219`
  (`feat(m5): activate prepared render bundles at stopped boundaries (#T7.3b.1-D)`).
- Formatting correction SHA: `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`
  (`style(m5): fix namespace closing formatting (#T7.3b.1)`), direct child of the
  accepted implementation SHA. Diff is formatting-only (namespace-closing comments
  in `app/src/main/cpp/AudioEngine.cpp` and
  `core-dsp/tests/AudioEngineRecordingTest.cpp`).
- Exact-SHA CI-verified candidate: `e8a59fe48e3f4c568c4d5cce8040892004cccd4a`
  (`ci(m5): verify T7.3b.1 integration [verify-no-storage]`).
- Acceptance documentation SHA: recorded in the final report of this gate
  (this commit; see section 12).
- Integration base (expected): `d573091c9d8a61a5937c8ba88eebe838981c1a5a`.
- Expected main (unchanged): `8e4b0454335d7c4005952a02d694ab482914a09b`.

## 2. Independent audit verdict

Independent audit verdict: **ACCEPTED — T7.3b.1**.

- 13/13 mandatory stopped-boundary scenarios: PASS.
- Independent full Release CTest: 714/714 PASS.
- Independent full regression duration: 63.95 seconds.
- Required exact-SHA CI jobs: 5/5 PASS.
- Independent historical M4 parity: 245,760 finite samples, maxAbs = 0.
- Bass routing RED and GREEN independently reproduced.
- Host callback instrumentation: zero measured C++ allocations/frees.
- Source-level concurrency and ownership audit: PASS.
- No P0 or P1 findings reported.
- Resource admission bounds verified analytically.

This acceptance is limited to T7.3b.1. It does not constitute full M5
acceptance.

## 3. Mandatory scenario results (13/13)

| # | Scenario | Result |
|---|----------|--------|
| 1 | M5 disabled parity — M4 output unchanged, M5 off by default | PASS |
| 2 | Ready — compatible request yields a full Ready bundle | PASS |
| 3 | Stopped activation — activation only at stopped transport with proven callback quiescence (closed output stream) | PASS |
| 4 | Incomplete/stale rejection — incomplete bundle or stale generation not activated | PASS |
| 5 | Supersede-cancel — new request cancels old; no stale activation | PASS |
| 6 | PCM lifetime — source PCM pinned until worker ack; no release while callback may reference | PASS |
| 7 | Quota rejection — over-budget request → `ResourceLimited`, M4 safe | PASS |
| 8 | Incompatible rate — non-48 kHz request rejected explicitly; M4 retained; PCM not reinterpreted | PASS |
| 9 | Missing Vocal — Bass never substituted for missing Vocal | PASS |
| 10 | Shutdown while running — worker safely joined off-RT; no detached threads | PASS |
| 11 | Retired bundle lifetime — retiring bundle released only after active read ack | PASS |
| 12 | No RT allocation — no alloc/free/mutex/IO/JNI/join in callback (fake Oboe + allocation wrappers) | PASS (host evidence; see section 8) |
| 13 | Real nonzero output — M5 path produces nonzero sound, not silence | PASS |

The 14th scenario referenced only by number in the originating task has no
recorded description anywhere; per the task owner it is excluded and does not
block T7.3b.1.

## 4. Independent full regression

- Full Release CTest: 714/714 PASS.
- Duration: 63.95 seconds.
- CTest registration count: 714 (>= 649 required).
- Full-repository clang-format (`core-dsp` and `app/src/main/cpp`, all
  `*.h`/`*.cpp`): PASS.
- `git diff --check`: PASS.

## 5. Numerical witnesses

- M4 parity: 245,760 finite samples, peak 0.909931123, `maxAbs = 0`
  (required `<= 2e-6`).
- Live M5 PCM stopped-boundary case: full CTest pass, including
  `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency`.
- Bass replacement: expected 0.176776692, M4 0.176776692, M5 0.176776692,
  delta 0.
- Callback lifetime / RT allocation cases: included in the 714/714 CTest pass.

## 6. RT and concurrency findings

- Lock order observed in `AudioEngine`: `m5OperationMutex_` →
  `streamOperationMutex_` → `controlMutex_` → worker mutex.
- RT callback remains allocation/mutex/IO/JNI/join free in the host-tested
  paths.
- Stopped-boundary activation requires proven callback quiescence through
  `closeOutputStream()` (`requestStop()` then `close()`), not merely an
  `isPlaying_`/`playbackActive_` flag.
- No new functionality was added by the integration gate; the change is
  limited to namespace-closing comments (formatting) on top of the accepted
  implementation.

## 7. Resource accounting boundaries

Resource admission bounds verified analytically (per independent audit):

- Worker/temp limit: 128 MiB.
- Resident PCM limit: 64 MiB.
- Resident timeline limit: 32 MiB.
- Aggregate limit: 224 MiB.
- Disk cache limit: 1 GiB (production); separate from the 32 GiB test-only
  storage witness quota.
- Quota admission without partial reservation; pending/active/retiring/
  cancelled-running entries accounted.

Measured aggregate memory compliance is NOT verified (see section 8).

## 8. Verification boundaries (preserved, not upgraded)

- CI job conclusions verified for the accepted SHA.
- CI-reported Release, ASan/UBSan, TSan and Kotlin test counts are NOT
  VERIFIED (only job conclusions are verified).
- Raw sanitizer logs and artifact contents are NOT VERIFIED due to
  authentication restrictions.
- Actual APK ABI contents are NOT VERIFIED.
- Android runtime and HIL are NOT VERIFIED.
- Measured aggregate memory compliance is NOT VERIFIED.
- Host RT evidence (scenario 12) does not establish device RT acceptance.

Architect accepts the current T7.3b.1 scope with these documented evidence
limitations. They are not erased or silently upgraded.

## 9. CI run and artifact references

- Core-dsp Linux CI:
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351891
- Extended Verification:
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351823
- Storage Witness:
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351913
- APK artifact:
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351891/artifacts/16714473763
- Kotlin JUnit artifact:
  https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351891/artifacts/16715166787

## 10. P2/P3 findings

- No P0 or P1 findings were reported by the independent audit.
- No P2/P3 findings are itemized in the available acceptance evidence
  supplied for this gate. Any minor findings remain tracked as deferred work
  under section 11 and are not silently dismissed.

## 11. Remaining verification gaps / open tasks

Kept open (not implemented by this gate):

- T7.3b.2 — Running replacement.
- T7.3b.3 — Seek and PDC.
- T7.3c — Production configuration, preparation pump and cache-root wiring.
- Full M5 Live/Export parity.
- T7.4 — Measured aggregate memory verification.
- Android runtime and HIL.
- QA-INFRA-ASAN-EVIDENCE-01 (deferred infrastructure defect; see
  `docs/handoff/QA-INFRA-ASAN-EVIDENCE-01.md`).

## 12. Architect acceptance decision

ACCEPTED — T7.3b.1 (limited scope). Integration authorized as a fast-forward
of `feat/m5-adaptive-acoustics` to the acceptance documentation commit, with
no merge commit, rebase, or force-push. Main is not merged; no tags or releases
are created.

## 13. Deferred infrastructure defect (recorded separately)

See `docs/handoff/QA-INFRA-ASAN-EVIDENCE-01.md` for the full record of
`QA-INFRA-ASAN-EVIDENCE-01`. Summary: `scripts/qa/generate_report.py:236`
requires the literal string `detect_leaks=1` in uploaded ASan Testing logs;
classified as a pre-existing report-generation defect. Not fixed in this gate.
No sanitizer checks weakened.
