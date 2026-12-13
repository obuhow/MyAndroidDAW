# M5-T7.3b.1-C0b — committed project context

**Status: ACCEPTED (C0b and C0b-R1).** Architect acceptance covers all 13
criteria at the verification boundaries below. Checkpoint on
`feat/m5-spec021-signal-path-integration`, based on
`32e5266f21fc2de91a30b76829ecad7a2aa41e79`.
The local upstream tip, `5e2cde0f90fbfcc01dee78d0aafde5843de0166d`, is an
ancestor of HEAD. A (`fc38032`), B (`1eb0fb9`), and C0a (`32e5266`) remain in
the branch history; the prior handoffs are unmodified.

## Handoff and capture

- The Studio project editor hands off the exact project ID and coordinator generation
  through `StudioSession` and `AudioEngineBridge` while holding `clipCommitMutex`.
  `AudioEngine` owns the source and settings revisions alongside that identity. It
  updates revisions under the same `controlMutex_` used to validate context and pin
  PCM plus track metadata. `m5ProjectContext()` returns the current tuple for a caller
  constructing `M5RenderIdentity`; capture revalidates it under the snapshot lock.
  The session generation is distinct from the worker request generation.
- Initial Studio load, New, and Open establish native context. Opening the same ID
  advances the session generation. A failed Open never hands off the candidate ID;
  successful rollback restores capture for the previous project at its current
  revisions. If rollback or handoff fails, capture stays unavailable until a
  successful full replacement. Session teardown closes context before removing
  the JNI handle, including for callers already holding an engine reference.
- Save As writes the copy before switching the active ID. Pending autosaves keep
  their reserved project ID. If mixer edits arrive during the copy write, Studio
  keeps the live snapshot and queues a follow-up save for the new ID. A failed copy
  write preserves the old identity and context. Ordinary Save does not publish
  context or advance revisions.
- A native resource-update gate spans multi-command changes such as project
  replacement, clip moves across tracks, and undo/redo. Individual PCM/track
  mutations advance the relevant revision at the point of native publication.
  Source revisions cover clip content/geometry, roles and mute/solo; settings
  revisions cover gain/pan, EQ, sends, reverb, style and tempo. Transport, click
  controls and master gain/limiter controls do not advance those revisions.
- `onAudioReady` and PCM ownership/retirement are unchanged. This checkpoint
  ends at capture; worker submission, completion/Ready publication, and M5
  activation are outside the change.

## Acceptance reconciliation

Kotlin lifecycle tests use a test `Editor` that models the handoff; the host JVM
witness exercises the production JNI methods separately.

| Criterion | Result | Evidence |
| --- | --- | --- |
| New Project | PASS | `ProjectStoreRevisionTest.newAndReopenPublishDistinctCommittedContexts` checks the new ID, snapshot and generation at handoff. |
| Open Project | PASS | `ProjectStoreRevisionTest.concurrentProjectOpenLatestWins` checks the committed handoff; `failedProjectOpenPreservesCurrentState` checks rollback and no candidate handoff. |
| Successful Save As | PASS | `ProjectStoreRevisionTest.saveAsKeepsPendingAutosaveBoundToOriginalIdentity` checks the written copy, new handoff and original autosave binding. |
| Failed Save As | PASS | `ProjectStoreRevisionTest.failedSaveAsKeepsCommittedIdentityAndContext` injects a write failure and checks unchanged identity, generation and context. |
| Ordinary Save | PASS | `ProjectStoreRevisionTest.saveAsKeepsPendingAutosaveBoundToOriginalIdentity` checks an ordinary save and late autosave leave the handoff tuple unchanged. |
| Close Project | PASS | The host JVM-to-JNI witness calls `nativeDestroy`, checks capture rejection on the retained engine reference and verifies that the old JNI handle is invalid. |
| Reopening the same project without ABA | PASS | `AudioEngineRecording.M5CaptureRejectsProvenanceFromClosedEngineAfterReopen` submits the original work's epoch with a repeated project ID/generation/revision tuple; the new engine rejects it and accepts fresh work. It also isolates stale session generation on the same engine and checks distinct epochs on three instances. The JVM-to-JNI witness verifies recreation via `nativeDestroy`/`nativeCreate`. `ProjectStoreRevisionTest.newAndReopenPublishDistinctCommittedContexts` covers the coordinator's same-session reopen. |
| Capture rejection during incomplete project transitions | PASS | `AudioEngineRecording.M5CaptureIsGatedAcrossProjectResourceReplacement` checks mid-replacement and after identity is set but before the gate closes. |
| Relevant source revision invalidation | PASS | `AudioEngineRecording.M5CaptureRejectsStaleSourceRevision` and the host JVM-to-JNI witness verify that a clip geometry edit advances source revision, leaves settings revision unchanged, and rejects the old capture identity. |
| Relevant settings revision invalidation | PASS | `AudioEngineRecording.M5CaptureRejectsStaleIdentityGenerationAndSettings` checks gain/pan, send, master reverb, EQ, style bypass and BPM; the JVM-to-JNI witness also checks send invalidation. |
| Undo/Redo invalidation | PASS | `StudioHistoryRestoreTest.undoAndRedoRestoreGeometryWithGatedLaneReloads` and `undoAndRedoRestoreMixWithoutReloadingUnchangedPcm` call the production restore logic in `StudioApp.kt`. `AudioEngineRecording.M5CaptureRejectsStaleHistoryGeometryAndSettings` and the JVM-to-JNI witness check monotonic revision changes, stale rejection and fresh capture at each step. |
| Mixed-context rejection | PASS | `AudioEngineRecording.M5CaptureIsGatedAcrossProjectResourceReplacement` rejects mixed project PCM/metadata; `M5PreparationRejectsMixedSnapshotAndPublishesValidRequest` rejects combining PCM sources from distinct captures. |
| M4 regression preservation | PASS (host) | `AudioEngineRecording.ClipMoveAndTrimAreOnePublication`, `ReorderedTrimmedClipsMatchFloatExport`, `PreparedImportPublishesWithoutReopeningTheWav` and `StopDrainsOnlyInputToProjectRatePcm24` pass. |

## Contract for Checkpoint C

### Existing representation and API

```cpp
// AudioEngine
struct M5ProjectContext {
    std::string projectId;
    std::uint64_t projectKey = 0;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t sourceRevision = 1;
    std::uint64_t settingsRevision = 1;
    std::uint64_t engineEpoch = 0;
};
void beginM5ResourceUpdate();
void finishM5ResourceUpdate(bool coherent, bool replacedProject);
bool publishM5ProjectContext(std::string projectId, std::uint64_t sessionGeneration);
void closeM5ProjectContext();
[[nodiscard]] std::optional<M5ProjectContext> m5ProjectContext() const;
[[nodiscard]] std::optional<dsp::m5::M5RenderWorkRequest> captureM5PreparationRequest(
    const dsp::m5::M5RenderIdentity &identity, std::string_view projectId,
    std::uint64_t sessionGeneration, std::uint64_t engineEpoch, std::uint64_t generation,
    std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
    dsp::m5::M5RenderBudget budget = {});
```

`ProjectOperationCoordinator` owns `activeProjectId` and `generation` for one
Studio session. Its `requestId` arbitrates concurrent project operations.
`AudioEngine` keeps the exact ID and its FNV-1a 64-bit key. The key supplies
`M5RenderIdentity.project`; capture also compares the exact ID. `sessionGeneration`
must increase on each publication to the same engine. Capture's `generation`
argument is the worker request generation and becomes `M5RenderWorkRequest.requestGeneration`.
`M5RenderIdentity.request` is the separate request identity. The returned work
request does not contain the exact project ID or Studio session generation.

The engine constructor assigns its immutable `m5EngineEpoch_` from a process-wide
atomic counter. It issues nonzero, strictly increasing epochs even with
concurrent creation. At `UINT64_MAX` the next creation throws `std::overflow_error`
instead of wrapping; `nativeCreate` returns an invalid handle on failure. Epochs
are independent of handles, addresses and clocks. Capture requires the caller's
epoch to match under `controlMutex_`, alongside the exact ID, project key,
session generation and revisions. It records the epoch in
`M5RenderWorkRequest.engineEpoch` (`std::uint64_t`, default `0`) and in the pinned
PCM snapshot's request matcher; changing the epoch on a captured request
invalidates its PCM provenance. Construction and validation are non-RT.

The epoch does not enter project JSON, `M5RenderIdentity`, or the persistent
cache key or format; cache compatibility is unchanged. Epochs may repeat after
process restart, so old runtime requests must be discarded and recaptured.
Persisted cache reuse after a restart still requires independent validation of
the underlying project and render inputs and cache/algorithm version; these
runtime counters do not establish that equivalence.

The Kotlin JNI entry points are:

```kotlin
external fun nativeBeginM5ResourceUpdate(handle: Long): Boolean
external fun nativeFinishM5ResourceUpdate(handle: Long, coherent: Boolean, replacedProject: Boolean)
external fun nativePublishM5ProjectContext(handle: Long, projectId: String, sessionGeneration: Long): Boolean
external fun nativeDestroy(handle: Long)
```

There is no JNI capture or context-read API. Native capture requires 48 kHz, a
valid bounded range, one explicit Vocal slot, and coherent matching PCM provenance.

### Invalidation matrix

| Committed change | Source | Settings | Producer or effect |
| --- | --- | --- | --- |
| Initial publication, New, Open, same-session reopen, successful Save As | Advances | Advances | `publishM5ProjectContext`; also advances Studio generation. Full track replacement can advance revisions before publication. |
| Add/replace clip, remove/clear clip, move/trim/split, recording/import commit | Advances | — | Slot publication, `updateTrackClip`, `removeTrackClip`, `clearTrackClipsLocked`; composite edits can advance more than once. |
| Track retirement/reactivation, role, mute/solo | Advances | — | `retireTrack`, `setTrackRole`, `setTrackMixParams`. |
| Gain/pan, EQ, send, master reverb | — | Advances | `setTrackMixParams`, `setTrackEqParams`, `setTrackReverbSend`, `setMasterReverbParams`. |
| Style preset, intensity/bypass, BPM/time signature | — | Advances | `applyStylePreset` on acceptance; `setStyleIntensity`, `setStyleBypass`, `setBpm`, `setTimeSignature` on change. |
| Undo/Redo | According to restored PCM/metadata | According to restored parameters | `restoreHistory` gates snapshot application and lane/strip resynchronization. The tested geometry changes advance source only; the tested gain changes advance settings only. There is no dedicated history revision. |
| Ordinary Save, failed copy write, transport, metronome on/off/gain, master gain/limiter controls | — | — | No context publication or revision producer. |
| Failed/cancelled Open after touching native resources | May advance on restore | May advance on restore | Old identity/generation retained; resource restoration can advance counters. |
| Close | Unavailable | Unavailable | `closeM5ProjectContext` makes the engine's context terminally unavailable. |

The counters are change tokens, not counts of user edits. Lead selection and
algorithm/cache version are inputs in the request identity; this checkpoint adds
no dedicated revision producer for them or for future M5 controls.

### Locking and failure behavior

- The coordinator runs on the editor dispatcher and holds `clipCommitMutex`
  across admission, resource replacement, handoff and rollback. The same
  mutex serializes timeline edits and clip commits against replacement.
  Commands that take StudioSession's coroutine `commandMutex` acquire
  `engineLock` for their JNI calls. The handoff itself uses `engineLock`
  through `engineCommand`, without acquiring `commandMutex`.
- Ordering where nested is `clipCommitMutex` → `commandMutex` → `engineLock`
  → native `controlMutex_`; callers may skip outer locks. JNI handle lookup
  returns an owning reference before calling the engine. Capture takes
  `controlMutex_` without taking Kotlin locks and pins PCM with its metadata
  under that lock. The native gate is a depth counter under `controlMutex_`,
  not a lock held across JNI calls or coroutine suspension.
- Capture and context reads reject while depth is nonzero, while resources
  are marked incoherent, before the first publication, and after close.
  Full successful replacement can clear incoherence. On failed/cancelled
  Open after native changes, the coordinator attempts to restore the prior
  tracks before releasing the gate. Successful rollback preserves the prior
  identity and generation; failure leaves capture unavailable. A rejected
  handoff after a Kotlin commit leaves capture unavailable; it does not
  discard a successfully saved copy. A failed copy write never publishes
  the new ID. JNI destroy closes the context before erasing the handle.

### Validating captured work and observing mutations

An existing non-RT consumer can retain the owning engine, exact project ID and
session generation used for capture. Read `m5ProjectContext()` and reject
`nullopt`, a mismatch against `work.engineEpoch`, any mismatch in exact ID or
session generation, or any mismatch between
`work.identity.{project,sourceRevision,settingsRevision}` and
`{projectKey,sourceRevision,settingsRevision}`. This is a point-in-time comparison.
Resubmitting the capture arguments checks them atomically with a new snapshot;
it does not make an earlier snapshot current. PCM remains immutable even when stale.

Today a future non-RT owner can sample `m5ProjectContext()` and compare tuples
after completed commands. A missing context means unavailable, including during
an update; separate calls may miss a short gate interval. There is no native
mutation notification, lifecycle binding, or atomic completion-and-Ready
publication API in C0b. Checkpoint C still needs to bind work to its owning
engine/session, observe committed mutation/close events or recheck at explicit
control boundaries, and serialize the final freshness and request-identity
check with completion publication. No worker lifecycle work was started here.

## Verification

The pre-R1 standalone ABA witness exited **1**: after Close, a newly created
engine accepted the old capture tuple for the same project
(`sessionGeneration=1`, `sourceRevision=6`, `settingsRevision=2`). The same
failure was reproduced by the durable CTest before changing capture. After R1,
that test rejects the old epoch even with all of those other values equal.

The Kotlin history tests use the production restore function extracted unchanged
in behavior from the Compose callback; collaborators record gated lane reloads
or strip updates and assert restored snapshots. They do not launch Compose.
The native test separately checks actual PCM placement, gain, revision advances
and stale/fresh capture after edit, Undo and Redo. The host JVM witness calls
production JNI for those native mutations through the compiled Kotlin bridge;
it does not invoke the Compose caller. History needed no invalidation fix.

| Check | Result |
| --- | --- |
| Save As RED | `ProjectStoreRevisionTest.saveAsKeepsPendingAutosaveBoundToOriginalIdentity` failed on the base flow: the native notification was absent. |
| Missing/stale context RED | Base capture returned a request with no committed context and accepted a request after its source geometry changed. |
| Mixed context RED | A standalone witness compiled with base `AudioEngine` accepted new Bass `{0.5, 0}` alongside old Vocal `{0.125, 0.25}` under the old request identity. |
| Mixed context GREEN | A semaphore-controlled replacement rejects capture after new Bass is installed while old Vocal is still present, and continues to reject until project commit exits. The first accepted capture verifies the new Bass and Vocal PCM. |
| Release host build | PASS: `-Wall -Wextra -Wpedantic -Werror -O3 -DNDEBUG -std=c++20`, build parallelism 2. |
| Targeted CTest | 154/154 PASS at `-j1` (152/152 before R1). `ctest -N`: 663 registrations, two additions and no removals from the pre-R1 661 (657 at C0a). |
| Kotlin Studio | 118/118 PASS (116/116 before R1), including both new history restore tests. |
| Android/JNI | arm64-v8a Debug `daw_engine` build and link PASS at `-j2`. The extended host JVM-to-production-JNI witness with fake Oboe passed publication, transition gating, geometry/gain history mutations, close and recreation. |
| Formatting and whitespace | Changed-line `clang-format` and `git diff --check` PASS. |
| Android HIL | NOT VERIFIED; no Android device was attached. |
| ART/device audio | NOT VERIFIED; the host witness uses a desktop JVM and fake Oboe. |
| Sanitizers | NOT VERIFIED; no sanitizer suite was run. |
| Full CI | NOT VERIFIED; only the recorded targeted checks were run. |

R1 ABA RED command (before the epoch change):

```bash
cmake --build "$host_build" --parallel 2 --target core_dsp_tests
ctest --test-dir "$host_build" -j1 --output-on-failure -R '^AudioEngineRecording.M5CaptureRejectsProvenanceFromClosedEngineAfterReopen$'
```

R1 verification commands (log redirection omitted). Set `host_build` to the
configured host Release build directory with `CORE_DSP_BUILD_TESTS=ON`, and
`ANDROID_NATIVE_BUILD_DIR` to the Gradle-configured arm64-v8a Debug Ninja directory:

```bash
cmake --build "$host_build" --parallel 2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
ctest --test-dir "$host_build" -j1 --timeout 45 --output-on-failure -R '^(AudioEngineRecording|M5RenderCoordinatorTest|M5SignalPathTest|M5RenderPreparationTest|SignalPathTest|SignalPathBusTest|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety|WavFile|WavImporter)[^.]*\.|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir "$host_build" -N
./gradlew :app:testDebugUnitTest --offline --max-workers=2 --console=plain -q --tests 'com.daw.ui.studio.*'
ninja -C "$ANDROID_NATIVE_BUILD_DIR" -j2 daw_engine
git diff -U0 -- '*.h' '*.cpp' | clang-format-diff.py -p1 -i
git diff -U0 -- '*.h' '*.cpp' | clang-format-diff.py -p1
git diff --check
```

The two new registrations are
`AudioEngineRecording.M5CaptureRejectsStaleHistoryGeometryAndSettings` and
`AudioEngineRecording.M5CaptureRejectsProvenanceFromClosedEngineAfterReopen`.
The formatting dry run emitted no diff.

### Reproduce the host JNI witness

Source: [`M5JniProjectContextWitness.cpp`](../../core-dsp/tests/witnesses/M5JniProjectContextWitness.cpp).
Run from the repository root on Linux with the Android Gradle toolchain, a JDK
with JNI headers and `libjvm` (verified with JDK 21), and a C++20 compiler.
Reuse the Release `libcore_dsp.a` and debug Kotlin classes from the checks above
when available. The empty shared library satisfies the Kotlin bridge's
`System.loadLibrary`; the witness registers the real JNI functions linked into
the executable.

```bash
jdk="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
host_build="${host_build:-build/m5-c0b-host}"
cmake -S core-dsp -B "$host_build" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
cmake --build "$host_build" --parallel 2 --target core_dsp
./gradlew :app:compileDebugKotlin --max-workers=2 --console=plain -q
kotlin_classes=app/build/tmp/kotlin-classes/debug

work=$(mktemp -d)
c++ -shared -x c++ /dev/null -o "$work/libdaw_engine.so"
c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -O1 -DAUDIO_ENGINE_HOST_TEST \
    -Iapp/src/main/cpp -Icore-dsp/include -Icore-dsp/tests/support \
    -I"$jdk/include" -I"$jdk/include/linux" \
    core-dsp/tests/witnesses/M5JniProjectContextWitness.cpp app/src/main/cpp/AudioEngine.cpp \
    "$host_build/libcore_dsp.a" -L"$jdk/lib/server" -Wl,-rpath,"$jdk/lib/server" \
    -ljvm -pthread -o "$work/m5_jni_project_context_witness"
"$work/m5_jni_project_context_witness" "$kotlin_classes" "$work"
```

The JVM witness printed
`Kotlin JVM bridge / production JNI witness passed (history and engine recreation)`.
The durable CTest regression supersedes the original standalone pre-R1 ABA witness.
