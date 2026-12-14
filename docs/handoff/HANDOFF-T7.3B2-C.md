# M5-T7.3b.2-C — Integrated Verification and Integration Readiness

## 1. Exact repository identity

- Branch: `feat/m5-spec021-signal-path-integration`
- HEAD / exact candidate: `5f269b2193bcb36b0e0429cb9df10110008d3618`
- Checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b` (direct parent of HEAD)
- Accepted T7.3b.1 base: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a` (direct parent of A)
- Remote implementation SHA: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a` (local branch is two commits ahead: A, B)
- Integration branch `feat/m5-adaptive-acoustics`: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`
- origin/main: `8e4b0454335d7c4005952a02d694ab482914a09b`
- Working tree: clean at verification start.
- Range verified: `e2d30e3..5f269b2` (A + B).

## 2. Normative requirement traceability

Legend: PASS = existing witness establishes requirement.

### A01–A18 (checkpoint A, controlled transport transition)

| ID | Requirement | Witness | Result |
|---|---|---|---|
| A01 | Gain restarts with complete M4, later edits keep stream | `AudioEngineM5Transition.GainRestartsWithCompleteM4AndLaterEditsKeepStream` | PASS |
| A02 | Restart waits for reader drain, bundle/revision retained before drain | `AudioEngineM5Transition.GainWaitsForReaderAndResumesAtDrainedSample` | PASS |
| A03 | Drained coordinate is first new block start | same + position assertions | PASS |
| A04 | Pending seek wins over drained sample, applied once | `AudioEngineM5Transition.PendingSeekWinsOverDrainedSampleAndIsNotReplayed` | PASS |
| A05 | Restarted PCM matches independent M4 within 2e-6 | `compareM4` in Gain/Continuous tests | PASS (maxAbs=0) |
| A06 | Old Active cleared, no effective M5 latency | `expectTransition` assertions | PASS |
| A07 | Stop during drain prevents restart | `AudioEngineM5Transition.StopPublishedDuringDrainPreventsRestart` | PASS |
| A08 | Stop during device start rolls back provisional stream | `AudioEngineM5Transition.StopDuringDeviceStartRollsBackProvisionalStream` | PASS |
| A09 | Close/replacement during drain prevents restart | `ProjectCloseDuringDrainPreventsRestart`, `ProjectReplacementDuringDrainPreventsRestart` | PASS |
| A10 | Shutdown during drain prevents restart and reclaims | `ShutdownDuringDrainPreventsRestartAndReclaims` | PASS |
| A11 | Recording/overdub priority; edits do not interrupt capture | `PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture`, `GainLeavesAnActiveM4OverdubOnTheSameStreams` | PASS |
| A12 | Output open failure leaves stopped, no retry | `OutputOpenFailureLeavesStoppedWithoutRetry` | PASS |
| A13 | Output start failure leaves stopped, no retry | `OutputStartFailureLeavesStoppedWithoutRetry` | PASS |
| A14 | Subsequent edits under M4 cause no further lifecycle work | `GainRestartsWithCompleteM4AndLaterEditsKeepStream` (second edit) | PASS |
| A15 | Ready publication does not intercept running M4 | `AudioEngineM5StoppedBoundary.ReadyPublicationDoesNotInterceptRunningM4` | PASS |
| A16 | Prohibited edits stop/invalidate without reopening | `Active/AudioEngineM5ActiveInvalidation.DetachesBeforePublishingChangeAndNeverHotReplaces/*` | PASS |
| A17 | Stopped start publishes Active before first block; in-flight pin; cancellation lifetime | stopped-boundary + lifecycle tests | PASS |
| A18 | Callback allocates/frees no C++ objects | `AudioEngineM5StoppedBoundary.CallbackDoesNotAllocateOrFreeCppObjects` | PASS (0/0) |

### B01–B22 (checkpoint B, replacement lifecycle)

| ID | Requirement | Witness | Result |
|---|---|---|---|
| B01 | Equivalent refresh keeps Active during preparation | `AudioEngineM5Transition.EquivalentRefreshKeepsActiveDuringPreparation` | PASS |
| B02 | Ready preserves PCM until next stopped start | `AudioEngineM5Transition.EquivalentReadyPreservesPcmUntilNextStoppedStart` | PASS (96 samples, maxAbs=0) |
| B03 | Ready does not bind until stopped start | same (explicit Stop/Start) | PASS |
| B04 | Failed refresh keeps Active and latency | `AudioEngineM5Transition.FailedRefreshKeepsActiveAndItsLatency` | PASS |
| B05 | Continuous edits render only latest, restart M4 once | `AudioEngineM5Transition.ContinuousEditsRenderOnlyLatestAndRestartM4Once` | PASS |
| B06 | Running fallback M4 stays uninterrupted during edits | same | PASS |
| B07 | In-flight cancelled, pending superseded, latest only captured | `AudioEngineM5Lifecycle.ReplacementsBoundPendingAndActiveSnapshotRetention`, `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump` | PASS |
| B08 | Late Ready cannot replace newer Ready/failure | `AudioEngineM5Lifecycle.LateReadyCannotReplaceNewReadyOrFailure`, `M5RenderCoordinatorTest.OldReadyFailureAndResourceLimitCannotOverwriteNewReady` | PASS |
| B09 | Late Failed/ResourceLimited rejected | coordinator test | PASS |
| B10 | Two-entry cap under pressure; reservation until barrier | `M5RenderCoordinatorTest.LateWorkerStopReleasesRetiringSlotForReuse` | PASS |
| B11 | Backpressure/Deferred; incompatible waits for Stop | `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump`, `IncompatibleRequestWaitsForStopInsteadOfRestarting` | PASS |
| B12 | Held requests do not capture until barrier then one capture | same | PASS |
| B13 | Project replacement wins between reclamation and capture | `AudioEngineM5Deferred.ProjectReplacementWinsBetweenReclamationAndDeferredCapture` | PASS |
| B14 | Cancellation clears intent without stopping compatible Active | `AudioEngineM5Deferred.CancellationClearsIntentWithoutStoppingCompatibleActive` | PASS |
| B15 | Close/replace/shutdown clear obsolete intent | `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/*` | PASS |
| B16 | In-flight callback pins Active across close; both barriers required | `AudioEngineM5StoppedBoundary.InFlightCallbackPinsActiveBundleEvenWhenCloseReturns`, coordinator tests | PASS |
| B17 | Failure/limit preserves M4; out-of-range uses M4 | `AudioEngineM5Lifecycle.PreparationFailureAndResourceLimitPreserveM4`, `AudioEngineM5StoppedBoundary.BlockOutsidePreparedRangeUsesFullM4AndZeroEffectiveLatency` | PASS |
| B18 | Ready publication leaves transport/playhead/latency unchanged | refresh + Ready publication tests | PASS |
| B19 | Only latest complete bundle activates | `AudioEngineM5Transition.ContinuousEdits...`, `ReadyInvalidatedBeforeStartCannotBecomeActive`, `MissingStreamKeepsCompleteM4`, deferred revocation source/settings | PASS |
| B20 | A restart/drain/recording/cancellation regressions | transition tests | PASS |
| B21 | Callback 0 allocations/frees | `AudioEngineM5StoppedBoundary.CallbackDoesNotAllocateOrFreeCppObjects` | PASS (0/0) |
| B22 | Registration audit 733 -> 750, 0 removed/renamed | CTest name-set comparison | PASS |

### REV-A01–REV-A04

| ID | Requirement | Evidence | Result |
|---|---|---|---|
| REV-A01 | Allowlist/publication table (Gain/Pan/Mute/Solo/EQ/Send/Reverb/Style) | `PlaybackOnlyAllowlistUsesTheSameBoundary` + invalid/retired/topology cases | PASS |
| REV-A02 | Provisional admission and rollback | `StopDuringDeviceStartRollsBackProvisionalStream` (expanded) | PASS |
| REV-A03 | Intent arbitration for Stop/Close/replace/shutdown/record/cancel/seek | named transition tests | PASS |
| REV-A04 | Locks, RT, final verification | source audit + 733 registrations | PASS |

### REV-B01–REV-B04

| ID | Requirement | Evidence | Result |
|---|---|---|---|
| REV-B01 | Semantic render identity/binding provenance independent of serial/generation | `EquivalentReadyPreservesPcmUntilNextStoppedStart`, `GlueConfigurationChangeCannotKeepOldActive` | PASS |
| REV-B02 | One inline resource-free deferred intent; at most one capture after slot release | `BackpressureRetainsOnlyLatestMetadataUntilPump`, `ProjectReplacementWinsBetweenReclamationAndDeferredCapture`, `PermanentBudgetRejectionEndsDeferralWithoutInterruptingActive` | PASS |
| REV-B03 | Requested identity/result/Ready/Active/block/effective-latency independence | refresh, failed-refresh, deferred-budget, Ready-publication, late-result tests | PASS |
| REV-B04 | Latest valid intent owns stopped-start eligibility | `SupersededReadyCannotActivateBeforeDeferredReplacementCompletes`, backpressure, cancel/replace/shutdown witnesses | PASS |

### Requirements deferred to later tasks (NOT completed here)

- T7.3b.3: Seek/PDC.
- T7.3c: Production wiring / Kotlin/JNI cache root.
- T7.4: Measured aggregate memory compliance.
- Later: Live/Export parity, Android runtime/HIL, device verification.

## 3. A+B acceptance reconciliation

- Architect verdict recorded: A and B ACCEPTED AND COMMITTED.
- A base: `e2d30e3`; A checkpoint: `9e3b373`; B: `5f269b2`.
- A and B preserve all 714 T7.3b.1 baseline names; A adds 15, B adds 14 -> 750 current.
- No P0/P1 findings reported in A or B.
- Numerical evidence retained: restart 128 samples maxAbs=0; refresh 96 samples maxAbs=0; continuous editing 128 samples maxAbs=0; historical M4 245760 samples maxAbs=0.
- Open risks preserved: `M5-RT-CALLBACK-SERIALIZATION-01`, `M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`.

## 4. Integrated lifecycle verification

The 16-step scenario in the task is established collectively by the A/B witnesses:

1. Active M5 A playing - `startActive(true)` in transition tests.
2. Compatible refresh B begins - `submitM5Preparation` equivalent.
3. A remains effective - B01.
4. B Ready without interrupting playback - B02/B18.
5. Incompatible allowlisted edit - A restart path.
6. Callback admission revoked, readers drain - A02/A07.
7. Old M5 resources detach before mutation publication - A16.
8. Authorized playback resumes with complete M4 - A01/A03/A05.
9. Subsequent edits preserve running M4 stream - A14/B06.
10. New preparation requests supersede older - B07/B12.
11. Capacity pressure retains only bounded latest metadata - B11/B12.
12. Late worker completions cannot restore obsolete state - B08/B09.
13. Latest compatible bundle becomes Ready - B19.
14. Ready does not interrupt playback - B18.
15. User stops playback - B03.
16. Next valid start selects only latest complete compatible bundle - B03/B19.

No additional integrated witness was required; no duplicate test added.

## 5. RT and ownership audit

- `AudioEngine::onAudioReady()` is unchanged (no diff lines reference it).
- No new callback allocation/free, mutex, wait, I/O, JNI, logging, syscall, shared_ptr ownership operation, or reclamation in callback path.
- Lock order `m5OperationMutex_` -> `streamOperationMutex_` -> `controlMutex_` -> worker mutex preserved; `transportIntentMutex_` remains a control-thread leaf.
- No blocking device operation while holding intent mutex; no worker join/heavy preparation under publication locks.
- No third admitted resource entry; deferred intent owns no PCM pins, resource entries or reservations.
- Source-pin accounting preserved.
- No new DSP graph.
- Host instrumentation only; device callback serialization not established.

## 6. Resource accounting

Unchanged limits verified analytically and by tests:
- Two admitted entries.
- 128 MiB worker temporary.
- 64 MiB derived PCM.
- 32 MiB timeline/indexes.
- 224 MiB aggregate incremental target.
- 1 GiB derived cache quota.
- Existing source-pin limits.

Deferred intent:
- Compile-time cap: 4608 bytes.
- Host value size: 4304 bytes.
- Host optional owner size: 4312 bytes.
- No deferred PCM ownership or resource reservation.

T7.3b.1 provisional-capture accounting is reconciled to final B admission: metadata-only deferred intent, cancellation/supersession, at most one capture after slot release.

Source-pin and admission accounting are logical bounds, not measured memory:
- Admitted entry count is a logical slot count (default coordinator capacity = 2).
- Source PCM is accounted by summing `ClipPayload::byteSize()` of distinct pinned payloads against the 64 MiB resident PCM budget during capture; no additional copy is retained beyond the shared `ClipPayload` owners.
- Worker temporary, derived PCM, timeline/index and aggregate limits are budget constants enforced by `M5RenderBudget`, not process RSS measurements.
- Measured aggregate RSS and T7.4 compliance remain unclaimed and pending T7.4.

Measured RSS / T7.4 compliance not claimed.

## 7. Numerical results

Commands and results:

1. Controlled restart (Gain):
   - Test: `AudioEngineM5Transition.GainRestartsWithCompleteM4AndLaterEditsKeepStream`
   - Result: 128 finite samples, peak=0.264129, referencePeak=0.264129, maxAbs=0.
2. Compatible refresh:
   - Test: `AudioEngineM5Transition.EquivalentReadyPreservesPcmUntilNextStoppedStart`
   - Result: 96 finite samples, referencePeak=0.302038, maxAbs=0, latency=47.
3. Continuous editing:
   - Test: `AudioEngineM5Transition.ContinuousEditsRenderOnlyLatestAndRestartM4Once`
   - Result: 128 finite samples, peak=0.264129, referencePeak=0.264129, maxAbs=0; one M5-induced restart, zero additional.
4. Historical M4 parity:
   - Relinked witness binary vs archived historical engine at `b260ea120e5cdf8fee57831a167b62c1b6b933d4`.
   - Result: 245760 finite interleaved samples, peak=0.909931123, maxAbs=0, identical SHA-256 `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01`.

Reconciliation of restart sample counts:
- Checkpoint A reported 224 restart comparison samples. That figure is the sum of four A gain-restart coordinate blocks (128 + 64 + 16 + 16), each compared independently against freshly prepared M4 and each maxAbs=0.
- The headline single-block rerun in checkpoint C compares 128 samples (`GainRestartsWithCompleteM4AndLaterEditsKeepStream`), maxAbs=0.
- Retained A evidence (224 total across four coordinates) plus fresh C evidence (128 single-block) are consistent; no conflict. Continuous editing witness compares 128 samples, maxAbs=0, with exactly one M5-induced restart.

All maxAbs <= 2e-6; no NaN/Inf; exact software restart coordinate.

## 8. Full CTest regression

- Build dir: `/tmp/opencode/m5-r1-build` (Release, C++20, `-Wall -Wextra -Wpedantic -Werror`).
- Incremental build: `-j2`, PASS (0.25s, up to date).
- Full suite: `ctest --test-dir /tmp/opencode/m5-r1-build --output-on-failure -j1`
- Result: 750/750 PASS, 61.20s, exit code 0.
- No skipped/disabled tests; all 714 T7.3b.1 baseline names preserved; 750 current registrations.

## 9. Formatting and repository checks

- clang-format 18.1.8, full CI scope (`core-dsp`, `app/src/main/cpp`), `--dry-run --Werror`: PASS.
- `git diff --check`: PASS.
- `git status --short`: clean at verification start.
- Base-to-candidate stat: 10 files changed, +2383/-111.

## 10. Additional tests

None added in C (verification-only). No commit made.

## 11. Exact changed files in C

- `docs/handoff/HANDOFF-T7.3B2-C.md` (this file, uncommitted).
- No production or test source changes.

## 12. Proposed CI procedure (for architect approval)

- Required jobs are gated by commit message on push to `feat/m5-spec021-signal-path-integration`.
- To execute all five required jobs (clang-format, Release, ASan+UBSan, TSan, Android debug APK), push a commit whose message contains `[verify-no-storage]` (as used for T7.3b.1). Do not use conflicting markers.
- `dsp-extended` and `storage-witness-fast` run on push with smoke profile for `[verify-no-storage]`; storage 5/30 min require separate markers if needed.
- Proposed steps: (1) commit handoff + any final verification notes with message containing `[verify-no-storage]`; (2) push implementation branch; (3) record exact SHA and workflow run IDs in verification session; (4) do not merge or tag without approval.
- No push/dispatch performed in this checkpoint.

## 13. Remaining risks and dependencies

- `M5-RT-CALLBACK-SERIALIZATION-01`: host tests do not prove Android callback serialization.
- `M5-TRANSPORT-PROVISIONAL-AUDIO-01`: provisional M4 PCM may be submitted before restart commits.
- `QA-INFRA-ASAN-EVIDENCE-01`: extended verification report pipeline issue preserved.
- Software coordinates do not establish audible or PDC-correct coordinates.
- Production preparation-pump scheduling remains T7.3c.
- Measured aggregate memory remains T7.4.
- Exact-SHA CI, Android runtime and HIL remain pending.
- Full M5 acceptance not claimed.

## 14. Handoff path

`docs/handoff/HANDOFF-T7.3B2-C.md`
