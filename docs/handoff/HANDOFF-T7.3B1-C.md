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
