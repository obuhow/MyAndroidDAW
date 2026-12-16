# M5-T7.3c-R3.1 export publication checkpoint

**ACCEPTED — see `docs/handoff/ACCEPTANCE-T7.3C.md`. Independent delta
acceptance of R3.1 on `d0c24909eae336a228f4f22130bddf349868386a` is complete;
all five mandatory CI jobs succeeded. Raw JUnit/APK/ASan-log contents were
not opened (unauthenticated artifact ZIP 401, job-log endpoint 403); counts
are anchored to source derivation validated against the measured R1 manifest,
the verified R3→R3.1 zero-delta, and CI step gating.**

- Task branch: `feat/m5-spec021-t7.3c-production-integration`. The commit containing this R3.1 handoff is the candidate; resolve its full SHA with Git. The feature push triggers `.github/workflows/ci.yml`.
- Integration boundary: `feat/m5-adaptive-acoustics` at `33b0a3429979d711ea3e38b1b4f1084346df7a4e`.
- Rejected R3 base `cb97f5b50531054864824bb350cf9149e0ebef10`: [CI run 49712817737](https://github.com/obuhow/MyAndroidDAW/actions/runs/49712817737), **4/5 PASS**. Recovered job logs confirm formatting, 778/778 each in Release, ASan+UBSan and TSan, and 10/10 focused repetitions. APK build and Kotlin compilation passed; JUnit records 214/215 passed with one failure and zero skipped.
- R2 base `dccb8d9fef245097c570a79736337dac0e6778d9`: [CI run 49709099574](https://github.com/obuhow/MyAndroidDAW/actions/runs/49709099574), **5/5 PASS; independent acceptance BLOCKED**. Raw test counts, sanitizer/repetition logs, JUnit and APK contents were not independently verified.
- Original candidate `27a836a2a1d79b2ec52ac64e436a5610e345d816`: blocked by independent audit despite [historical 5/5 CI](https://github.com/obuhow/MyAndroidDAW/actions/runs/49545944919).
- R1 / R2 base `60fa8782984f0fa37cdc8476d78cc2ab1363892e`: [CI run 49693893033](https://github.com/obuhow/MyAndroidDAW/actions/runs/49693893033), 4/5 jobs passed. Release and TSan each passed 777/777. Formatting and Android passed. [ASan+UBSan job 153074192963](https://github.com/obuhow/MyAndroidDAW/actions/runs/49693893033/job/153074192963) failed at Test: 776/777, CTest exit 8, registration 290. The recovered archive is `logs_134331715293.zip`.

## P0 — stopped activation and competing edit

The sole R1 failure was `AudioEngineM5StoppedBoundary.CommitSerializesWithACompetingSettingsEdit`, `AudioEngineRecordingTest.cpp:2204`: `isTransportActive()` was false when true was expected. Test times: Release 0.02 s, TSan 0.08 s, ASan+UBSan 0.09 s; ASan+UBSan suite 237.96 s. The recovered log shows an assertion, with no ASan memory violation or UBSan runtime diagnostic.

This is a timing-sensitive production synchronization defect. `startTransport()` publishes `CompetingTransportCommand` before taking the preparation, stream-operation and control locks. Stopped activation commits the Ready bundle during that operation. On R1, leaving the function released the stream-operation lock before the command destructor retired the intent. A waiting `setTrackReverbSend()` could then own the stream, find the newly active bundle, and see the already-committed Play as a live competitor. `beginM5TransitionLocked()` drains playback and records `Superseded` without granting an M4 restart; the edit still advances the settings revision and invalidates the bundle. The test allowed either side of this retirement window. The command (`9e3b3737`) and operation locks (`dff9658b`) both predate R1; the same destruction order is present on the integration base and original candidate.

R2 retains early intent publication and retires it under the operation locks. The original test now gates Play immediately after its operation, applies Send while Play is still in flight to the caller, and checks `RestartedM4`, project sample, revision, second output-open and absence of active M5. `ReadyInvalidatedBeforeStartCannotBecomeActive` checks the reverse order: one M4 start, no stale activation or restart. No waits were lengthened. The test hook is host-only and outside RT.

## D1–D8 checkpoint and evidence

| Finding | R2 correction or retained evidence | Remaining verification |
|---|---|---|
| D1 — production role changes and Undo/Redo | Mix-only restore requires native strip acknowledgement before publishing UI/history; replays prior strips on rejection. Native eligibility test adds Other→Bass→Vocal and source-revision checks; Kotlin `roleOnlyUndoRedoKeepsHistoryOnNativeRejectionAndRecovers` covers the editor path. | Exact-SHA tests; JNI call-site behavior on Android. |
| D2 — export range and explicit outcome | Invalid M5 ranges and unavailable inputs carry a concrete failure reason. `CapturedM5SnapshotExportsFloatPcmWithLiveParity` checks a 17-frame non-zero half-open subrange in 8-frame blocks, bundle identity, failed reads and destination preservation. `M5ExportValidatesHalfOpenWindowAndLeavesExistingDestination` adds empty and negative ranges. | Exact-SHA tests; this does not establish full production parity. |
| D3 — synchronization and retry ownership | Native owns revisions and admission. Kotlin discards a poll observation across resource/configuration invalidation and lifecycle publication rejects a closed session. Existing no-op, stale retry, project replacement and shutdown witnesses remain registered. | Exact-SHA concurrency tests and Android observation. |
| D4 — export-pinned quota lifecycle | Existing 100-byte witness retains 70 bytes with two pins, denies 40 bytes across coordinator replacement and admits it after the final pin. The real PCM witness now checks the production ledger and directory across engine replacement, cancellation, failed read, and final export snapshot release. | Exact-SHA execution. Aggregate memory and 1 GiB admission remain mandatory T7.4 evidence. |
| D5 — JNI status validation | Retains V1/18 fields; adds invalid progress, generation and latency combinations and valid active decoding to `statusDecodesReadyIdentityAndRejectsMalformedVersionOrState`. | Exact-SHA Kotlin tests; real JNI record on Android. |
| D6 — export worker stabilization and publication | Single native worker observes token cancellation before inputs, between blocks and before file replacement. Admission, completion and result claim are synchronized; abandoned output is deleted by its last owner. Worker exceptions report requested processing with effective None/Unavailable. `CancelledExportStopsBetweenBlocksAndPreservesDestination` and the earlier gated Kotlin tests remain. R3 adds a one-shot publication decision and eight controlled interleaving witnesses below. | Exact-SHA tests; direct JNI worker admission/ownership and Android MediaStore runtime coverage remain open. |
| D7 — status and provenance | `docs/tasks/M5-T7/STATUS.json` preserves branch lineage, rejected R1 and the integration SHA. | Verify remote ref and CI SHA. |
| D8 — evidence boundaries | Original software criteria restored below; exact-SHA verification and device/HIL evidence remain distinct. | Five mandatory job conclusions and artifacts; independent acceptance later. |

**D6 publication boundary.** R2 independently checked cancellation and readiness and recorded no final authorization. A successful provider update could also be lost at dispatcher return. In R3, a per-export `ExportPublication` claims one pending attempt and reads the original caller Job's activity while `clipCommitMutex` holds the project generation stable and `EngineLifecycle.publish` holds session readiness stable. That read is the authorization point. Both guards are released before the synchronous `IS_PENDING=0` update. The outcome is recorded as `Published` or `Failed` before the caller can lose transport of the result to cancellation. An aborted attempt or failed update tries to discard the pending row; successful publication keeps it. Render, copy, provider I/O and cleanup run outside both guards. This follows Spec 021 §§8–10 and Spec 005's staged MediaStore export; it does not depend on interrupting an in-flight provider call.

The targeted worker review found the native path unchanged: `nativeReleaseExport` still requests cancellation and retires the job token, timed polling still releases it in `finally`, and the worker retains its bounded admission and synchronized completion/claim. Worker captures retain style and M5 snapshot ownership; Kotlin releases its tokens in `finally`. Native staging, destination-preserving rename and export-pinned disk reservations are unchanged. Kotlin still reclaims claimed render files after the publication attempt.

`ProjectStoreRevisionTest` adds cancellation, retirement and replacement before authorization; cancellation and retirement after authorization; provider failure; cancellation after success before dispatcher return; and duplicate attempts. These use the production authorization and pending-entry cleanup helper, fake provider callbacks and controlled barriers. R2 historical behavioral RED for publication is **UNVERIFIED**; the defect was independently confirmed in source.

**R3.1 provider-failure regression.** [Diagnostics artifact 16960271888](https://github.com/obuhow/MyAndroidDAW/actions/runs/49712817737/artifacts/16960271888) identifies `ProjectStoreRevisionTest.providerFailureAfterAuthorizationIsRecordedAndDiscardsPendingExport`: the `assertEquals(failure, export.await().exceptionOrNull())` at R3 line 643 compared distinct `IOException` objects, both with message `Provider rejected publication`. Line 638 is the enclosing test entry. kotlinx.coroutines stack-trace recovery can deliver a same-type exception copy with the original as its cause across `withContext`. R3.1 checks the delivered type, message and original identity (directly or as the cause). It still requires the original instance in `Failed`, one provider call, both temporary files reclaimed, and the existing destination preserved. No production code changes. The other seven scenarios passed on R3; all eight await exact-SHA R3.1 results.

## Original acceptance matrix

The checkpoint evidence column tracks R2 coverage and the targeted R3 additions. R3.1 exact-SHA verification remains pending.

| ID | Original definition | Existing evidence | Checkpoint evidence | Remaining gap / responsible gate | Status |
|---|---|---|---|---|---|
| T73C-C01 | Production M5 activation. | Host stopped activation, typed stream and committed eligibility witnesses. | Role edits and source revision coverage. | Exact-SHA T7.3c software verification; production JNI exercise at Android gate. | Pending |
| T73C-C02 | Disabled M5 preserves M4. | Host M4 regression and disabled pump tests. | Existing checks retained. | Exact-SHA T7.3c software verification. | Pending |
| T73C-C03 | Project replacement rejects stale results. | Deferred replacement and revision tests; gated export invalidation. | Poll observation guard; R3 rejects stale publication under the replacement mutex and discards pending output. | Exact-SHA T7.3c software verification; Android provider exercise. | Pending |
| T73C-C04 | Session close/restart ownership. | Registry lifecycle, preparation shutdown and pinned export coverage. | Worker cancellation and cache pin across engine replacement; R3 retirement-before/after-authorization witnesses and one-shot publication. | Exact-SHA T7.3c software verification and direct JNI runtime verification. | Pending |
| T73C-C05 | Missing/inaccessible/corrupt cache fallback. | Host complete-M4 and sticky fallback checks. | Real PCM subrange export fails explicitly on loss of cache data. | T7.3c software verification of production cache failure variants. | Partial |
| T73C-C06 | No automatic recovery during playback. | Sticky fallback and `DetachesBeforePublishingChangeAndNeverHotReplaces`. | Existing checks retained. | Exact-SHA T7.3c software verification. | Pending |
| T73C-C07 | Valid stopped activation. | Stopped Ready activation and compatible restart tests. | Both edit/Play orderings, including exact M4 restart sample. | Exact-SHA T7.3c software verification and focused sanitizer repetitions. | Pending |
| T73C-C08 | Invalid transport request preserves valid pending command. | Host invalid seek and transport ownership tests. | Existing checks retained. | Exact-SHA T7.3c software verification. | Pending |
| T73C-C09 | Production M5 Live/Export numerical parity. | One 64-frame stereo/128-sample PCM-only block, zero declared latency; maxAbs rounded to `0.000000` at `1e-6` threshold. | PCM subrange vs full export slice. | Full modulation/harmonic/Keys-wet, latency, tails and partitions: mandatory release evidence; confirm T7.3c/T7.4 gate with architect. | Partial |
| T73C-C10 | Production M4 fallback Live/Export parity. | Host live fallback vs M4 and focused M4 live vs export snapshot, separately. | Existing checks retained. | Direct production fallback-to-export parity remains T7.3c software evidence; confirm gate with architect. | Partial |
| T73C-C11 | PDC, reset, overdub, tail and stopped-seek semantics. | Host transport/seek/overdub and DSP tests. | Edit-triggered M4 restart position assertion. | T7.3c software verification; non-zero stopped-seek reconstruction remains a release obligation; capture overlap at HIL. | Partial |
| T73C-C12 | Production RT safety. | Historical host callback allocation/free witnesses. | No new RT work; exact-SHA sanitizer checkpoints. | T7.3c host verification and HIL; preserve open RT risks. | Pending |
| T73C-C13 | Kotlin/JNI lifecycle and configuration validation. | Versioned decode, native validation and lifecycle tests. | Malformed-status coverage and role acknowledgement checks; R3 provider success/failure survives independently of coroutine result delivery. | T7.3c exact-SHA Kotlin/APK; actual Android JNI runtime acceptance. | Pending |
| T73C-C14 | Cache quota and sample-rate compatibility. | Small quota/pin, native validation and incompatible transport sample-rate witnesses. | Real ledger/directory retention and release across export outcomes. | T7.3c exact-SHA tests; production 1 GiB admission and aggregate accounting at T7.4. | Partial |

The E2E-C1–C15 charters in `docs/E2E_SESSIONS.md` remain separate; Android runtime and HIL outcomes are **UNKNOWN**. Preserve `M5-RT-CALLBACK-SERIALIZATION-01`, `M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`, emergency effective-latency L→0 and the historical CTest manifest discrepancy. T8 owns full UI/persistence activation.

## Acceptance outcome (R3.1)

Independent delta acceptance is recorded in `docs/handoff/ACCEPTANCE-T7.3C.md`.
CI run [`49714694154`](https://github.com/obuhow/MyAndroidDAW/actions/runs/49714694154)
on `d0c2490` succeeded 5/5. C++ 778 registrations and Kotlin 215 declarations
are confirmed from source, with the R3→R3.1 delta verified as evidence-only
(no production or test-declaration change); the ASan stopped-boundary
repetition step and its evidence upload both succeeded. Raw JUnit XML, ASan
logs and APK ABI contents remain uninspected: unauthenticated artifact ZIP
download returns 401 and the job-log endpoint returns 403 in this environment.
T73C-C05/C09/C10/C11/C14 stay Partial for T7.4 and release gates.

## Verification handoff

- Historical R1 local checks: 777/777 Release C++ and 205/205 Kotlin; debug APK contained arm64-v8a and x86_64. Historical D1–D4 behavioral RED is **UNVERIFIED**; a missing API at the rejected parent is not behavioral evidence.
- Resource Guard denied R2 local execution. Recheck at 03:17 UTC on 2026-12-16: 2.49 GiB available against a 5 GiB minimum, 99.97% swap used against an 80% limit. No R2 local RED/GREEN or repetitions were executed.
- The source retains all 777 C++ and 205 Kotlin registrations and adds one C++ and two Kotlin tests (778 C++ and 207 Kotlin expected). Verify the discovered and executed counts on the candidate.
- R3 adds eight Kotlin tests (215 source test declarations; 778 C++ still expected). Resource Guard denied local build admission (3.40 GiB available vs 5.50 GiB effective floor; 99.7% swap vs 80% limit). No local R3 tests ran.
- R3.1 retains all 215 Kotlin declarations and the 778 C++ registrations. Resource Guard denied local build admission (4.04 GiB available vs 5.50 GiB effective floor; 99.7% swap vs 80% limit). No local R3.1 tests ran. Full production Live/Export parity, aggregate memory, production quota, non-zero stopped-seek reconstruction, Android runtime and HIL remain mandatory obligations.
- Verify clang-format, strict core-dsp Release, ASan+UBSan, TSan, and Android debug APK/Kotlin on the same pushed SHA. Inspect `core-dsp-asan-ubsan-evidence`, `core-dsp-asan-ubsan-stopped-boundary`, `app-debug-apk`, and `kotlin-junit-xml`. The ASan job saves the full suite evidence first, then runs up to ten focused iterations, stopping on the first failure. These iterations do not substitute for the suite.
