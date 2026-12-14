# M5-T7.3b.2-B — Replacement lifecycle and latest-request-wins

## Identity and scope

- Branch: `feat/m5-spec021-signal-path-integration`.
- Exact base and accepted checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b`.
- Direct parent and both live remote heads (`feat/m5-spec021-signal-path-integration`
  and `feat/m5-adaptive-acoustics`): `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`.
- Clean at entry; parent is the T7.3b.1 acceptance commit and includes accepted
  implementation `dff9658bd154804db50ef9dfb6f03e6e823d9219` and the
  exact-SHA CI candidate `e8a59fe48e3f4c568c4d5cce8040892004cccd4a`.
- Preliminary architect review used the uncommitted working diff. Final
  reconciliation is recorded by the local B commit; remote refs were not updated.

## Existing mechanism and correction

| Requirement | Existing mechanism | Gap at A | B correction |
|---|---|---|---|
| Compatible refresh | Native submit allocates a new request serial; capture shares validated immutable source; cache directory is request-specific | Submit stops every Active bundle | Keep the compatible binding and graph; track Active provenance independently |
| Continuous editing | A performs the allowlisted stop/drain/restart with complete M4; mutations revoke old preparation | No separate admission path if both entries are pinned | Retain one scalar intent, cancel the predecessor and admit from the pump |
| Pending/in-flight supersession | Coordinator cancellation and pump; one worker pending slot | No metadata-only intent when admission must wait | Reuse cancellation and stop events; overwrite the sole deferred intent |
| Late Ready/Failed/ResourceLimited | Coordinator requires current identity, exact generation and Rendering state | No defect found | Direct positive/negative witnesses, including all three late outcomes |
| Ready and activation | Pump publishes Ready; stopped start validates and binds | Equivalent submit unnecessarily stops before Ready | Keep Ready separate from Active; reuse stopped start and A transport arbitration |
| Reclamation | Worker stopped event plus stream-owned callback revoke/drain | No new barrier needed | Same barriers; reaping stays non-RT |
| Status | Independent preparation, Active, selection, block and latency fields | Slot pressure conflated with a resource-budget failure | `Backpressured` return, `Deferred` status, and latest requested identity |

## API, compatibility and activation

Native `AudioEngine::submitM5Preparation`, `cancelM5Preparation`,
`advanceM5Preparation`, `m5PreparationStatus`, and `shutdownM5Preparation`
retain their signatures. `M5PreparationStatus::requestedIdentity` is an optional
identity for the latest context-valid intent or candidate. `requested` remains
the sanitized requested DSP configuration. The coordinator adds
`[[nodiscard]] bool hasReplacementSlot() const noexcept`. Its
`RequestResult::Backpressured` means no entry was available and no reservation
was made; the coordinator does not own a retry argument. Its `State::Deferred`
means unadmitted slot pressure. The native engine owns its sole retry intent
and reports `Deferred` for as long as it is retained. `ResourceLimited` marks
an actual allocation, quota or budget rejection. An invalid deferred capture
terminates as `Failed`; mutations that revoke intent report `Stale`.

Engine epoch, exact project ID and numeric key, open coherent context, session
generation, and current source and settings revisions are validated before
capture. Active compatibility compares the full existing `M5RenderIdentity`
with only `.request` normalized to the Active serial. This includes range,
sample rate, source/geometry/role fields, Lead Vocal identity, modulation,
harmonic, MicroTuner, reverb, tail, algorithm and cache format. The explicit
Vocal source slot and exact required/complete stream mask must match as well.
The existing Active binding must match its own preparation generation and
provenance; B need not have the same request serial or generation. Output rate
must match the attached config and render identity. The attached DSP config is
installed only at a stopped start; config setters detach before changing it.
The unchanged config, complete streams and dependency identities preserve the
latency contract while A is bound. A block outside the usable M5 range still
falls back through the existing complete M4 path.

Equivalent regeneration uses the existing request-specific cache directory,
render and cache validation; the persistent key, format and DSP are unchanged.
Ready B never changes A's binding, stateful graph, transport, playhead or
latency. Failure of compatible B can coexist with effective A. An immediate
incompatible native request retains A's existing stopped-only behavior. If it
was deferred while Active was pinned, its pump waits until the stream has been
stopped rather than issuing a transport command. Allowlisted committed edits
use checkpoint A's controlled M4 transition; further edits under M4 have no
Active M5 to stop. At stopped start, the existing validation checks current
identity and exact generation, complete typed streams, config and output rate,
range and playback window. Only the latest complete compatible Ready is bound;
otherwise the engine uses complete M4. The pump never binds resources.

`state` is preparation outcome, `ready` is the latest complete candidate, and
`active` is the attached generation. `selection`, `blockResult`, and effective
latency remain separate; an attached generation whose block falls back is not
effective M5 for that block. Retiring is coordinator ownership bookkeeping and
is never reported as current Ready or effective Active.

## Ownership, bounds and linearization

- The engine owns at most one deferred value: `M5RenderIdentity` (including
  monotonic request serial), session generation, engine epoch, stream mask,
  Vocal slot, `M5RenderBudget`, and an inline 4096-byte null-terminated native
  cache path. Embedded NUL and paths longer than 4095 bytes are rejected. The
  intent has a compile-time **4608-byte maximum** and no heap-owned payload,
  pointer, view, source pin, resource handle, or reservation. The exact ID is
  checked at submission; an existing session generation cannot change its
  exact ID. Retry checks the still-open context, the original session/epoch,
  key, both revisions, and the full capture predicate before acquiring PCM.
- Submit takes `m5OperationMutex_ → streamOperationMutex_ → controlMutex_`.
  Under `controlMutex_`, assigning a deferred value after invalidating the older
  request linearizes deferral; coordinator request admission linearizes an
  admitted request. A later submission supersedes the retained intent. A
  preparation-only submission does not publish a competing transport command.
  Cancellation retains A's command arbitration, revokes the latest intent or
  render, and does not detach the separately bound compatible A when cancelling
  a refresh. Cancelling A itself retains the existing controlled stop.
- Stop/activate, relevant edits, project gates and close serialize on
  `streamOperationMutex_ → controlMutex_`. Shutdown also owns the preparation
  mutex, clears intent/eligibility before joining, and refuses new submissions.
  Coordinator worker operations take the worker mutex as a leaf; the worker
  never takes engine locks. `transportIntentMutex_` remains A's control-thread
  leaf; command publication releases it before acquiring operation locks.
- Pump consumes completions and worker stop events under the preparation/control
  locks. A Ready publication linearizes at the coordinator's complete/current
  acceptance under control. Reclamation batches are destroyed outside control
  before admission. When a deferred slot is available, the pump acquires the
  stream lock then control, rechecks the intent and slot, and attempts at most
  one capture. There is no timer, queue, or retry loop. The existing stopped-start
  binding commit is the Active linearization point.
- A valid ingress request may construct one provisional pin snapshot before
  replacing a releasable entry; that snapshot is separate from admitted entry
  accounting. If both entries may be pinned, submit first supersedes and reaps;
  if capacity is still unavailable, it saves only metadata and does not capture.
  Subsequent pumps cannot create a third admitted entry. Each capture retains
  the existing per-snapshot source-pin accounting, including shared backing
  de-duplication; Active tracking adds only a reference to existing project
  provenance. All previous limits remain: **2 entries; 128 MiB worker temporary;
  64 MiB derived PCM; 32 MiB timeline/index; 224 MiB aggregate incremental
  target; 1 GiB derived-cache quota**.
- The worker's generation-specific stop proves it no longer owns the snapshot.
  It does not prove callback quiescence. A's stream revoke/close/drain and graph
  detach are still required before the coordinator can reclaim bound resources.
  All resource destruction remains non-RT.

## Changed files

- `app/src/main/cpp/AudioEngine.h`, `app/src/main/cpp/AudioEngine.cpp`
- `core-dsp/include/dsp/m5/M5RenderCoordinator.h`,
  `core-dsp/src/m5/M5RenderCoordinator.cpp`
- `core-dsp/tests/AudioEngineRecordingTest.cpp`,
  `core-dsp/tests/M5RenderCoordinatorTest.cpp`
- `core-dsp/tests/support/oboe/Oboe.h` (fake close counter)
- `docs/handoff/HANDOFF-T7.3B2-B.md`

## B01–B22 acceptance matrix

Each `Suite.Test` below is an exact CTest registration. The expected outcome
column gives the assertion contract and the sequence column gives the initial
state and deterministic ordering.

| ID | Test | Initial state → event ordering | Expected outcome |
|---|---|---|---|
| B01 | `AudioEngineM5Transition.EquivalentRefreshKeepsActiveDuringPreparation` | Active A → render one block → submit equivalent B → hold worker | A's generation and started stream remain effective while preparing B |
| B02 | `AudioEngineM5Transition.EquivalentReadyPreservesPcmUntilNextStoppedStart` | Independent A reference → refresh A with B held across one block → publish B → next block | Same finite running PCM and stream, zero extra closes/opens/starts |
| B03 | `AudioEngineM5Transition.EquivalentReadyPreservesPcmUntilNextStoppedStart` | A Active, B Ready → explicit Stop → explicit Start | B is not bound by publication and becomes Active only on later start |
| B04 | `AudioEngineM5Transition.FailedRefreshKeepsActiveAndItsLatency` | Active A → refresh into a regular file instead of a cache directory → worker stop → pump | B Failed, A generation, stream, playhead and effective latency preserved |
| B05 | `AudioEngineM5Transition.ContinuousEditsRenderOnlyLatestAndRestartM4Once` | Active A → first allowlisted gain edit → restarted stream at committed sample | Exactly one controlled transition; complete M4 matches independent M4 |
| B06 | `AudioEngineM5Transition.ContinuousEditsRenderOnlyLatestAndRestartM4Once` | Running fallback M4 → gain/source edits → superseding requests and Ready | Same restarted stream with zero additional close/open/start |
| B07 | `AudioEngineM5Lifecycle.ReplacementsBoundPendingAndActiveSnapshotRetention`; `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump` | Hold renderer → submit twelve replacements; separately hold A and B → defer twice → acknowledge B | In-flight cancelled, pending superseded, and only latest deferred intent captured/admitted |
| B08 | `AudioEngineM5Lifecycle.LateReadyCannotReplaceNewReadyOrFailure`; `M5RenderCoordinatorTest.OldReadyFailureAndResourceLimitCannotOverwriteNewReady` | Gate old final delivery while admitting newer work; separately inject old Ready after newer Ready with A bound | No change to current Ready/status or bound A |
| B09 | `M5RenderCoordinatorTest.OldReadyFailureAndResourceLimitCannotOverwriteNewReady` | A Active, latest Ready → inject old Failed then old ResourceLimited | Each rejected; Ready identity, Active identity and status unchanged |
| B10 | `M5RenderCoordinatorTest.LateWorkerStopReleasesRetiringSlotForReuse`; `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump` | Retiring + Active and Active + Rendering → attempt third entry | Two entries; reservation count unchanged on third request; admission only after barrier |
| B11 | `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump`; `AudioEngineM5Deferred.IncompatibleRequestWaitsForStopInsteadOfRestarting` | A Active, B pinned → submit again (equivalent / shorter range) → pump | Backpressured/Deferred, no eviction of A; incompatible retry waits for Stop |
| B12 | `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump`; `M5RenderCoordinatorTest.LateWorkerStopReleasesRetiringSlotForReuse` | Two entries held → submit and repeatedly pump → release worker | Zero additional captures or reservations until barrier; exactly one capture afterward |
| B13 | `AudioEngineM5Deferred.ProjectReplacementWinsBetweenReclamationAndDeferredCapture` | Deferred with old worker stopped → pause pump after reclaim → replace project → resume | No old capture/admission; Stale |
| B14 | `AudioEngineM5Deferred.CancellationClearsIntentWithoutStoppingCompatibleActive` | Deferred B replacement while A runs → cancel → old worker barrier → pump | No capture, status Cancelled, A still effective |
| B15 | `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/Close`; `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/Replace`; `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/Shutdown` | Deferred with B paused → close, replace, or publish Shutdown before worker resumes | Intent/Ready/Active absent; shutdown rejects new requests |
| B16 | `AudioEngineM5StoppedBoundary.InFlightCallbackPinsActiveBundleEvenWhenCloseReturns`; `M5RenderCoordinatorTest.G_ActivationRetiresOnlyAfterGenerationSpecificAcknowledgement`; `M5RenderCoordinatorTest.LateWorkerStopReleasesRetiringSlotForReuse` | A prepared and worker stopped → hold callback across stream close; separately hold each coordinator barrier | A and its cache survive until quiescence; neither barrier alone permits reuse |
| B17 | `AudioEngineM5Lifecycle.PreparationFailureAndResourceLimitPreserveM4`; `AudioEngineM5StoppedBoundary.BlockOutsidePreparedRangeUsesFullM4AndZeroEffectiveLatency` | No usable Active → fail/resource-limit preparation; separately render outside Active's range | Nonzero complete M4, and zero effective latency on unavailable M5 block |
| B18 | `AudioEngineM5Transition.EquivalentReadyPreservesPcmUntilNextStoppedStart`; `AudioEngineM5StoppedBoundary.ReadyPublicationDoesNotInterceptRunningM4` | Running active M5 and running M4 → publish B | No transport, playhead or effective latency change |
| B19 | `AudioEngineM5Transition.ContinuousEditsRenderOnlyLatestAndRestartM4Once`; `AudioEngineM5StoppedBoundary.ReadyInvalidatedBeforeStartCannotBecomeActive`; `AudioEngineM5StoppedBoundary.MissingStreamKeepsCompleteM4`; `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/Source`; `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/Settings` | Mutate settings/source and supersede renders; also invalidate Ready, omit a required stream, and mutate after deferral | Latest complete bundle alone activates; stale/incomplete work cannot attach |
| B20 | `AudioEngineM5Transition.GainWaitsForReaderAndResumesAtDrainedSample`; `AudioEngineM5Transition.CancellationPublishedDuringDrainPreventsRestart`; `AudioEngineM5Transition.PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture`; `AudioEngineM5Transition.StopDuringDeviceStartRollsBackProvisionalStream` | Hold reader or provisional device start → publish competing intent, or release reader normally | Drained coordinate, cancellation winner, recording priority and rollback as in A |
| B21 | `AudioEngineM5StoppedBoundary.CallbackDoesNotAllocateOrFreeCppObjects` | Active M5 → render two host callbacks with allocation instrumentation | Zero measured C++ allocations/frees |
| B22 | `ctest --show-only=json-v1` baseline/final name-set comparison (registration audit) | Snapshot before tests changed → compare after rebuilt discovery | All 733 baseline names retained |

Actual results from the final runs:

| ID | Actual result | Verdict |
|---|---|---|
| B01 | Held B with state Rendering and A's identity/generation and original stream still live | PASS |
| B02 | 96 finite samples, `maxAbs=0`, no extra close/open/start | PASS |
| B03 | A remained attached with B Ready; explicit stop detached A and subsequent start attached B | PASS |
| B04 | Failed status for B, A and effective latency preserved on the same output | PASS |
| B05 | One M5-induced restart at sample 10; direct M4 reference matched | PASS |
| B06 | Same restarted stream with one start and zero further closes or opens during the edits and publication | PASS |
| B07 | Both older in-flight and pending work were revoked; superseding the deferred intent captured only its last serial | PASS |
| B08 | Late Ready rejected; no Ready, Active or outcome overwrite | PASS |
| B09 | Late Failed and ResourceLimited both rejected; current Ready and Active unchanged | PASS |
| B10 | Count held at two under pressure; quota retained until the old worker acknowledgement | PASS |
| B11 | Temporary pressure returned Backpressured/Deferred; incompatible deferred capture waited for explicit Stop | PASS |
| B12 | Held requests and pumps left the capture count unchanged; stopped barrier allowed one latest capture, with no third reservation | PASS |
| B13 | Replacement won after reclamation; pump returned Stale and performed no obsolete capture | PASS |
| B14 | Cancelled intent remained absent after the worker stopped; original Active kept playing | PASS |
| B15 | All three terminal/project events cleared obsolete identity, Ready and Active; Shutdown rejected submission | PASS |
| B16 | Cache stayed alive across close with reader outstanding; each individual coordinator acknowledgement was insufficient when the other was outstanding | PASS |
| B17 | Failed/limited preparation left matching M4 output; unavailable M5 block reported zero effective latency | PASS |
| B18 | Ready publication retained stream, playhead and 47-sample effective latency during M5; running M4 was uninterrupted | PASS |
| B19 | Newest complete source/settings identity alone activated; invalidated and incomplete candidates did not | PASS |
| B20 | A restart, drain, recording, cancellation and transport-intent regressions passed | PASS |
| B21 | 0 allocations, 0 frees | PASS |
| B22 | 733 → 747; 14 added, 0 removed or renamed | PASS |

## RED → GREEN and numerical witnesses

- `AudioEngineM5Transition.EquivalentRefreshKeepsActiveDuringPreparation` was
  added and run before production changes. On exact base: `stream->started`
  was `false` and `preparing` (Active metadata) was absent, both expected true;
  CTest **1/1 failed** (0.05 s). On B, A is retained during the held preparation;
  this witness passes in the targeted and repeated runs.
- A focused pressure probe linked the coordinator from exact A, then B,
  against the unchanged dependencies. With Retiring A waiting only for its
  worker and Active B, A returned `ResourceLimited` at two entries (RED);
  B returned `Backpressured` at two entries (GREEN), with the same 200-byte
  test quota. `M5RenderCoordinatorTest.LateWorkerStopReleasesRetiringSlotForReuse`
  also asserts both barriers, pressure status and subsequent reuse. Probe output:
  `/tmp/opencode/t732b-pressure-red-green.log` (3.02 s including compilation).
- The stale completion and publication predicates already rejected obsolete
  results. B08/B09 use direct positive and negative evidence.
- **Equivalent refresh:** separately prepared, uninterrupted A reference and
  test A used identical nonzero PCM, config, rate and coordinates. Three 16-frame
  stereo blocks (96 finite samples) included the block before submit, the
  worker-held block and the block after Ready. Reference peak `0.302038`,
  `maxAbs=0` (limit `2e-6`), effective latency `47` samples. Zero extra
  close/open/start; the playhead advanced naturally from `10` to `58`.
- **Continuous edits:** direct M4 reference used the committed settings and
  sample `10`. 128 finite stereo samples, both peaks `0.264129`, `maxAbs=0`.
  One M5-induced close/open/start, zero subsequent M5-induced transitions, and
  latest Ready activated on the next explicit stopped start.
- **Historical M4 parity:** the same 48 kHz fixture was replayed using the
  archived historical engine at `b260ea120e5cdf8fee57831a167b62c1b6b933d4`
  and a newly linked B-engine witness. 245,760 finite interleaved samples,
  peak `0.909931123`, `maxAbs=0`, and equal SHA-256
  `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01`.

## Local verification

Existing `/tmp/opencode/m5-r1-build`, Release C++20,
`-Wall -Wextra -Wpedantic -Werror`; GCC 11.4.0 (Ubuntu), CMake/CTest 4.5.1,
clang-format 18.1.8. Build and CTest commands, excluding timing/output redirections:

```bash
b=/tmp/opencode/m5-r1-build
cmake --build "$b" -j2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
ctest --test-dir "$b" -j1 --timeout 25 --output-on-failure -R '^(AudioEngine|Active/AudioEngineM5ActiveInvalidation|Deferred/AudioEngineM5DeferredRevocation|M5SignalPathTest|M5RenderCoordinatorTest|M5RenderPreparationTest|SignalPath|LiveExportParity|StylePresetTransaction|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety|WavFile|WavImporter)|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir "$b" -j1 --timeout 25 --repeat until-fail:25 --output-on-failure -R '^AudioEngineM5(Transition|Deferred|Lifecycle)\.|^Deferred/AudioEngineM5DeferredRevocation\.|^AudioEngineM5StoppedBoundary\.(CommitSerializesWithACompetingSettingsEdit|InFlightCallbackPinsActiveBundleEvenWhenCloseReturns|CallbackDoesNotAllocateOrFreeCppObjects|ReadyPublicationDoesNotInterceptRunningM4)$|^M5RenderCoordinatorTest\.(OldReadyFailureAndResourceLimitCannotOverwriteNewReady|LateWorkerStopReleasesRetiringSlotForReuse)$'
ctest --test-dir "$b" -j1 --timeout 25 -V -R '^AudioEngineM5Transition\.(EquivalentReadyPreservesPcmUntilNextStoppedStart|ContinuousEditsRenderOnlyLatestAndRestartM4Once|GainRestartsWithCompleteM4AndLaterEditsKeepStream|GainWaitsForReaderAndResumesAtDrainedSample|PendingSeekWinsOverDrainedSampleAndIsNotReplayed)$'
ctest --test-dir "$b" --show-only=json-v1
paths=(core-dsp)
if [[ -d app/src/main/cpp ]]; then
  paths+=(app/src/main/cpp)
fi
find "${paths[@]}" -type f \( -name '*.h' -o -name '*.cpp' \) -print0 | xargs -0 -r clang-format --dry-run --Werror
git diff --check
```

- Final build **PASS**, 19.49 s wall; targeted CTest **258/258 PASS**,
  13.70 s CTest; repeats **55 × 25 = 1,375 PASS**, 30.87 s CTest; verbose
  numerical CTest **5/5 PASS**, 0.19 s CTest. Full CI format command **PASS**
  (0.98 s wall); `git diff --check` **PASS** (<0.01 s).
- Registration diff: baseline `/tmp/opencode/t732b-baseline.json`, final
  `/tmp/opencode/t732b-final-registrations.json`. All 14 new registrations are
  the four `AudioEngineM5Transition` B witnesses, four `AudioEngineM5Deferred`
  cases, five `Deferred/AudioEngineM5DeferredRevocation` variants, and
  `M5RenderCoordinatorTest.OldReadyFailureAndResourceLimitCannotOverwriteNewReady`.
- The historical parity rerun (1.45 s wall) linked
  `core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp` with the final
  `AudioEngine.cpp.o` from the test build, using the same command as
  `/tmp/opencode/t732a-historical-parity.log` with output
  `/tmp/opencode/t732b-live-candidate`. Commands:

```bash
c++ -std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror -DAUDIO_ENGINE_HOST_TEST -Iapp/src/main/cpp -Icore-dsp/tests/support -Icore-dsp/include core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp "$b/CMakeFiles/core_dsp_tests.dir/home/obuhow/projects/android-daw/app/src/main/cpp/AudioEngine.cpp.o" "$b/libcore_dsp.a" -pthread -o /tmp/opencode/t732b-live-candidate
/tmp/opencode/t732a-witness/live-historical /tmp/opencode/m5-d-witness/fixture.wav > /tmp/opencode/t732b-live-historical.pcm
/tmp/opencode/t732b-live-candidate /tmp/opencode/m5-d-witness/fixture.wav > /tmp/opencode/t732b-live-candidate.pcm
cmp /tmp/opencode/t732b-live-{historical,candidate}.pcm
sha256sum /tmp/opencode/t732b-live-{historical,candidate}.pcm
```

Baseline refresh RED filter and focused A/B pressure probe:

```bash
cmake --build "$b" -j2 --target core_dsp_tests
ctest --test-dir "$b" -j1 --timeout 25 --output-on-failure -R '^AudioEngineM5Transition\.EquivalentRefreshKeepsActiveDuringPreparation$'
git show 9e3b373:core-dsp/src/m5/M5RenderCoordinator.cpp > /tmp/opencode/t732b-coordinator-A.cpp
flags=(-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror -Icore-dsp/include)
c++ "${flags[@]}" /tmp/opencode/t732b-coordinator-pressure.cpp /tmp/opencode/t732b-coordinator-A.cpp "$b/libcore_dsp.a" -pthread -o /tmp/opencode/t732b-pressure-A
/tmp/opencode/t732b-pressure-A  # expected exit 1
c++ "${flags[@]}" /tmp/opencode/t732b-coordinator-pressure.cpp "$b/libcore_dsp.a" -pthread -o /tmp/opencode/t732b-pressure-B
/tmp/opencode/t732b-pressure-B  # expected exit 0
```

Logs: `/tmp/opencode/t732b-final-{build,targeted,repeat,numerical,format}.log`,
`/tmp/opencode/t732b-exact-ci-format.log`, `/tmp/opencode/t732b-red.log`, and
`/tmp/opencode/t732b-historical-parity.log`.

## RT audit and remaining gates

`AudioEngine::onAudioReady()` is byte-identical to checkpoint A (28,625 bytes;
SHA-256 `8f25e689265f179089520a2029a8ab66643442798c4a9fef8855b3c38ee89ad4`).
The callback does not touch the new intent, lock, status or provenance paths;
the engine adds no callback allocation, free, wait, I/O, JNI, logging, syscall,
shared ownership, or reclamation. There is one running graph with unchanged
DSP, SignalPath topology and persistent cache semantics.

`M5-RT-CALLBACK-SERIALIZATION-01` and `M5-TRANSPORT-PROVISIONAL-AUDIO-01`
remain open. Host fake Oboe establishes the exercised lifetime and transport
ordering only. It does not establish device callback serialization, audibility,
seamless continuity, or device RT acceptance. Checkpoint C starts from the
architect-accepted B candidate and its exact-SHA verification. Production
request/pump scheduling and cache-root/session wiring remain T7.3c; seek/PDC,
full Live/Export parity, exact-SHA CI and full regression, sanitizers and
Android builds, device verification, and measured T7.4 aggregate memory
compliance remain later gates.

## Final acceptance reconciliation (REV-B01–REV-B04)

| Review | Contract | Evidence |
|---|---|---|
| REV-B01 | Semantic render identity and live binding provenance are checked independently of the replacement's serial/generation. The attached graph configuration is invariant for the lifetime of its binding. | `AudioEngineM5Transition.EquivalentReadyPreservesPcmUntilNextStoppedStart` checks newer generation, unchanged Active generation, PCM, rate-dependent latency and stream; `AudioEngineM5Transition.GlueConfigurationChangeCannotKeepOldActive` changes latency-relevant DSP configuration with the same settings revision and proves the old stream and binding are detached. |
| REV-B02 | One inline, resource-free deferred intent. The caller's next pump admits at most once after slot release and, for an incompatible request, a stopped boundary. | `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump` checks repeated pumps do not capture and the latest captures once after acknowledgement; `AudioEngineM5Deferred.ProjectReplacementWinsBetweenReclamationAndDeferredCapture` proves revocation in the lock handoff window; `AudioEngineM5Deferred.PermanentBudgetRejectionEndsDeferralWithoutInterruptingActive` proves terminal `ResourceLimited` after one capture. |
| REV-B03 | Requested identity, preparation result, Ready, Active, last block and effective latency are independent. | Equivalent refresh witnesses, `AudioEngineM5Transition.FailedRefreshKeepsActiveAndItsLatency`, the deferred budget witness, `AudioEngineM5StoppedBoundary.ReadyPublicationDoesNotInterceptRunningM4`, and the late-result coordinator and engine tests in B08/B09. |
| REV-B04 | Latest valid intent owns stopped-start eligibility; stale and invalid ingress do not regain it. | `AudioEngineM5Deferred.SupersededReadyCannotActivateBeforeDeferredReplacementCompletes`, updated backpressure witness, and existing cancel, replacement and shutdown witnesses. |

### Exact compatibility and mutation audit

`submitM5Preparation` assigns a native monotonic serial and checks ingress via
`validM5CaptureLocked` / `matchesM5ContextLocked`: open, coherent context with
no resource update in progress; `m5EngineEpoch_`; exact `projectId` and numeric
project key; session generation; source and settings revisions. It also checks
valid range, max project sample, native preparation rate, nonzero required
identity fields, Vocal slot bounds, legal nonempty stream mask and path bounds.
The check is repeated at capture (the exact project ID was validated on ingress;
`publishM5ProjectContext` cannot change it without advancing the session).

`compatibleM5RefreshLocked` requires `activeBundle()`,
`activeConfiguration()` and `m5ActivePreparation_`. It substitutes **only**
the Active request serial into a copy of the incoming `M5RenderIdentity`,
then compares the complete identity: project key, source/settings revisions,
rate, start/end sample, `sourcePcm`, `clipGeometry`, `roles`, `leadVocal`,
`modulation`, `harmonic`, `microTuner`, `reverb`, `tail`, `algorithm` and
`cacheFormat`. The binding must identify the same Active bundle and **its**
generation, have the same `vocalTrack`, and still match the current exact
project/epoch/session/revision context. The incoming mask must exactly equal
both `active->requiredStreams` and `active->completedStreams`. The configured
sample rate and current `referenceOutputRate_` must equal the render rate.
Request serial and preparation generation of B may therefore differ from A's.
Dependency identities are compared as supplied; this does not recompute
external dependency tokens from DSP parameters.

There is no separate DSP-config equality check or latency fingerprint. A
request carries render identity and a stream mask; it carries no replacement
DSP config. `selectM5Locked` binds the sanitized `m5RequestedConfig_` through
the stopped-start path only after validating the current bundle/generation,
algorithm/format, required and available typed streams, rates, usable range
and initial window. Actual DSP acceptance comes from `configureM5` and
`m5Applied()`. The binding records `signalPath_.m5LatencySamples()` in
`m5DeclaredLatency_`. `setM5Configuration`, the only running control setter
of `m5RequestedConfig_` apart from shutdown, stops/detaches Active before
installing any accepted config (even when revision counters do not move),
and revokes deferred work. It may retain a published candidate for fresh
validation against the new config at the next start. Shutdown detaches before
clearing config. Output replacement closes/drains and detaches before opening
another stream (`prepareTransportOutputLocked`, `playReferenceTone` when
opening output). Compatible submission and Ready publication call neither
DSP configure nor detach. An out-of-range/unavailable block can still use M4
with zero effective M5 latency.

Revision-protected mutations all serialize on the stream/control path and
invalidate the latest work when they affect its provenance:

- Source: clip install/replace (`addPreparedClipLocked`, including recording
  installation), clip clear/remove (`clearTrackClipsLocked` / `removeTrackClip`),
  geometry (`updateTrackClip`), retire and revive (`retireTrack` and
  `setTrackMixParams`), and role (`setTrackRole`).
- Settings: changed track gain/pan/mute/solo (`setTrackMixParams`), EQ
  (`setTrackEqParams`), track sends and master reverb (`setTrackReverbSend`,
  `setMasterReverbParams`), style transaction/intensity/bypass
  (`applyStylePreset`, `setStyleIntensity`, `setStyleBypass`), and tempo/meter
  (`setBpm`, `setTimeSignature`). The bump helpers invalidate current and
  deferred work; the relevant Active paths detach first, with allowlisted edits
  using A's M4 restart.
- Context: `beginM5ResourceUpdate`, `finishM5ResourceUpdate`,
  `publishM5ProjectContext`, `closeM5ProjectContext`, and shutdown revoke
  preparation; replacement publication advances the session and both revisions.
  The engine epoch is assigned on construction. Downstream master output
  gain/limiter controls do not replace the attached M5 graph/config.

### Deferred accounting, progress and ordering

`AudioEngine::m5DeferredPreparation_` owns one
`std::optional<M5PreparationIntent>` under `controlMutex_`. The intent holds
`identity`, `sessionGeneration`, `engineEpoch`, `requiredStreams`, `vocalTrack`,
`budget` (worker temporary, resident PCM, resident timelines, aggregate and
disk limits), and `cacheRoot` (`std::array<char, 4096>`). No string, owning
path object, shared pointer, PCM pin or reservation is stored in the intent.
The path is at most 4095 native bytes plus NUL. The static assertion limits
`sizeof(M5PreparationIntent)` to 4608 bytes. GCC 11.4/libstdc++ x86-64 reports
4304 bytes for the value and 4312 for its optional owner, including padding
and the discriminator. These are inline sizes, not allocator or RSS bounds.
Supersession assignment copies scalar/inline fields without heap allocation;
submit and retry can each hold a temporary value copy, serialized by
`m5OperationMutex_`. The caller's by-value filesystem path can allocate
before entry, even for a rejected input. Reclamation can free the predecessor;
building a path/callback and provenance, snapshot descriptors and role
adapters can allocate once admission is attempted. Deferred storage retains
zero dynamic bytes. The engine admits two entries and holds at most two
captured source generations for the native preparation path; a provisional
snapshot can be made only after detecting a replaceable entry with no worker
pin. Role adapters share one snapshot per capture, and source backing bytes
are counted once per snapshot as before.

`advanceM5Preparation` consumes available completion/stopped events, releases
cancelled entries after their matching barrier, and destroys the reclamation
batch outside `controlMutex_`. It checks capacity again under the stream and
control locks, including the compatible-Active or detached condition. It
revalidates the intent under those locks before pinning PCM. No capture on a
failed capacity check, no busy loop, no internal timer, and no repeated
attempt after terminal capture or budget failure. A compatible legal intent
does not need a second caller submission after the worker acknowledgement.
Permanent worker/preflight or coordinator reservation rejection is terminal
`ResourceLimited`; capture validation failures (including rejection by the
existing per-snapshot source-pin check) end deferral as `Failed`. Caller
scheduling of the native pump and, when needed, Stop are the progress
conditions.

| Sequence | Deterministic evidence |
|---|---|
| A: Active A + Ready B, C, Stop, acknowledgement, Start | The host-only after-delivery gate in `SupersededReadyCannotActivateBeforeDeferredReplacementCompletes` publishes B before its worker acknowledgement. C returns `Backpressured`, immediately removing B's Ready eligibility. After Stop, acknowledgement and the pump, Start with C held in `Rendering` produces complete M4. Publishing C leaves M4 running; only a later stopped start activates C. A Ready B whose worker has already acknowledged can be reclaimed synchronously, so pressure/deferral is conditional on the barrier. |
| B: in-flight B, deferred C, newer D, B stops | `BackpressureRetainsOnlyLatestMetadataUntilPump` verifies D's serial exceeds C's, no earlier capture through repeated pumps, B's snapshot is released, and the only subsequent capture/Ready is D. B08/B09 separately inject late Ready, Failed and ResourceLimited and verify they do not overwrite Ready or Active. |
| C: invalid D while a valid intent is deferred | In the same witness, a stale source revision, a 4096-byte path and an embedded NUL each return `Invalid` before supersession; the pending identity and capture count remain unchanged. Ingress-valid requests may still fail later capture (e.g. missing role PCM) or worker validation. |
| D: cancellation, project replacement, shutdown | `CancellationClearsIntentWithoutStoppingCompatibleActive`, `ProjectReplacementWinsBetweenReclamationAndDeferredCapture`, and `Deferred/AudioEngineM5DeferredRevocation.ObsoleteIntentIsNeverCaptured/{Replace,Shutdown}` assert identity cleared and no recapture after the barrier. Replacement also wins after reclamation, before the retry obtains the stream lock. |

### Independent status matrix

`m5PreparationStatusLocked` computes `state`, `requestedIdentity` and `ready`
from current preparation/deferral, and `active` from the attached coordinator
bundle. `blockResult` is the last Active M5 block result if one exists; it is
absent for ordinary M4. Effective latency is the bound declared latency only
for a last `Ready` block with live output, and zero otherwise. Transport is
observed separately; no row infers transport solely from `state`.

| Scenario | Requested identity | State | Ready | Active | Block result | Effective latency | Transport |
|---|---|---|---|---|---|---|---|
| A, preparing compatible B | B | Rendering | — | A | Last A result, Ready on in-range witness | A's (47 in witness) | Same running stream |
| A, Ready B | B | Ready | B | A | Unchanged | Unchanged | Same running stream |
| A, deferred C | C | Deferred | — | A | Unchanged | Unchanged | Same running stream |
| A, failed B | B | Failed | — | A | Unchanged | Unchanged | Same running stream |
| A, limited B | B | ResourceLimited | — | A | Unchanged | Unchanged | Same running stream |
| M4, deferred C | C | Deferred | — | — | Absent; M4 | 0 | Running M4 |
| M4, C ready | C | Ready | C | — | Absent; M4 | 0 | Same running M4 |
| Latest C selected at stopped start | C | Active | — | C | Absent until first block, then C's result | 0 until first Ready block, then C's declared latency | Newly started output |
| Cancellation | None for deferred; latest admitted identity retained for its Cancelled outcome while context is fresh | Cancelled | — | A if cancelling its replacement; absent if cancelling A itself | A's unchanged or absent | A's prior effective latency or 0 | Replacement cancellation preserves output; cancelling A itself stops it |
| Project invalidation / shutdown with work present | — | Stale / Shutdown | — | — | Absent | 0 | Attached M5 is stopped; existing M4 is unaffected by preparation revocation |

### Final lock, lifetime and RT review

Operation order remains `m5OperationMutex_ → streamOperationMutex_ →
controlMutex_`. The pump's initial control-only scope ends before it takes
the stream lock. Worker and transport-intent mutexes remain leaves, and
worker code takes no engine mutex. The publication lock protects validation,
bounded source descriptor/pin capture and event/ownership changes; it does
not cover offline rendering, cache I/O, blocking output close/drain or worker
join. `selectM5Locked` drops control before initial-window I/O and graph
configuration; `shutdownM5Preparation` joins outside both control and stream
locks. Worker acknowledgement drops the worker/source borrow, not the
stream's callback borrow. The existing in-flight callback and coordinator
barrier witnesses verify both lifetime orders. The extra delivery gate is
compiled only for the host test; no callback operation, graph instance or
DSP topology changes were added in reconciliation.

### Reconciliation verification

Production behavior is the preliminary B candidate. Reconciliation adds a
host-only worker delivery gate, three focused registrations (the Glue-change,
superseded-Ready and permanent-budget witnesses above), and stronger
assertions in existing refresh and deferred witnesses.

- Existing evidence retained: B01–B22, 258 targeted passes, 55 × 25
  synchronization/lifecycle passes, and historical M4 parity over 245,760
  finite samples (byte-identical).
- Fresh strict Release incremental build passed; affected CTest **28/28**
  passed; eight new or strengthened lifecycle witnesses passed **25 times
  each (200 passes)**. Both numerical reruns passed: 96 refresh samples and
  128 continuous-edit samples, each `maxAbs=0`. Exact CI format and
  `git diff --check` passed. The callback byte comparison still matches A
  (28,625 bytes, hash above).
- Final registrations: **750**, preserving all 747 preliminary names and all
  733 baseline names. The three additions are the exact test names listed
  under REV-B01, REV-B02 and REV-B04. Discovery compared
  `/tmp/opencode/t732b-rev-registrations.json` against the two earlier name sets.

GCC 11.4.0, CMake/CTest 4.5.1, clang-format 18.1.8. The existing build cache
uses `Release`, C++20 and `-Wall -Wextra -Wpedantic -Werror`. Commands (log
redirections omitted):

```bash
clang-format -i app/src/main/cpp/AudioEngine.cpp core-dsp/tests/AudioEngineRecordingTest.cpp
b=/tmp/opencode/m5-r1-build
cmake --build "$b" -j2 --target core_dsp_tests
ctest --test-dir "$b" -j1 --timeout 25 --output-on-failure -R '^AudioEngineM5(Deferred|Transition)\.'
ctest --test-dir "$b" -j1 --timeout 25 --repeat until-fail:25 --output-on-failure -R '^AudioEngineM5Deferred\.(SupersededReadyCannotActivateBeforeDeferredReplacementCompletes|PermanentBudgetRejectionEndsDeferralWithoutInterruptingActive|BackpressureRetainsOnlyLatestMetadataUntilPump|IncompatibleRequestWaitsForStopInsteadOfRestarting)$|^AudioEngineM5Transition\.(GlueConfigurationChangeCannotKeepOldActive|EquivalentRefreshKeepsActiveDuringPreparation|EquivalentReadyPreservesPcmUntilNextStoppedStart|FailedRefreshKeepsActiveAndItsLatency)$'
ctest --test-dir "$b" -j1 --timeout 25 -V -R '^AudioEngineM5Transition\.(EquivalentReadyPreservesPcmUntilNextStoppedStart|ContinuousEditsRenderOnlyLatestAndRestartM4Once)$'
ctest --test-dir "$b" --show-only=json-v1
paths=(core-dsp)
if [[ -d app/src/main/cpp ]]; then
  paths+=(app/src/main/cpp)
fi
time (find "${paths[@]}" -type f \( -name '*.h' -o -name '*.cpp' \) -print0 | xargs -0 -r clang-format --dry-run --Werror)
git diff --check
printf '#include "AudioEngine.h"\n' | c++ -std=c++20 -DAUDIO_ENGINE_HOST_TEST -Iapp/src/main/cpp -Icore-dsp/tests/support -Icore-dsp/include -x c++ -fsyntax-only -fdump-lang-class=/tmp/opencode/t732b-rev-layout.txt -
```

Reconciliation logs: `/tmp/opencode/t732b-rev-{build,affected,repeat,numerical}.log`.
The open risks, production pump scheduling, exact-SHA CI and device gates
above remain. Measured memory compliance remains T7.4.
