# M5-T7.3c-R1 production integration checkpoint

**CI PENDING — independent acceptance required.**

- Branch: `feat/m5-spec021-t7.3c-production-integration`.
- Parent: `27a836a2a1d79b2ec52ac64e436a5610e345d816`, blocked by independent audit despite [5/5 historical CI jobs](https://github.com/obuhow/MyAndroidDAW/actions/runs/49545944919).
- Candidate: the revision containing this handoff. Feature-branch push triggers `.github/workflows/ci.yml`.
- Required exact-SHA jobs: clang-format, core-dsp Release, ASan + UBSan, TSan, Android debug APK. Inspect the `app-debug-apk` and `kotlin-junit-xml` artifacts in verification.

## R1 findings

| Finding | Correction and evidence |
|---|---|
| D1 — production eligibility and role application | Native uses committed roles, recorded clips and audibility. Role edits check native acknowledgement before UI persistence. Host coverage exercises empty Vocal strips, ambiguous audible Vocals and stale/open transactions. |
| D2 — export range and fallback | Validate the half-open window, snapshot identity and backing stores. Each M5 block must report Ready; failure returns explicit requested/effective processing and leaves the destination intact. |
| D3 — revision ownership and retries | Native owns committed inputs. The IO pump does not retry an unchanged rejection. A no-op transaction preserves source and settings revisions; if it revoked an accepted request, the pump can replace it when the transaction closes. Deferred slot admission remains native. |
| D4 — cache quota | Process-wide production disk ledger; worker and resource owners hold the reservation across retirement, export pins and engine replacement. The production limit is 1 GiB. |
| D5 — observable preparation status | Versioned JNI record reports requested/effective streams, request and active generations, readiness, progress, block result and latency; Kotlin publishes immutable observations. |
| D6 — export execution and lifetime | JNI starts an owned native worker job and Kotlin reads its result on IO. Native retains the snapshots while rendering. Project generation and coroutine cancellation gate publication. |
| D7 — status and provenance | `docs/tasks/M5-T7/STATUS.json` names the feature branch, records full SHAs and distinguishes the rejected candidate from R1. |
| D8 — evidence boundaries | Software criteria, device charters, exact-SHA CI and independent acceptance are accounted for separately. |

## Regression evidence

| Test | RED at rejected candidate | R1 assertion |
|---|---|---|
| `M5RangeStartingAfterSnapshotIsRejectedBeforeResourceLookup` | Reported missing resources for an invalid coordinate | Returns Invalid before resource lookup |
| `ExportPinsDiskReservationUntilFinalRelease` | Quota became zero while a pin survived; competing reservation admitted | 70/100 bytes remain charged with two pins, a 40-byte request is rejected even after coordinator replacement, and the final pin returns the ledger to zero, allowing the 40-byte request |
| `unchangedStaleRequestCannotKeepSubmitting` | Repeated submission for an unchanged stale input | Four pump turns produce one submission |

All five focused native tests pass, including both native RED cases. The
Float32 witness compares 128 finite samples from identical live and export
inputs (`maxAbs` rounds to `0.000000`; threshold `1e-6`). After invalidating live
preparation, the pinned snapshot still exports. Deleting its backing PCM
causes an explicit error and preserves the previously exported samples.

## Local verification

- Release CTest with `-Wall -Wextra -Wpedantic -Werror`: **777/777 PASS**.
  The registration comparison retained all 772 parent tests and added five.
- `:app:testDebugUnitTest`: **205/205 PASS**, including 10 M5 session tests.
  `:app:assembleDebug` passed; the APK contains `libdaw_engine.so` for both
  `arm64-v8a` and `x86_64`.
- Workflow-scope `clang-format --dry-run --Werror`, `git diff --check`, and
  duplicate-key JSON validation: PASS.
- Sanitizers and Android artifact inspection are exact-SHA CI obligations.

## Software verification scope

| ID | R1 evidence / remaining verification |
|---|---|
| T73C-C01 | Disabled path and M4 regression suite. |
| T73C-C02 | Committed roles, source geometry, Vocal eligibility and canonical identity host tests. |
| T73C-C03 | Native revision ownership, stale rejection and IO pump tests. |
| T73C-C04 | Latest-wins, stopped-boundary publication and reclamation host tests. |
| T73C-C05 | Versioned status decode and malformed-record rejection; Android runtime observation pending. |
| T73C-C06 | Pinned disk quota and cross-coordinator release; aggregate memory evidence remains separate. |
| T73C-C07 | Ready snapshot identity and ownership across invalidation. |
| T73C-C08 | Invalid half-open ranges, missing resources and destination preservation. |
| T73C-C09 | Focused Float32 Live/Export parity witness; full production parity remains open. |
| T73C-C10 | Native export worker and gated publication; Android JNI runtime exercise pending. |
| T73C-C11 | Existing recording/source-commit tests; capture overlap on device remains open. |
| T73C-C12 | Existing host callback safety and transport tests; sanitizers required in exact-SHA CI. |
| T73C-C13 | Release registrations, formatting and Kotlin tests; verify Android artifacts in CI. |
| T73C-C14 | Branch provenance, CI handoff and independent acceptance. |

These software verification rows are separate from the exploratory E2E-C1–C15 charters in `docs/E2E_SESSIONS.md`. Device/HIL outcomes are **UNKNOWN**.

Retain `M5-RT-CALLBACK-SERIALIZATION-01`, `M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`, non-zero stopped-seek reconstruction, emergency effective-latency L→0, the historical CTest manifest discrepancy, and aggregate memory obligations.

Verification session: resolve the exact pushed SHA, inspect the five jobs and artifacts, then seek independent acceptance. T7.4 and T8 remain separate.
