# M5-T7.3b.1-C — AudioEngine worker lifecycle

- Status: Checkpoint C host acceptance reconciled under the architect's
  provisional decision. T7.3b.1 remains open.
- Branch: `feat/m5-spec021-signal-path-integration`
- Exact base: `57d15f03a44723b2558502f4ab5e3d72c0030be5`
- A, B, C0a and C0b are the four consecutive local commits at entry. The working
  tree was clean; the local remote-tracking tip was `5e2cde0f90fbfcc01dee78d0aafde5843de0166d`.

## Native lifecycle API

The C0b project context and capture signatures are unchanged. The non-RT
entry points are members of `AudioEngine`:

```cpp
struct M5PreparationStatus {
    dsp::m5::M5RenderCoordinator::State state = dsp::m5::M5RenderCoordinator::State::Disabled;
    std::optional<dsp::m5::M5RenderCoordinator::PublishedBundle> ready;
};
[[nodiscard]] std::optional<dsp::m5::M5RenderWorkRequest> captureM5PreparationRequest(
    const dsp::m5::M5RenderIdentity &identity, std::string_view projectId,
    std::uint64_t sessionGeneration, std::uint64_t engineEpoch, std::uint64_t generation,
    std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
    dsp::m5::M5RenderBudget budget = {});
dsp::m5::M5RenderCoordinator::RequestResult submitM5Preparation(
    dsp::m5::M5RenderIdentity identity, std::string_view projectId,
    std::uint64_t sessionGeneration, std::uint64_t engineEpoch, std::uint32_t requiredStreams,
    std::optional<std::size_t> vocalTrack, std::filesystem::path cacheRoot,
    dsp::m5::M5RenderBudget budget = {});
bool cancelM5Preparation();
void shutdownM5Preparation();
M5PreparationStatus advanceM5Preparation();
[[nodiscard]] M5PreparationStatus m5PreparationStatus() const;
// Host-only. Waiting for the worker is independent of pumping the barrier.
bool waitForM5WorkerStoppedForTest(const dsp::m5::M5RenderIdentity &identity,
                                 std::uint64_t generation);
```

The infrastructure additions are:

```cpp
// M5RenderWorker
void takeEvents(Events &empty) noexcept;
// M5RenderCoordinator
std::size_t advance(Reclamation &empty) noexcept;
bool invalidateRequested() noexcept;
void stopWorker() noexcept;
bool waitForWorkerStoppedForTest(const M5RenderIdentity &identity, std::uint64_t generation);
// M5RenderPreparation
static M5RenderBudget reservation(const Config &, const M5RenderWorkRequest &) noexcept;
```

`submitM5Preparation` assigns `identity.request` from a process-wide monotonic
counter (the caller's value is ignored). An attempted number is not reused, even
if the request is rejected. The coordinator assigns the distinct render
generation on admission. Studio still owns session generation. The same C0b
capture implementation, used under `controlMutex_`, validates the immutable
engine epoch, exact project ID, key, session generation, revisions, range, rate,
streams and explicit Vocal slot. Multiple contributing Vocal tracks remain
unsupported. Capture allocates metadata and shares immutable backing buffers.
The worker item and the PCM matcher carry engine epoch and the same immutable
exact ID/session value; the rest of the compatibility data remains in the
existing render identity and request fields. Runtime provenance is not added to
persistent cache keys. The engine's current-request record has no PCM owners.

Invalid capture returns coordinator `RequestResult::Invalid` (InvalidRequest)
without replacing a valid current request. Validated replacement revokes the
old request, drains existing events and releases deferred resources before
admitting the new candidate. It revalidates provenance under `controlMutex_`
after reclamation; even a begin/finish gate that restores the same context
revokes that candidate. Admission rejection and worker-side quota failure both
report `ResourceLimited`. A failed or incomplete preparation reports `Failed`;
explicit cancellation of admitted work reports `Cancelled` and synchronously
revokes publication eligibility. Mutation clears current provenance and reports
`Stale`; `Disabled` is the initial state. A stale worker event cannot change the
current status. Shutdown reports `Shutdown` and rejects further submissions.
Status copies carry metadata only; use `advanceM5Preparation`
to consume events, then `m5PreparationStatus` for a side-effect-free read.

## Ownership, publication and shutdown

- `AudioEngine` constructs `controlMutex_`, its immutable epoch, project state
  and operation mutex before the last member, `m5Coordinator_`. The coordinator
  has capacity two and lazily constructs its sole worker on first admitted
  preparation. The render callback owns its preparation configuration by
  value. Its sink writes to the worker's own bounded queue; neither callback
  captures an `AudioEngine`. There is no new polling thread or edit-triggered
  preparation.
- Lock order is `m5OperationMutex_` → `controlMutex_` → worker mutex, with outer
  locks optional. Project/mix mutations and explicit cancellation use the
  existing engine control lock and can cancel pending or running work.
  The worker never takes either engine mutex. The host test wait takes the
  operation mutex, releases the worker mutex while waiting on its condition,
  and does not take `controlMutex_`. No production path waits for the M5 worker
  under `controlMutex_`.
- `beginM5ResourceUpdate`, successful context publication, a matched
  `finishM5ResourceUpdate`, context close, source/settings revision changes,
  replacement and destruction all call the same invalidation routine under
  `controlMutex_`. Source/settings producer coverage follows the existing C0b
  matrix; ordinary Save, unchanged setters and unrelated controls stay outside
  that matrix.
  Source revision producers are clip publication/clear/update/removal, track
  retirement and role changes, and mute/solo changes. Settings revision
  producers are gain/pan, EQ, track sends, master reverb, style preset/intensity/
  bypass, BPM and time signature. The existing revision conditions determine
  whether each setter invalidates.
- The linearization point is the coordinator's transition to `Ready` in
  `advanceM5Preparation`, under `controlMutex_` from the engine provenance check
  through the final stream acceptance. In that same critical section the
  coordinator requires the currently requested identity and exact render
  generation and checks typed resources, generation, stream mask, compatibility
  and complete resident windows. Mutations and replacement exclude the old
  coordinator entry from acceptance under the same lock; a status snapshot
  cannot expose its old Ready metadata afterward. Nothing is attached to
  `SignalPath`; Ready remains inactive and M4 continues to render.
- `M5RenderWorker::takeEvents(Events &empty) noexcept` takes a bounded atomic
  snapshot of queued completions and stop barriers; a consumed barrier cannot
  precede its own completions. `M5RenderCoordinator::invalidateRequested()
  noexcept` excludes the entry and requests cooperative cancellation without
  destroying its bundle. `std::size_t M5RenderCoordinator::advance(Reclamation
  &empty) noexcept` preserves rejected completions and retired bundles in that
  batch. The batch is destroyed after releasing `controlMutex_` because
  destruction can close stores and remove their cache directory. Submit/pump
  continue holding the operation mutex during reclamation so new admissions do
  not spend the reclaimed reservation until the resources are gone.
- `shutdownM5Preparation()` is terminal and idempotent. It serializes against
  submit and pump, revokes current eligibility and publishes `Shutdown` under
  `controlMutex_`, then releases that lock before stopping and joining the
  worker. It drains the final completion and stop events after the join. A
  caller entering submit during shutdown cannot admit work. The destructor
  calls the same shutdown path before closing the context and stopping engine
  streams; the coordinator is also the first member destroyed. Cancellation
  alone is not a stop acknowledgement. Callers must keep the engine alive
  during a native control call.

## Bounds and measured evidence

| Owner or stage | Maximum for this AudioEngine pipeline | Release |
| --- | --- | --- |
| Worker execution | 1 active request | The worker drops the work item before enqueuing its generation-specific stop event. |
| Worker pending slot | 1 pending request | Start moves it to active; cancellation or stop drops the pending copy and emits its stop event. |
| Superseded requests awaiting coordinator acknowledgement | 1 can still be executing. Up to 2 entries can briefly await acknowledgement during replacement (the retiring active item and the just-cancelled pending item); at most 1 remains after a replacement is admitted. | The pump consumes the exact stop event and drops those pins and reservations. The pending cancellation emits its stop event synchronously, before the replacement drain and admission. |
| Completed but unconsumed results | Up to 8 stream/terminal completion records from 2 admitted generations, across delivery, queue and local drain. Each generation emits at most 4 successful stream records or 1 terminal record. Worker infrastructure separately caps the completion queue and stop-event storage at 32 records each. | The pump moves accepted streams into their bundle. Rejected records and detached bundles leave the pump in the reclamation batch and are destroyed outside `controlMutex_`, before another admission. |
| Coordinator Ready resources | At most 1 current Ready bundle, with up to 4 stream resources. At most 2 admitted bundle/resource sets coexist, including a partial or obsolete set awaiting reclamation. | Input pins are dropped at stop acknowledgement, even for Ready. Derived resources remain until cancellation, supersession, invalidation or shutdown is drained. `M5PreparationStatus` holds no resource ownership. |
| Distinct source-pinning generations | **3 total**, including at most 2 admitted plus 1 transient capture before replacement cleanup/admission | The provisional request drops its pins on rejection or transfers shared ownership on admission. Worker and coordinator share the same pins for each admitted generation; completion records do not pin source PCM. |

The engine pipeline admits at most two generations. The worker's one active
and one pending item share those snapshots with coordinator entries. A
superseded active generation remains charged until the exact stop barrier is
consumed; replacing a pending item drops the worker's copy synchronously and
the replacement submission drains its stop barrier. Only one new capture is
staged at a time, so at most **three distinct source-pinning generations** can
temporarily coexist (two admitted plus one provisional). The Ready, cancelled
or failed generation can still hold its pins between worker stop and the
non-RT pump. Ready releases its input pins on acknowledgement and retains only
derived resources. Rejected admissions drop their provisional pins on return.
The completion queue and reclamation batch do not create additional snapshot
generations. Shutdown releases everything after the worker join. Independent
callers retaining the standalone capture API's results own those pins
separately.

Analytical resource accounting: reservations reuse preparation's preflight
estimate (workspace, resident pages and timeline/index metadata, and serialized
stores including headers). The coordinator sums overlapping admitted estimates
against the existing 128 MiB workspace, 64 MiB derived resident PCM, 32 MiB
timeline/index, 224 MiB aggregate and 1 GiB disk limits; the worker also applies
the caller's smaller limits. The 224 MiB target excludes source PCM pinning.
Each capture is capped at 64 MiB of logical, deduplicated source PCM (or the
smaller requested resident-PCM limit) by the existing C0a/C0b capture path. The
pessimistic separate upper bound is therefore 192 MiB logical PCM if all three
generations pin disjoint allocations. Shared buffers take less, but a buffer
removed from the timeline can remain live solely because of a snapshot.
Allocator rounding, metadata and existing M4 ownership are not measured by
these reservation totals. The controlled cache root is supplied per native
request; a production application-global disk-root/quota policy remains future
work.

The host tests check weak snapshot and backing-PCM ownership, cache-directory
reclamation and nonzero M4 PCM before/after preparation, Ready, failure and
ResourceLimited. They are lifetime and PCM-value witnesses, not byte-peak or RSS
measurements. The repeated-supersession case observes two retained generations
after each admission and a transient third during capture. The single worker
delivers in FIFO order: tests hold a finalized
old result before enqueue and release it after replacement admission. The
drain rejects that old result before accepting the newer Ready/Failed events;
it also rejects an old result arriving after a newer admission has already
reported ResourceLimited.

## Acceptance reconciliation

Unqualified lifecycle test names below are exact members of the
`AudioEngineM5Lifecycle` CTest suite.

| Criterion | Result | Evidence |
| --- | --- | --- |
| C-01 Explicit ownership | PASS | `AudioEngine.h`: last by-value member `m5Coordinator_`; `M5RenderCoordinator::beginRendering` creates its `unique_ptr<M5RenderWorker>`, and its destructor resets the worker before entries. `submitM5Preparation` captures configuration by value; the completion sink belongs to `M5RenderWorker::run`. |
| C-02 Safe shutdown | PASS | `ShutdownWaitsForActiveAndDropsPendingSnapshots`, `ShutdownCancelsCurrentActiveAndJoins`, `ExplicitShutdownRejectsRequestsAndKeepsM4Running`; `shutdownM5Preparation` revokes and blocks admission before joining outside the control lock. |
| C-03 Valid submission | PASS | `ReadyLeavesLiveM4Unchanged` checks acceptance, Rendering, and exact Ready identity/generation; `ReadyWaitsForEveryRequiredStream` withholds Modulation and checks partial then complete status. |
| C-04 Context mutation | PASS | `SourceSettingsReplacementAndCloseCancelPendingPreparation`, `ResourceUpdateGateRevokesCurrentEvenWhenContextIsRestored`, `CloseRevokesReadyAndReclaimsDerivedFiles`; `beginM5ResourceUpdate`, matched `finishM5ResourceUpdate`, successful `publishM5ProjectContext`, `closeM5ProjectContext` and both revision helpers invoke `invalidateM5PreparationLocked`. |
| C-05 Cancellation and supersession | PASS | `ExplicitCancellationRetainsActiveSnapshotUntilAcknowledged`, `ExplicitCancellationRemovesPendingWithoutStartingIt`, `ReplacementsBoundPendingAndActiveSnapshotRetention`. |
| C-06 Atomic Ready publication | PASS | `PublicationFirstThenMutationInvalidatesReady`, `MutationFirstRejectsQueuedReadyAtPublicationBoundary`, `LateReadyCannotReplaceNewReadyOrFailure`, `LateReadyCannotReplaceAdmissionResourceLimited`; `advanceM5Preparation` holds `controlMutex_` across provenance validation and `acceptWorkerCompletion`, which only accepts the requested Rendering entry and matching render generation. |
| C-07 Foreign engine epoch | PASS | `InvalidAndForeignProvenanceCannotAdmit` submits the epoch of another live engine and checks rejection before capture; `AudioEngineRecording.M5CaptureRejectsProvenanceFromClosedEngineAfterReopen` checks ABA with a recreated engine. |
| C-08 Bounded retention | PASS | `ReplacementsBoundPendingAndActiveSnapshotRetention` checks two pins after each admission and three at the transient peak; `SourceMutationCancelsInFlightWorkBeforePump` tracks the backing PCM through stop and drain; `CloseRevokesReadyAndReclaimsDerivedFiles` checks derived cache removal. |
| C-09 Failure and limits | PASS | `PreparationFailureAndResourceLimitPreserveM4` checks a file used as cache root and a tight workspace budget; `LateReadyCannotReplaceAdmissionResourceLimited` checks over-quota admission and stale result cleanup. |
| C-10 No new RT work | PASS | `AudioEngine::onAudioReady` and both `SignalPath` source/header are unchanged. The new M5 worker, locking and reclamation call sites are confined to the native control and worker paths. |
| C-11 Deterministic concurrency | PASS | Both publication witnesses above use fixture semaphores at the lock boundary and `waitForM5WorkerStoppedForTest` before pumping. `SourceMutationCancelsInFlightWorkBeforePump` is the RED → GREEN witness. |
| C-12 Ready stays inactive | PASS | `ReadyLeavesLiveM4Unchanged` checks exact `State::Ready` and unchanged PCM. There is no call from the lifecycle to coordinator activation or `SignalPath::configureM5`. |
| C-13 M4 playback | PASS | `ReadyLeavesLiveM4Unchanged`, `PreparationFailureAndResourceLimitPreserveM4`, `ExplicitShutdownRejectsRequestsAndKeepsM4Running` compare nonzero fake-Oboe M4 PCM and assert live transport. Independent baseline parity remains a final integration gate. |

The no-join/no-blocking-wait and no-file-I/O guarantees above apply to the M5
publication path. The pre-existing recording-worker join in
`AudioEngine::stopRecordingLocked` is separate. The M5 commit performs only
resident-page and metadata validation (`M5RenderBundle::acceptRetainingRejected`),
bounded queue transfer and state changes. Rendering and cache I/O are worker
work; cache destruction is deferred out of the publication lock.

### Original 19 required scenarios

| # | Scenario | Result | Witness and assertion |
| --- | --- | --- | --- |
| 1 | Valid request reaches current Ready | PASS | `ReadyLeavesLiveM4Unchanged`: captured identity/generation equals published Ready; `ReadyWaitsForEveryRequiredStream`: no Ready with one stream held. |
| 2 | Invalid request cannot become Ready | PASS | `InvalidAndForeignProvenanceCannotAdmit`: invalid submissions create no capture or Ready; `InvalidReplacementLeavesReadyCurrent`: bad revision leaves old Ready current. |
| 3 | Ready inactive and M4 usable | PASS | `ReadyLeavesLiveM4Unchanged`: Ready state and matching nonzero PCM on active M4 transport; source evidence in C-12. |
| 4 | Source mutation invalidates pending | PASS | `SourceSettingsReplacementAndCloseCancelPendingPreparation`, case 0: `updateTrackClip`, stop of still-pending generation, Stale and expired pin. |
| 5 | Settings mutation invalidates pending | PASS | Same test, case 1: `setTrackMixParams`, Stale and expired pin. |
| 6 | Project replacement invalidates pending | PASS | Same test, case 2: successful `commitM5Project` to B with newer session generation, Stale and expired pin. |
| 7 | Project close invalidates pending | PASS | Same test, case 3: `closeM5ProjectContext`, Stale and expired pin. |
| 8 | Foreign engine epoch rejected | PASS | `InvalidAndForeignProvenanceCannotAdmit`: other engine epoch returns `Invalid`, no capture. |
| 9 | New request supersedes old | PASS | `ReplacementsBoundPendingAndActiveSnapshotRetention`: increasing identity/generation, cooperative cancellation and latest-only Ready. |
| 10 | Late old completion cannot overwrite newer Ready | PASS | `LateReadyCannotReplaceNewReadyOrFailure`, Ready branch: old finalized result arrives after replacement admission; FIFO drain publishes the replacement and the next pump preserves it. |
| 11 | Late old completion cannot overwrite ResourceLimited or failure | PASS | `LateReadyCannotReplaceNewReadyOrFailure`, Failed branch; `LateReadyCannotReplaceAdmissionResourceLimited`: old completion arrives after the new quota rejection is already observable and cannot change it. |
| 12 | Cancellation releases snapshot after acknowledgement | PASS | `ExplicitCancellationRetainsActiveSnapshotUntilAcknowledged`: pin live after cancellation and pre-stop pump, expired after consuming stop. `SourceMutationCancelsInFlightWorkBeforePump` also checks backing PCM remains pinned after worker stop until the coordinator consumes it. |
| 13 | Replaced pending snapshot released | PASS | `ReplacementsBoundPendingAndActiveSnapshotRetention`: first active item stays gated and the newest pending pin stays live; exactly two pins remain after each replacement, excluding prior pending pins. |
| 14 | No accumulation under repeated requests | PASS | Same test: 12 replacements, observed peak 3 at capture; zero input pins after final Ready/stop drain. |
| 15 | Preparation failure preserves M4 | PASS | `PreparationFailureAndResourceLimitPreserveM4`: invalid cache root yields Failed; PCM equals baseline. |
| 16 | ResourceLimited preserves M4 | PASS | Same test: tight worker budget yields ResourceLimited; PCM equals baseline. |
| 17 | Shutdown with pending work | PASS | `ShutdownWaitsForActiveAndDropsPendingSnapshots`: destructor waits for first render, pending never starts, both snapshots and PCM released. |
| 18 | Shutdown with active work | PASS | `ShutdownCancelsCurrentActiveAndJoins`: revokes first, leaves pin live while gated, releases after join; `ExplicitShutdownRejectsRequestsAndKeepsM4Running` verifies terminal status and refusal. |
| 19 | A/B/C0a/C0b native regressions | PASS | Named passing witnesses: `M5RenderCoordinatorTest.H_WorkerHasOnePendingSlotAndCooperativeStopBarrier`, `AudioEngineRecording.M5PreparationRejectsMixedSnapshotAndPublishesValidRequest`, `AudioEngineRecording.PublishedPcmIsolatedFromRetainedWritableAlias`, `AudioEngineRecording.M5CaptureRejectsProvenanceFromClosedEngineAfterReopen`; see the recorded 154 baseline native results. |

## Verification

| Check | Candidate result |
| --- | --- |
| Incremental host Release (`-Werror`, `--parallel 2`) | Pass; non-test `AudioEngine.cpp` syntax check also passed with host Oboe headers. |
| Targeted CTest (`-j1`) | 173/173 passed: 154 A/B/C0a/C0b regression checks and 19 lifecycle tests. |
| Synchronization repeats (`-j1`) | All 19 lifecycle tests and the existing worker stop-barrier test passed 100 runs each, including both publication orderings. |
| CTest registrations | 663 → 682; 19 added, zero removed or renamed. |
| Changed-line format and `git diff --check` | Pass. The historical handoff below is preserved byte-for-byte. |

Verification here is host-only. ASan/UBSan, TSan, Android runtime and HIL are
**NOT VERIFIED** for Checkpoint C. Accepted Kotlin/JNI evidence on C0b is
historical. The final native logs are `/tmp/opencode/m5-c-build-final.log`,
`/tmp/opencode/m5-c-targeted-final.log`, and `/tmp/opencode/m5-c-repeat-final.log`;
the before/final registration lists are `/tmp/opencode/m5-c-before.ctest` and
`/tmp/opencode/m5-c-final.ctest`. During reconciliation no C++ sources or test
sources changed, and the synchronization run was not repeated.

RED: `AudioEngineM5Lifecycle.SourceMutationCancelsInFlightWorkBeforePump`
failed with `cancellation->load()` false before the revision producers were
connected (CTest exit 8). The test uses a held real worker callback and checks
after the source edit, before releasing the worker or pumping completions.

```bash
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 15 --output-on-failure -R '^AudioEngineM5Lifecycle\.SourceMutationCancelsInFlightWorkBeforePump$'
```

The publication-boundary witnesses pause the pump immediately before taking
`controlMutex_` (mutation wins) and after the freshness check with that mutex
held (publication wins). They check the status at the pump's linearization
point, then current observable status and release of cache/source ownership.

The 19 fake-Oboe lifecycle tests exercise admission, complete and partial
results, invalid provenance and replacement, resource-update gates, source and
settings edits, project replacement and close, explicit active/pending/Ready
cancellation, bounded supersession, both publication orderings, late results
against Ready/Failed/ResourceLimited, and shutdown with work in flight. They
use semaphores or worker stop barriers. M4 PCM is compared before and after
preparation and shutdown using the same engine and transport; independent M4
parity remains a Checkpoint D gate.

GREEN and regression commands (log redirection omitted):

```bash
set -o pipefail
git diff -U0 -- '*.h' '*.cpp' | clang-format-diff.py -p1 -i
git diff --check
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -fsyntax-only -Iapp/src/main/cpp -Icore-dsp/include -Icore-dsp/tests/support -I/tmp/opencode/m5-r1-build app/src/main/cpp/AudioEngine.cpp
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 45 --output-on-failure -R '^(AudioEngineRecording|AudioEngineM5Lifecycle|M5RenderCoordinatorTest|M5SignalPathTest|M5RenderPreparationTest|SignalPathTest|SignalPathBusTest|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety|WavFile|WavImporter)[^.]*\.|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 15 --repeat until-fail:100 --output-on-failure -R '^AudioEngineM5Lifecycle\.|^M5RenderCoordinatorTest\.H_WorkerHasOnePendingSlotAndCooperativeStopBarrier$'
ctest --test-dir /tmp/opencode/m5-r1-build -N
git diff -U0 -- '*.h' '*.cpp' | clang-format-diff.py -p1
git diff --check
```

## Checkpoint D interface

Existing `AudioEngine` entry points are listed in [Native lifecycle API](#native-lifecycle-api).
`[[nodiscard]] std::optional<M5ProjectContext> m5ProjectContext() const` supplies the
context for constructing requests. `advanceM5Preparation()` pumps the
coordinator; `m5PreparationStatus() const` returns Ready metadata by value.
Neither provides a requested `M5SignalPathConfig` or hands out resource ownership.
Reuse `cancelM5Preparation()` for cooperative cancellation and
`shutdownM5Preparation()` for terminal teardown. Existing private engine checks
for use under `controlMutex_`:

```cpp
[[nodiscard]] bool matchesM5ContextLocked(const dsp::m5::M5RenderIdentity &, std::string_view,
                                          std::uint64_t sessionGeneration,
                                          std::uint64_t engineEpoch) const noexcept;
[[nodiscard]] bool currentM5PreparationIsFreshLocked() const noexcept;
[[nodiscard]] M5PreparationStatus m5PreparationStatusLocked() const noexcept;
```

Existing `dsp::m5::M5RenderCoordinator` primitives (caller serialized):

```cpp
[[nodiscard]] const M5RenderIdentity &requestedIdentity() const noexcept;
[[nodiscard]] const PublishedBundle *requestedBundle() const noexcept;
[[nodiscard]] const M5RenderBundle *readyResources() const noexcept;
bool activateAtStoppedBoundary(const M5RenderIdentity &identity) noexcept;
bool activateConfiguration(const M5RenderIdentity &identity,
                           const M5SignalPathConfig &config) noexcept;
bool deactivateAtStoppedBoundary() noexcept;
bool acknowledgeActiveRead(const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
bool reclaimRetired() noexcept;
bool cancel(const M5RenderIdentity &identity) noexcept;
bool acknowledgeWorkerStopped(const M5RenderIdentity &identity,
                              std::uint64_t requestGeneration) noexcept;
[[nodiscard]] State state() const noexcept;
[[nodiscard]] const M5RenderIdentity &activeIdentity() const noexcept;
[[nodiscard]] const PublishedBundle *activeBundle() const noexcept;
[[nodiscard]] const M5RenderBundle *activeResources() const noexcept;
[[nodiscard]] const M5SignalPathConfig *activeConfiguration() const noexcept;
```

`requestedBundle()` alone does not establish readiness. The coordinator's
`unique_ptr<M5RenderBundle>` remains the owner; `readyResources()` and
`activeResources()` are borrowed pointers. The bundle owns the finalized
resources exposed by these `M5RenderBundle` accessors:

```cpp
const M5PcmResource *pcmResource() const noexcept;
const M5TimelineResource *timelineResource(M5RenderStream stream) const noexcept;
const M5WetResource *wetResource() const noexcept;
M5PrefetchStatus servicePlaybackWindow(std::int64_t startSample,
                                       std::uint32_t frames) const noexcept;
```

The production stop acknowledgement is consumption of the worker stop event in
`advance(Reclamation &empty)`, after the worker drops the work item. Do not
manually acknowledge a submitted entry on cancellation; the host-only
`waitForM5WorkerStoppedForTest` observes the barrier and does not consume it.
Worker stop and callback-read acknowledgement are independent.

Existing `dsp::SignalPath` entry points:

```cpp
void prepare(double sampleRate);
bool configureM5(const m5::M5SignalPathConfig &config);
void detachM5() noexcept;
[[nodiscard]] bool m5Applied() const noexcept;
[[nodiscard]] m5::M5PathStatus m5Status() const noexcept;
[[nodiscard]] std::int64_t m5LatencySamples() const noexcept;
```

**Still required in D:** Track the current requested signal-path configuration
and expose effective configuration, active bundle, latency and fallback through
the engine/session contract. Prove the stopped and callback-quiescent boundary;
under engine serialization revalidate context, identity, generation and
complete compatible Ready resources before committing activation. Configure
after `SignalPath::prepare()`, and preserve the coordinator-owned resources
through all callback borrows. On deactivation detach before acknowledging
reader retirement or releasing resources. Establish rollback on activation
failure and keep any file-backed reclamation outside `controlMutex_`. The
existing coordinator primitives neither stop the transport nor attach/detach
`SignalPath`; `activeConfiguration()` only records a configuration after
coordinator activation. `m5Applied()` reports topology attachment, not a
guarantee that each block avoids fallback. Verify actual activation, latency,
fallback and independent M4 PCM parity at the final integration gate.

---

## Historical investigation — original Checkpoint C BLOCKED report

The report below predates C0a and C0b. Its PCM immutability and project identity
blockers were resolved by those accepted prerequisites.

# M5-T7.3b.1-C — AudioEngine worker lifecycle — BLOCKED

- Branch: `feat/m5-spec021-signal-path-integration`
- Base and current HEAD: `1eb0fb9fa57cc10fc1bc3678db6904dfdf394998`
- Checkpoint A `fc38032e5cc5ba96267a8d9abc1cd75a7d96ecb0` is an ancestor.
- Remote branch: `5e2cde0f90fbfcc01dee78d0aafde5843de0166d` (verified with `git ls-remote`).
- The working tree was clean at entry. This handoff is the only change.

## Blocking contracts

**Current project identity never reaches AudioEngine.** `ProjectOperationCoordinator`
owns the project ID and generation and advances them at `publish()`. `StudioSession`
implements native track replacement by retiring individual slots. JNI passes only
the slot index; `AudioEngine::retireTrack()` increments a per-slot telemetry
generation. That generation cannot distinguish a slot edit, a failed replacement
that restores the prior timeline, and a committed project replacement. In
particular, `ProjectOperationCoordinator::saveAs()` publishes a new project ID and
generation without replacing native tracks. A completion for the previous ID could
still appear current to a native-only request coordinator. Spec 021 §§4 and 7
require current project/request identity at acceptance and invalidation on reopen.

**Architect decision needed:** At which boundary should the committed project ID
and session generation (including reopen and Save As) and the authoritative
source/settings revisions be handed to the native M5 controller? Is checkpoint C
authorized to wire that notification through Studio/JNI, or should C's acceptance
be narrowed to an explicit native project-context handoff with the production
caller deferred? A host-only context update does not verify the existing Android
project replacement path.

**Captured PCM is not immutable for all accepted native inputs.** The public
`ClipPayload(std::vector<float> &&, ...)` moves the vector's allocation. A writable
pointer obtained before the move still points into the same allocation even when
the resulting payload is `const`. Both `addPreparedClip()` and Checkpoint B
capture accept the payload. The production JNI prepared-clip factory uses
`decodeClip()` and does not expose the pre-move pointer, but the native capture
boundary does not enforce that provenance. `shared_ptr<const ClipPayload>` pins
the lifetime; it does not revoke writable aliases.

A host probe through the real `AudioEngine` API reproduced the defect without
threads, casts, or timing dependencies. Construct a two-sample stereo vector
`{0.25F, -0.5F}`, save `float *writable = pcm.data()`, move the vector into a
`std::make_shared<const AudioEngine::ClipPayload>`, and install it as Bass and
explicit Vocal. Capture one frame with `M5PcmStream`, read it, write
`writable[0] = 0.75F`, and read the same snapshot again. The probe confirmed the
storage addresses match; captured Vocal changed from `0.25` to `0.75` (exit 1).
This is RED evidence for the immutability invariant, not RED → GREEN lifecycle
evidence. Before enabling the worker, ensure the preparation path accepts only
PCM whose backing allocation has never escaped mutably, while keeping the normal
decode path zero-copy after decoding.

## Existing APIs and continuation

No new lifecycle API was added. The existing public non-RT seams are:

```cpp
// AudioEngine
std::optional<dsp::m5::M5RenderWorkRequest>
captureM5PreparationRequest(const dsp::m5::M5RenderIdentity &identity,
                            std::uint64_t generation, std::uint32_t requiredStreams,
                            std::optional<std::size_t> vocalTrack,
                            dsp::m5::M5RenderBudget budget = {});

// M5RenderCoordinator
RequestResult request(const Request &request) noexcept;
bool beginRendering(const M5RenderIdentity &identity) noexcept;
std::size_t advance() noexcept;
bool cancel(const M5RenderIdentity &identity) noexcept;
[[nodiscard]] std::uint64_t generation() const noexcept;
[[nodiscard]] const PublishedBundle *requestedBundle() const noexcept;
[[nodiscard]] const M5RenderBundle *readyResources() const noexcept;

// M5RenderWorker
bool waitForStoppedForTest(const M5RenderIdentity &identity, std::uint64_t generation);
```

For continuation, use the coordinator's next generation under serialized native
control for capture and admission. The snapshot, worker item, resident generation
and completion must carry the same admitted generation; the coordinator checks
both request identity and generation on acceptance. The worker generation orders
preparations and does not stand in for the project session's identity or revisions.
After an authoritative context check and a non-RT `advance()`, obtain the borrowed
`readyResources()` and corresponding `requestedBundle()` from the coordinator
while serialized against mutation. AudioEngine has no integrated Ready accessor.

The existing coordinator owns one worker and joins it before releasing entries.
On a consumed stop barrier it clears the source references and render callback;
the worker drops a removed pending item or finished active item before publishing
its barrier. A Ready bundle may retain its own prepared cache files and resident
pages. With default coordinator capacity two, there are at most two admitted
entries; the worker's one active and one pending slots share those snapshots.
There is no implemented or verified AudioEngine retention bound. Any eventual
bound must count a temporary capture as well as admitted entries and distinguish
retained prepared resources from input pins.

The existing states to exercise through AudioEngine are valid admission to Pending
and Rendering, complete current work to Ready, invalid admission without Ready,
supersession/cancellation with stop-barrier cleanup, stale completion rejection,
Failed/ResourceLimited, and shutdown. The eventual engine owner must stop/join
outside RT while the resources used by the worker are still valid. These integrated
transitions and the twelve requested scenarios were not verified.

Checkpoint B still requires explicit Vocal selection and rejects multiple
contributing Vocal tracks. Checkpoint C left M4 active. Future activation requires
a stopped transport and a quiescent output callback, a recheck of current
identity/generation, complete Ready resources and compatible sample rate, and
configuration after `SignalPath::prepare()`. Borrowed resources must outlive
callback reads and detach. Independent M4 PCM parity remains checkpoint D.

## Verification on unchanged Checkpoint B code

```bash
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 45 --output-on-failure -R '^(AudioEngineRecording|M5RenderCoordinatorTest|M5SignalPathTest|M5RenderPreparationTest|SignalPathTest|SignalPathBusTest|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety)\.|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 10 --repeat until-fail:100 --output-on-failure -R '^M5RenderCoordinatorTest\.H_WorkerHasOnePendingSlotAndCooperativeStopBarrier$'
ctest --test-dir /tmp/opencode/m5-r1-build -N
git diff --check
```

Host Release `-Werror` build passed; targeted CTest passed 121/121; the existing
worker barrier passed 100/100 repetitions; CTest registrations were 656 before
and after. No changed C++ lines required formatting. These results establish the
baseline only. No new lifecycle stress run or GREEN result exists. The principal
remaining risks are stale results across project identity changes and races on
PCM supplied through the public move-in constructor.
