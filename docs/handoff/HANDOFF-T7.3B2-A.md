# M5-T7.3b.2-A — Controlled transport transition

## Base and scope

- Exact base: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`.
- Local `HEAD` and both remote refs, `feat/m5-spec021-signal-path-integration` and
  `feat/m5-adaptive-acoustics`, matched the base. The current branch was the
  implementation branch and the working tree was clean before edits. Accepted
  `dff9658bd154804db50ef9dfb6f03e6e823d9219`,
  `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`, and
  `e8a59fe48e3f4c568c4d5cce8040892004cccd4a` are ancestors.
- This is the reduced-scope T7.3b.2-A working diff for architect review:
  controlled stop/drain, incompatible mutation, and optional playback restart.
  The preliminary candidate had no commit. Final reconciliation authorizes a
  single local commit directly on the exact base; no push or branch change.

| File | Change |
|---|---|
| `app/src/main/cpp/AudioEngine.h` | Native transition outcome and private intent state. |
| `app/src/main/cpp/AudioEngine.cpp` | Stop/drain transaction, arbitration, and native setter integration. |
| `core-dsp/tests/AudioEngineRecordingTest.cpp` | Deterministic real-engine transition, failure, and reference tests; assertions updated for the accepted new Gain and Send behavior. |
| `core-dsp/tests/support/oboe/AudioStreamBuilder.h` | Output-open failure injection and open-attempt count. |
| `core-dsp/tests/support/oboe/Oboe.h` | Barrier at device-start completion. |
| `docs/handoff/HANDOFF-T7.3B2-A.md` | This handoff. |

## Native contract

`AudioEngine::m5PreparationStatus().lastTransition` is an optional
`M5TransitionOutcome { result, projectSample }`, retained across ordinary M4 edits.
The result is `RestartedM4`, `RestartProhibited`, `UnsupportedTransport`,
`Superseded`, `OutputPreparationFailed`, or `OutputStartFailed`.
`projectSample` is the would-be restart coordinate captured after old-reader drain;
it also describes transitions that finish stopped. `active`, `selection`,
`blockResult`, and latency continue to describe current M5 selection, separately
from the last transition. No public mutation signature changed.

| Operation | Classification and actual native path |
|---|---|
| Track Gain, Pan, Mute, Solo | `setTrackMixParams`: clamp, compare, publish under the existing control protocol, then bump settings/source revision as appropriate. A retired-slot reactivation is a source change and stays stopped. |
| Track EQ | `setTrackEqParams`: coherent parameter set and settings invalidation before restart. |
| Reverb and Send | `setMasterReverbParams` publishes the style snapshot; `setTrackReverbSend` updates the track's atomic and settings revision. |
| Style/adaptive | `applyStylePreset` validates the entire candidate first and publishes the existing style snapshot; `setStyleIntensity` and `setStyleBypass` publish the existing controls. A rejected preset leaves the old graph and playback alone. |
| M5 configuration and replacement requests | `setM5Configuration` and `submitM5Preparation` retain stopped-only behavior. The M5 configuration API includes enable/topology/typed-stream requirements and does not classify a settings-only subset. Compatible admission and replacement request lifecycle belong to B. |
| Master Gain/limiter/metronome controls | Existing RT controls; they do not invalidate M5 preparation and do not trigger a transition. |
| PCM, clip geometry, role, tempo, project replacement and close, Stop, recording, cancellation, shutdown | No automatic restart. Reference-tone-only output is not project playback. |

### Ownership, locks and linearization

- The mutating setter owns the bounded restart intent while it holds
  `streamOperationMutex_`. Capture requires Active M5, running project playback,
  a coherent open project, no capture, a live command serial, and zero competing
  commands. It records the current project key, session generation, engine
  epoch, and transport command serial. The existing stream lock serializes
  mutation and output lifecycle; M4 live edits retain their existing publication
  mechanisms and avoid the M5 preparation-operation lock.
- Existing operation order remains `m5OperationMutex_` →
  `streamOperationMutex_` → `controlMutex_` → worker mutex. The new
  `transportIntentMutex_` is a non-RT leaf inside `controlMutex_` for capture,
  authorization, and commit; it is never held with a worker mutex, across Oboe,
  or while draining readers. A command takes **only** the intent mutex to publish,
  releases it, then takes its existing operation locks. Its pending marker lasts
  through completion. No existing lock order is reversed.
- Command publication linearizes when it increments the engine-local serial
  and pending count inside the intent mutex, **before** waiting for operation
  locks. Mutex release/acquire publishes these values; no new transport-intent
  atomics or callback-side synchronization were added. The 64-bit serial
  saturates and automatic restart then fails closed. Explicit Play/Stop,
  seek/rewind, recording (including overdub), project/resource replacement,
  Close, shutdown, cancellation and incompatible non-allowlisted edits publish
  competing intent. A request arriving after the old stream is revoked is seen
  before restart authorization even if its operation cannot yet run.
- After revocation, close, drain, and coordinate resolution, detach before
  committing the setter's existing parameter/snapshot publication and revision
  changes. This is the coherent mutation boundary. All A restart-eligible edits
  invalidate the old preparation; no compatible Ready bundle can become current
  inside the serialized transaction. Prepare/reset the existing M4 DSP. The
  accepted explicit Play path still selects a complete current Ready M5 at a
  safe stopped boundary. A Ready notification alone has no transport side effect.
- Authorize after preparation, under the intent mutex. `requestStart()` is
  provisional; retain the stream operation lock, release the intent/control
  locks for the device call, and check again under the intent mutex after the
  device call returns. Successful completion linearizes at the checked
  publication of playback and `RestartedM4` under the intent lock. If a competing
  intent published before that commit, revoke, close and drain the provisional
  stream before handing off stream ownership. Stop published after commit runs
  the ordinary serialized Stop. A provisional stream can have rendered valid M4
  before it is closed; this contract requires final stopped state when Stop wins,
  and makes no claim of seamless or audible continuity.

### Coordinate, capture and failures

`closeOutputStream()` revokes the proxy, issues stop and close, drains admitted
readers, then exchanges the current pending seek to `-1`. If a callback already
consumed the seek, its completed playhead advancement is authoritative. Otherwise
the post-drain exchange installs the pending target once. `stopPlaybackLocked()`
reads that resolved playhead before detaching. Playback preparation/start do
not reset it or enqueue a new seek. Like existing `startTransportLocked()`,
the first admitted playback block starts at the current software project sample.
This is the next **processed project sample**; it is not a count of submitted
output frames, the audible device position, or a latency-compensated coordinate.

The automatic path reuses playback-only stop, DSP prepare and output start
helpers. It never calls `startTransportLocked()` or `stopTransportLocked()`,
which can stop recording. Recording's public start publishes priority before
locking and the same API covers overdub; existing recording setup and writer
ownership remain intact. Active M5 and active capture cannot coexist through the
native entry points: recording revokes Active M5 before opening capture; Play
stops capture before selecting M5. Existing M4 recording/overdub stays live across
ordinary settings edits. The metronome is prepared with playback, not restarted
independently.

An invalid style payload is rejected before transition or mutation. If open,
format validation or DSP preparation fails, the committed edit is retained and
the engine stays stopped. If start fails, the engine closes/drains the candidate,
keeps the output-error marker, and reports `OutputStartFailed`. No failure paths
retry, invoke capture control, or report the old incompatible bundle Active.

## Deterministic acceptance evidence

The scenario names below are CTest registrations. Fake Oboe barriers and
semaphores establish event order; no sleep drives a race. `Active M5` means a
complete prepared bundle with nonzero source PCM.

| ID | Exact test name | Initial state and deterministic sequence | Expected | Actual / status |
|---|---|---|---|---|
| A01 | `AudioEngineM5Transition.GainRestartsWithCompleteM4AndLaterEditsKeepStream` | Active M5 at 10 → Gain 1.0 → 0.5. | One controlled restart. | Old stream stopped, one new stream opened and started once. PASS |
| A02 | `AudioEngineM5Transition.GainWaitsForReaderAndResumesAtDrainedSample` | Active M5 → park inside PCM read → fake close returns → reader drain barrier → release callback. | Bundle and revision unchanged before drain; edit commits after. | Cache and Active retained, revision unchanged at barrier; revision increments and Active clears after drain. PASS |
| A03 | `AudioEngineM5Transition.GainWaitsForReaderAndResumesAtDrainedSample` | Same parked reader starts at 10 and processes 16 frames before drain completes. | First new block starts at 26. | Position and transition outcome both 26; 32-frame block matches direct M4 at 26 and advances to 58. PASS |
| A04 | `AudioEngineM5Transition.PendingSeekWinsOverDrainedSampleAndIsNotReplayed` | Same parked block → request seek 42 before Gain → release and drain → process two 8-frame blocks. | Start at 42, no second application. | Exact position 42; blocks begin at 42 and 50 and advance to 50 and 58. PASS |
| A05 | `AudioEngineM5Transition.GainRestartsWithCompleteM4AndLaterEditsKeepStream`; `AudioEngineM5Transition.GainWaitsForReaderAndResumesAtDrainedSample` | Active M5 with Glue and deterministic ramp → commit Gain → compare restarted blocks to fresh M4 explicit Play at the same integer position. | Finite PCM, every sample within `2e-6`. | See measurements below. PASS |
| A06 | `AudioEngineM5Transition.GainWaitsForReaderAndResumesAtDrainedSample` | Active M5 → drain → Gain invalidation → restart. | Old Active and block result cleared; no effective M5 latency. | Empty Active and block result, zero effective latency. PASS |
| A07 | `AudioEngineM5Transition.StopPublishedDuringDrainPreventsRestart` | Active M5 → park reader; Gain waits in drain → Stop publishes → release reader. | No new stream open or start. | One total output open; final stopped, `Superseded`. PASS |
| A08 | `AudioEngineM5Transition.StopDuringDeviceStartRollsBackProvisionalStream` | Active M5 → Gain → fake device marks new stream started and parks before returning → Stop publishes → device returns. | Roll back provisional start, final stopped. | One provisional start, then closed without a committed restart; `Superseded`. PASS |
| A09 | `AudioEngineM5Transition.ProjectCloseDuringDrainPreventsRestart`; `AudioEngineM5Transition.ProjectReplacementDuringDrainPreventsRestart` | Active M5 → park Gain at drain → Close or replacement publishes → release reader. | No obsolete restart, close or new context takes effect. | One total output open in each; stopped and `Superseded`; context absent on Close, replacement ID committed on replacement. PASS |
| A10 | `AudioEngineM5Transition.ShutdownDuringDrainPreventsRestartAndReclaims`; `AudioEngineM5StoppedBoundary.DestructionRevokesCallbacksOwnedByOldStream` | Active M5 → park Gain at drain → Shutdown publishes → release; separately destroy engine holding a fake old stream. | No restart, resources released after drain, late callbacks rejected. | One total output open; `Shutdown` state, empty cache after shutdown; stale callback returns Stop with zeroed output. PASS |
| A11 | `AudioEngineM5Transition.PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture`; `AudioEngineM5Transition.GainLeavesAnActiveM4OverdubOnTheSameStreams` | Active M5 → park Gain at drain → Record publishes → release → capture, change Gain, capture again. Separately, running M4 → start overdub → edit Gain between captures. | Automatic restart suppressed; no capture stop/restart or monitor replacement by edit. | Only Record opened a monitor in the first case; same input/monitor streams in both, each captures 16 frames. PASS |
| A12 | `AudioEngineM5Transition.OutputOpenFailureLeavesStoppedWithoutRetry` | Active M5 → set fake open failure → Gain. | Single denied open, stopped, no Active. | One reopen attempt, old output stopped, error marker, `OutputPreparationFailed`. PASS |
| A13 | `AudioEngineM5Transition.OutputStartFailureLeavesStoppedWithoutRetry` | Active M5 → inject fake start failure → Gain. | Failed candidate closed, stopped, no Active. | One candidate, zero successful starts, error marker, `OutputStartFailed`. PASS |
| A14 | `AudioEngineM5Transition.GainRestartsWithCompleteM4AndLaterEditsKeepStream` | Active M5 → Gain causes M4 fallback → subsequent Gain while M4 is running. | No further lifecycle work. | Same live stream, same open and start counts. PASS |
| A15 | `AudioEngineM5StoppedBoundary.ReadyPublicationDoesNotInterceptRunningM4` | M5 requested, M4 running → prepare and advance to Ready without a playback command. | Ready, no activation or stream replacement. | Same stream, one open/start, Ready present, no Active; M4 PCM unchanged. PASS |
| A16 | `Active/AudioEngineM5ActiveInvalidation.DetachesBeforePublishingChangeAndNeverHotReplaces/Geometry`; `Active/AudioEngineM5ActiveInvalidation.DetachesBeforePublishingChangeAndNeverHotReplaces/SourcePcm`; `Active/AudioEngineM5ActiveInvalidation.DetachesBeforePublishingChangeAndNeverHotReplaces/Tempo` | Fresh Active M5 independently for each prohibited edit. | Stop and invalidate without reopening. | Old output stopped, one total open, `RestartProhibited`; explicit Play can use M4. PASS |
| A17 | `AudioEngineM5StoppedBoundary.StoppedStartPublishesActiveBeforeFirstBlock`; `AudioEngineM5StoppedBoundary.InFlightCallbackPinsActiveBundleEvenWhenCloseReturns`; `AudioEngineM5Lifecycle.ExplicitCancellationRetainsActiveSnapshotUntilAcknowledged` | Ready → explicit start; Active → park old callback during invalidation; worker paused → cancel → release/ack. | Safe activation, retained borrow and cancellation lifetime. | Active before first block; resources survive until reader drain/worker ack in respective tests. PASS |
| A18 | `AudioEngineM5StoppedBoundary.CallbackDoesNotAllocateOrFreeCppObjects` | Active M5 fake device; invoke two callbacks directly under allocation counters, including fallback. | No C++ allocation/free. | 0 allocations and 0 frees; targeted DSP RT instrumentation also passed. PASS |

`AudioEngineM5Transition.PlaybackOnlyAllowlistUsesTheSameBoundary` separately
exercises Pan, Mute, Solo, EQ, Send, Reverb, Style preset, intensity and bypass.

## RED → GREEN, numerical evidence and verification

| Behavior | RED control and actual failure | GREEN |
|---|---|---|
| Gain restarts | Exact base production code linked against the real-engine Gain test: `isTransportActive()` was false and no new stream opened. Build succeeded (16.60 s); both initial tests failed behaviorally (0.08 s CTest). | Reused the closed output boundary and restarted the prepared M4 path. First Gain checkpoint: 2/2 PASS (build 13.80 s; CTest 0.07 s). Final candidate: PASS including one-open/one-start assertions. |
| Drained coordinate | Compiled a temporary production source which saved the pre-drain sample and wrote it back after drain. The stream restarted at 10 instead of 26 and reached 42 instead of 58; `maxAbs=0.0331456512`. | Keep the coordinate produced by the drained callback and existing close/seek protocol; 26 → 58 and `maxAbs=0`. |
| Obsolete restart veto | Compiled a temporary production source that skipped serial/pending arbitration while retaining all context checks and the real device-start path. During drain it attempted 2 total opens instead of 1; during device start it committed `RestartedM4` instead of `Superseded`. | Early command publication vetoes the open during drain; post-start commit arbitration rolls back the in-flight start. Both deterministic tests PASS. |

The two temporary controls were compiled as standalone replacement
`AudioEngine.cpp` objects with the candidate Release flags plus
`-DAUDIO_ENGINE_HOST_TEST`, linked in place of the candidate object using the
existing `CMakeFiles/core_dsp_tests.dir/link.txt`, with binaries under
`/tmp/opencode/t732a-witness`. Each test invocation returned exit code 1 as
expected; combined compile, link, and execution: 10.60 s. Source tree and
candidate test binary were not changed by the controls.

The reference is a separate engine started directly on original M4 using the
same ramp PCM, track roles, committed Gain, explicit software sample, and freshly
prepared DSP state. Every interleaved sample was finite and compared.

| First software sample | Interleaved samples | Restart peak | Direct M4 peak | Max absolute error |
|---:|---:|---:|---:|---:|
| 10 | 128 | 0.264129 | 0.264129 | 0 |
| 26 | 64 | 0.230984 | 0.230984 | 0 |
| 42 | 16 | 0.214411 | 0.214411 | 0 |
| 50 | 16 | 0.230984 | 0.230984 | 0 |

The tracked historical M4 fixture was rerun against the accepted archive at
`b260ea120e5cdf8fee57831a167b62c1b6b933d4` (6.17 s). The archived direct-DSP
probe, relinked with `build/m5-t5/baseline-release/libcore_dsp.a`, reproduced
`/tmp/opencode/t72-baseline/old.pcm` byte-for-byte. The separately compiled
historical `AudioEngine` at that SHA and the current engine each ran
`core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp` against the
accepted `/tmp/opencode/m5-d-witness/fixture.wav`. Both live captures: 245,760
finite interleaved samples, peak 0.909931123, `maxAbs=0`, SHA-256
`873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01`.

### Local commands and results

The reused build cache reports Release and `-Wall -Wextra -Wpedantic -Werror`.
Build and targeted test commands (the target list was run at `-j2`, CTest at
`-j1`):

```bash
b=/tmp/opencode/m5-r1-build
ctest --test-dir "$b" --show-only=json-v1 > /tmp/opencode/t732a-baseline.json # before edits
cmake --build "$b" -j2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
ctest --test-dir "$b" -j1 --timeout 25 --output-on-failure -R '^(AudioEngine|Active/AudioEngineM5ActiveInvalidation|M5SignalPathTest|M5RenderCoordinatorTest|M5RenderPreparationTest|SignalPath|LiveExportParity|StylePresetTransaction|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety|WavFile|WavImporter)|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir "$b" -j1 --timeout 20 --repeat until-fail:25 --output-on-failure -R '^AudioEngineM5Transition\.|^AudioEngineM5StoppedBoundary\.(CommitSerializesWithACompetingSettingsEdit|InFlightCallbackPinsActiveBundleEvenWhenCloseReturns|CallbackDoesNotAllocateOrFreeCppObjects|ReadyPublicationDoesNotInterceptRunningM4)$'
ctest --test-dir "$b" --show-only=json-v1 > /tmp/opencode/t732a-final-registrations.json
ctest --test-dir "$b" -j1 --timeout 20 -V -R '^AudioEngineM5Transition\.(GainRestartsWithCompleteM4AndLaterEditsKeepStream|GainWaitsForReaderAndResumesAtDrainedSample|PendingSeekWinsOverDrainedSampleAndIsNotReplayed)$'
git diff --unified=0 -- '*.cpp' '*.h' # each nonempty added range supplied to clang-format --dry-run --Werror --lines=<first>:<last> <file>
git diff --check
```

- Final build: PASS (14.35 s wall).
- Targeted CTest: **240/240 PASS** (11.50 s CTest); numerical witness output:
  **3/3 PASS** (0.10 s CTest).
- Repeat: **17 cases × 25 = 425 passes** (10.65 s CTest). Includes every
  transition fixture and four reader/activation/Ready/RT regression cases.
- CTest name-set comparison: **714 → 729**, **15 added**, **0 removed/renamed**.
  The added registrations are the 13 `AudioEngineM5Transition` cases listed above
  and active-invalidation `/SourcePcm` and `/Tempo`.
- Changed-line clang-format and `git diff --check`: PASS.
- Local logs: `/tmp/opencode/t732a-{red,final-build,final-targeted,final-repeat,numerical,negative-controls,historical-parity}.log`.

## Remaining dependencies and verification limits

- No `onAudioReady()` change, new graph, whole-bundle slot, or RT resource
  ownership work. The added mutex/counters and outcome are fixed-size control
  state; no new resource-bearing generation or persistent PCM/timeline memory.
- Admission remains two entries, worker temporary storage 128 MiB, derived PCM
  64 MiB, timeline/indexes 32 MiB, aggregate incremental target 224 MiB, cache
  quota 1 GiB, and unchanged source-pin accounting. Measured aggregate memory
  compliance is T7.4.
- B owns compatible refresh admission, deferred activation, and replacement-request
  lifecycle. This checkpoint always falls back to complete M4 for its ineligible
  old bundle; it does not wait for, enqueue, or rebind replacement resources.
- `M5-RT-CALLBACK-SERIALIZATION-01` remains open: fake Oboe and the reader drain
  prove the exercised lifetime ordering, not Android device callback serialization.
  Host results do not establish device RT acceptance, audible continuity, PDC, or
  device timing. Exact-SHA CI, full regression, sanitizers, Android builds and
  device verification are later gates.

## Final acceptance reconciliation

### REV-A01 — Restart allowlist and publication

Each row is exercised by the named case in
`AudioEngineM5Transition.PlaybackOnlyAllowlistUsesTheSameBoundary`. The common
sequence is `beginM5TransitionLocked(..., PlaybackOnly)` → drain/detach →
publish under stream/control serialization → bump revision and invalidate
preparation → `finishM5TransitionLocked`. Expected and observed for each
changed value: one new open/start, old stream stopped, playback active on
complete M4 (`RestartedM4`, M5 selection `Stale`, no Active or M5 block result,
zero effective M5 latency).

| Operation | Production method | Mutation publication | Invalidation |
|---|---|---|---|
| Gain | `setTrackMixParams` | Store normalized `trackGain_` | Settings +1 |
| Pan | `setTrackMixParams` | Store clamped `trackPan_` | Settings +1 |
| Mute | `setTrackMixParams` | Store `trackMuted_` | Source +1 |
| Solo | `setTrackMixParams` | Store `trackSolo_` | Source +1 |
| EQ | `setTrackEqParams` | Store the EQ parameter atomics | Settings +1 |
| Reverb send | `setTrackReverbSend` | Store `trackReverbSend_` | Settings +1 |
| Master reverb | `setMasterReverbParams` | Publish style snapshot with updated `masterReverb` | Settings +1 |
| Validated Style preset | `applyStylePreset` | Validate a local candidate, then publish the style snapshot | Settings +1 |
| Style intensity | `setStyleIntensity` | Store normalized `styleIntensity_` | Settings +1 |
| Style bypass | `setStyleBypass` | Store `styleBypass_` | Settings +1 |

The table test first repeats the same value (or rejects a malformed preset) on
Active M5: the stream, Active identity and both revisions are preserved.
Comparison is at the existing setter boundary: normalized Gain/Pan/intensity,
raw EQ/send parameter values, and field equality for master reverb. Identical
valid Style preset submissions remain explicit transactions, as on the base:
each accepted call publishes the snapshot and advances settings. The broader
accepted M5 configuration call likewise retains its stopped-only behavior;
values rejected by its version/config guard never publish intent.

`InvalidTrackOperationsAndMasterGainPreserveActiveM5` covers invalid track
indices, intensity normalized to its current value, a rejected M5 configuration
version, and non-invalidating `setMasterGain` / `setMasterGainDb`. It verifies
the same Active identity, revisions and stream with no transition. In
`RetiredTrackReactivationAndM5TopologyChangesStayStopped`, reactivating a
retired unused slot advances source revision, and a valid Glue topology change
sets selection to `Missing`. Both report `RestartProhibited` and do not reopen.

### REV-A02 — Provisional callback admission and rollback

`finishM5TransitionLocked` checks intent before preparation and again before
device start. It has already detached the old M5 bundle and prepared M4.
`startPreparedOutputLocked` sets `isPlaying_`, publishes `outputIdentity_`, and
admits the proxy, then releases `controlMutex_` and calls `requestStart()`.
A first callback can run as the device starts, before `requestStart()` returns
and before the final revalidation. It can render and hand PCM to Oboe for
submission, and it advances `playheadFrames_`. At this point
`isTransportActive()` can be true, while `isPlaybackActive()` still reports
false and the transition outcome has not been updated. There is no incompatible
M5 borrow, block result or effective latency on the provisional stream.

The extended `StopDuringDeviceStartRollsBackProvisionalStream` witness holds
the fake start before return. A callback renders nonzero PCM and advances
10 → 18. A second 8-frame reader parks at telemetry after advancing to 26.
Stop publishes; fake start returns; commit is vetoed. Rollback revokes
admission, stops/closes the stream, and waits for the admitted reader before
completing. The stream stays stopped, a late callback returns Stop with zero
output, and the only new open/start was the provisional one. In this Stop case,
software position stays at **26**; there is no rewind to the transition's
original `projectSample` **10**. `lastTransition` records `Superseded` at 10,
and committed playback was never published. This is host evidence about PCM
and state, not evidence that a real device emitted no audio.

### REV-A03 — Intent arbitration

| Command | Publication and evidence |
|---|---|
| Explicit Stop | `stopTransport` and `stopPlayback` construct `CompetingTransportCommand` before the stream lock. `StopPublishedDuringDrainPreventsRestart` vetoes open; the expanded provisional witness vetoes commit and closes/drains. |
| Project Close | `closeM5ProjectContext` publishes before waiting; `ProjectCloseDuringDrainPreventsRestart`. |
| Project replacement | `beginM5ResourceUpdate` publishes for the transaction. `publishM5ProjectContext` and `finishM5ResourceUpdate` run inside that update protocol; while it is open the context is ineligible. `ProjectReplacementDuringDrainPreventsRestart`. |
| Shutdown | `shutdownM5Preparation` publishes before `m5OperationMutex_`, including the normal destructor path. `ShutdownDuringDrainPreventsRestartAndReclaims`. |
| Record / overdub | `startRecording` publishes before stream locking for both modes. `PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture` and `GainLeavesAnActiveM4OverdubOnTheSameStreams`. |
| Preparation cancellation | `cancelM5Preparation` publishes before its stream lock and before checking for a current request. `CancellationPublishedDuringDrainPreventsRestart` proves the veto survives even though the Gain mutation can invalidate the request before cancellation acquires the stream lock. |
| Newer incompatible command | `startTransport`, `startPlayback`, `rewindTransport`, `setPlayheadFrames`, `setM5Configuration`, `submitM5Preparation`, clip/source mutators, `retireTrack`, `setTrackRole`, `setBpm`, and `setTimeSignature` use the same marker. `CompletingEarlierSeekDoesNotClearPendingCancellation` parks both commands, completes the earlier seek, and verifies the newer pending cancellation still suppresses restart. |
| Pending seek | `setPlayheadFrames` publishes intent before serializing the seek. A target already queued when an edit begins is consumed by the old callback or by the post-drain exchange, once. A seek arriving during drain publishes a competing intent before its actual position update can acquire the stream lock. `PendingSeekWinsOverDrainedSampleAndIsNotReplayed` and the overlapping-command case. |

The serial and pending count are engine-owned and mutex-protected. Publication
linearizes at the increment before existing operation locks; command destruction
decrements only its own pending contribution and never writes the serial back.
The editing setter owns a captured serial plus project/session/engine identity
until commit or rollback under stream serialization. A different serial or
nonzero pending count vetoes authorization/commit. At `UINT64_MAX` the serial
saturates, and no new automatic intent is captured; an older captured serial
cannot match the saturated one. There is no wraparound ABA. Exhaustion was
reviewed by inspection; it was not simulated by adding a production seam.

### REV-A04 — Locks, RT, and final verification

The intent mutex remains a control-thread leaf: competing commands release it
before acquiring any operation lock; authorization/commit acquire it under
control, release it before Oboe or drain, and take no worker lock. No reverse
order or callback-side locking was added. `AudioEngine::onAudioReady` is
byte-identical to the exact base. The preliminary production diff is unchanged;
reconciliation adds host assertions and documentation only. There is no third
admitted generation, new resource owner or resource-budget increase.
`M5-RT-CALLBACK-SERIALIZATION-01` remains open; device callback ordering,
audibility and RT acceptance are outside host verification.

Final incremental Release build (`-Wall -Wextra -Wpedantic -Werror`) passed.
Affected CTest: **68/68 PASS** (1.75 s). The expanded provisional witness
and two added synchronization cases each passed **25 repetitions** (75/75,
1.58 s). The final CTest name set contains **733 registrations**, preserving
all 729 preliminary and all 714 exact-base names. New names under
`AudioEngineM5Transition`:

- `CancellationPublishedDuringDrainPreventsRestart`
- `CompletingEarlierSeekDoesNotClearPendingCancellation`
- `InvalidTrackOperationsAndMasterGainPreserveActiveM5`
- `RetiredTrackReactivationAndM5TopologyChangesStayStopped`

The preliminary 18/18 acceptance, 240/240 targeted, 425 repeat passes,
224-sample restart PCM and 245,760-sample historical M4 witnesses remain
evidence for the unchanged production code (`maxAbs=0` for both comparisons).
The earlier numerical witnesses were not rerun. No local sanitizers or Android
builds were run for reconciliation.

```bash
b=/tmp/opencode/m5-r1-build
cmake --build "$b" -j2 --target core_dsp_tests
ctest --test-dir "$b" -j1 --timeout 25 --output-on-failure -R '^(AudioEngineM5Transition|AudioEngineM5StoppedBoundary|AudioEngineM5Lifecycle|Active/AudioEngineM5ActiveInvalidation)'
ctest --test-dir "$b" -j1 --timeout 20 --repeat until-fail:25 --output-on-failure -R '^AudioEngineM5Transition\.(StopDuringDeviceStartRollsBackProvisionalStream|CancellationPublishedDuringDrainPreventsRestart|CompletingEarlierSeekDoesNotClearPendingCancellation)$'
ctest --test-dir "$b" --show-only=json-v1 > /tmp/opencode/t732a-rev-registrations.json
```

CTest names were compared as sets against `t732a-baseline.json` and
`t732a-final-registrations.json`. Logs: `/tmp/opencode/t732a-rev-{build,tests,repeat}.log`.
The exact CI formatting step passed with **clang-format 18.1.8**, using the
tracked `.clang-format` for the full CI directories. `git diff --check` passed.

```bash
clang-format --version
paths=(core-dsp)
if [[ -d app/src/main/cpp ]]; then
  paths+=(app/src/main/cpp)
fi
find "${paths[@]}" -type f \( -name '*.h' -o -name '*.cpp' \) -print0 | xargs -0 -r clang-format --dry-run --Werror
git diff --check
```
