# M5-T7.3b.1-D — Stopped-Boundary Activation & Acceptance

The architect approved the narrowly scoped Bass replacement routing correction.
This handoff preserves the original RED and records the stopped-boundary
implementation and its host acceptance reconciliation below.

- Branch: `feat/m5-spec021-signal-path-integration`
- Exact base (Checkpoint C): `e24def2348c73821c31d415c839f02565480b0c3`
- Clean at entry; the remote branch and local upstream both pointed to
  `5e2cde0f90fbfcc01dee78d0aafde5843de0166d`. Ahead 5, behind 0.
- The five consecutive commits from upstream are A `fc38032`, B `1eb0fb9`,
  C0a `32e5266`, C0b `57d15f0`, and C `e24def2`.
- The R1 handoff is tracked at
  [`docs/tasks/M5-T7/HANDOFF-T7.3B-R1.md`](../tasks/M5-T7/HANDOFF-T7.3B-R1.md).

## Original blocking dependency and RED

Spec 021 §2 requires prepared Bass to replace its live contribution and preserve
Vocal, Riff, Other, wet returns, and the original M4 fallback. The accepted native
contracts currently represent Bass differently at the two ends:

1. `AudioEngine::captureM5PreparationRequestLocked` captures `TrackRole::Bass`
   for prepared PCM and requires a Bass snapshot. `onAudioReady` copies the live
   `TrackRole::Bass` to `SignalPathTrack::role`.
2. `SignalPath::process` puts all non-Vocal/non-Keys tracks, including Bass, in
   `otherBus_` (`core-dsp/src/SignalPath.cpp:408–420`). The existing `M5KeysRole`
   split only affects `TrackRole::Keys`. M5 receives that same `otherBus_`
   (`:515–518`).
3. `M5SignalPath::process` replaces its separate Bass input with prepared PCM and
   sums Other independently. Bass is therefore present twice. Relabeling the live
   track as `TrackRole::Keys` would change its M4 dry bus, eligibility for Keys
   style processing, and send ownership. That would also affect an intra-block
   fallback, which happens inside `SignalPath::process`.

`core-dsp/tests/witnesses/M5StoppedBoundaryBassRoutingWitness.cpp` exercises the
existing `SignalPath` with the descriptor role supplied by the real
`AudioEngine`. The fixture is stereo constant Bass `0.25`, center pan, unity
fader and master, 48 kHz, no inserts, no reverb, sample 0. The supplied prepared
PCM is already panned and exactly equals the predicted live Bass contribution
`0.25 × sqrt(0.5)`. Selecting M5 at a stopped prepare succeeds and adds zero
declared samples of latency. A neutral replacement should therefore equal M4.

Actual RED (exit 1): **128 samples**, expected `0.176776692`, M4 `0.176776692`,
M5 `0.353553385`, excess `0.176776692`. The witness is intentionally standalone;
it is not registered in CTest. It proves the existing routing defect, not a live
AudioEngine activation or a RED → GREEN transition.

**Original decision request (approved):** authorize a dry-bus routing change that represents
project Bass separately in the M5 graph while preserving the current M4 bus and
send assignments, including on a failed M5 block. This changes the live
SignalPath processing graph beyond lifecycle attachment. Turning off the tuned
stream to get audible M5 output would leave the prepared Bass unused and would
not validate the requested complete path.

## Native API and stopped-boundary contract

```cpp
// AudioEngine (native control thread)
static constexpr std::uint32_t kM5ConfigurationVersion = 1;
bool setM5Configuration(dsp::m5::M5SignalPathConfig, std::uint32_t version);
bool startTransport();
void stopTransport();
dsp::m5::M5RenderCoordinator::RequestResult
submitM5Preparation(dsp::m5::M5RenderIdentity identity, std::string_view projectId,
                    std::uint64_t sessionGeneration, std::uint64_t engineEpoch,
                    std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
                    std::filesystem::path cacheRoot, dsp::m5::M5RenderBudget budget = {});
bool cancelM5Preparation();
void shutdownM5Preparation();
M5PreparationStatus advanceM5Preparation();
[[nodiscard]] M5PreparationStatus m5PreparationStatus() const;

// M5RenderCoordinator (inside dsp::m5)
[[nodiscard]] const M5RenderIdentity &requestedIdentity() const noexcept;
[[nodiscard]] const PublishedBundle *requestedBundle() const noexcept;
[[nodiscard]] const M5RenderBundle *readyResources() const noexcept;
bool activateAtStoppedBoundary(const M5RenderIdentity &identity) noexcept;
bool activateConfiguration(const M5RenderIdentity &identity,
                           const M5SignalPathConfig &config) noexcept;
bool deactivateAtStoppedBoundary(bool keepRequestedReady = false) noexcept;
bool acknowledgeActiveRead(const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
bool acknowledgeActiveRead() noexcept;
bool reclaimRetired() noexcept;

// SignalPath (inside dsp)
void prepare(double sampleRate);
bool configureM5(const m5::M5SignalPathConfig &config);
void detachM5() noexcept;
void setM5BlockEnabled(bool enabled) noexcept;
[[nodiscard]] bool m5Applied() const noexcept;
[[nodiscard]] m5::M5PathStatus m5Status() const noexcept;
[[nodiscard]] std::int64_t m5LatencySamples() const noexcept;
```

- Default disabled. Publish one validated, versioned request by value using
  `dsp::m5::M5SignalPathConfig`; bind resource pointers and absolute start
  position from engine-owned state, never from the caller. Report requested,
  preparation state/Ready, selected Active identity and generation, declared
  latency, actual block result and fallback reason separately. No JNI API is
  required. `m5Applied()` still describes topology attachment. `SignalPath`
  records the result of `M5SignalPath::processInterleaved()` for each rendered
  chunk; the engine publishes it through a lock-free atomic.
- `startTransport()` selects the graph. `advanceM5Preparation()` publishes
  preparation only. `M5PreparationStatus::requested` is a sanitized config
  value or empty; `state` describes preparation (including Pending/Rendering
  and ResourceLimited); `ready` and `active` are separate optional metadata
  copies carrying identity, generation, stream masks and range. `selection`
  reports the stopped-boundary result; `blockResult` is empty before rendering
  and thereafter reports the last chunk, including fallback. Declared latency
  describes the attached topology. Effective latency is zero until a successful
  M5 chunk and whenever that output is no longer live or its last chunk fell
  back.
- Serialize output lifecycle with a non-RT transition lock. Close output
  admission, call `requestStop()` and `close()` without `controlMutex_`, and
  then drain admitted readers before touching borrowed state. The stream-owned
  proxy's handshake covers the entire SignalPath access, including telemetry.
  The existing `audioReaders_` counter still protects timeline PCM during
  ordinary M4 clip edits. The fake device can deliberately return from
  stop/close with an admitted reader still running to test the engine barrier.
- With the boundary established, prepare outside `controlMutex_`, then under
  that mutex re-fetch `requestedBundle()` and `readyResources()`, validate
  project ID/key, session and engine epoch, source/settings revisions, identity
  and render generation, 48 kHz, required typed streams, compatibility and
  available playback window. During non-RT window service and DSP configuration
  the stream and preparation operation locks keep Ready owned and exclude
  edits; the control lock is released. The engine refetches and validates the
  bundle again under the control lock. The final successful
  configuration/ownership commit under `controlMutex_`, before output start,
  is the linearization point. `prepare()` recreates and disables the
  M5 path; every restart that prepares must reconfigure after preparation.
- An incompatible edit, project transition, replacement request, disable,
  shutdown or destruction must stop and drain active output before publishing
  incompatible state. Then detach before releasing the coordinator's Active
  ownership. Do not automatically restart. Use the existing stopped transport
  position. Ordinary compatible stop/start can retain the same coordinator entry;
  revalidate it before rebinding. No replacement of a running graph.
- Rollback at the same closed boundary: revoke eligibility, detach, restore
  complete M4, reconcile coordinator state, preserve newer Ready or
  ResourceLimited where applicable, and report the actual fallback. Worker
  acknowledgement is separate. Active/Retiring reservations must remain charged
  until detached and acknowledged, with file-backed destruction outside
  `controlMutex_` and serialized against reuse of the reservation.

Lock order is `m5OperationMutex_` → `streamOperationMutex_` → `controlMutex_`
→ worker mutex where required. Both transport start entry points take the
operation locks; edits take the stream lock before the control lock. The pump
takes the preparation lock before the control lock. A callback needs none of
these locks. A reader increments the proxy count before reading the engine
pointer; in sequentially consistent order, a reader that saw the published
pointer incremented before revocation. A post-revocation reader cannot enter
the engine. Seeing zero after revocation therefore proves the admitted readers
have finished, independently of Oboe's stop/close semantics.

In `selectM5Locked`, successful `activateConfiguration` following
`activateAtStoppedBoundary`, under `controlMutex_`, commits the new topology.
Status readers see both steps together, and admission opens afterward. An
incompatible edit takes the same stream lock and drains and detaches before
publishing the new state. `invalidateRequested()` refuses Active entries;
`releaseEntry()` also refuses an outstanding retiring callback borrow or an
unfinished worker. A worker stop can drop its input pins but cannot drop the
bundle owned by the selected graph. `detachM5Locked()` clears the DSP views
before coordinator deactivation; the engine supplies the reader barrier
through that stopped-boundary operation rather than a call from the callback.

An unsuccessful selection stays in M4 or detaches the tentative graph before
starting M4. If device start itself fails, `startPreparedOutputLocked()`
revokes admission, closes and drains before `openTransportOutputLocked()`
detaches; a still-current bundle returns to Ready. A newer Ready or
ResourceLimited state is left intact by coordinator deactivation. Active
invalidation stops transport, preserves its stopped position, and leaves
restart to the caller. Shutdown stops and detaches Active, revokes the
request, marks Shutdown, joins the worker outside `controlMutex_`, then drains
worker events. The destructor runs that shutdown and finally revokes, closes
and drains any remaining recording or M4 output before members are destroyed.

## Approved Bass routing correction

- M4 keeps its original per-track processing, buses, summation order, sends,
  reverb and master path. The M5-only Other bus omits project Bass. Live project
  Bass and Keys-Bass feed the existing M5 Bass input, Keys-Riff feeds Riff, and
  the Vocal bus is shared. A prepared Bass stream replaces the M5 Bass input
  exactly once. The live engine classifies Keys as Riff.
- M5 commits only on a successful chunk. Ordinary post-fader sends remain
  owned by M4 reverb except a Keys send when a compatible rendered KeysTail
  owns it. A failed read (including a tail failure after Bass succeeds) uses
  original M4 dry and wet data and advances stateful M4 inserts/reverb once.
- Routing witness **GREEN**: 128 samples, expected/M4/M5 `0.176776692`,
  maximum difference `0` (threshold `2e-6`). Routing tests check independent
  sample expectations for neutral/non-neutral Bass, unrelated Other, Keys/Riff
  and Vocal, and an M4 reverb reference for repeated success and tail failure.
- Scratch: one additional `std::vector<float>` of `2 × 4096` samples,
  **32,768 payload bytes** (plus the vector object and allocator overhead).
  `SignalPath::prepare()` allocates it before callback admission. This fixed
  engine allocation is outside the coordinator's 224 MiB render budget; it
  increases the combined theoretical payload ceiling by 32 KiB. No additional
  render entry, PCM copy or source pin is introduced by stopped activation.

## Implementation notes

- Each Oboe stream owns a callback proxy. An output proxy opens admission only
  after configuration and before `requestStart()`. Revocation and the reader
  count are sequentially consistent; an admitted callback must be announced
  before revocation, and each callback releases its announcement after all
  DSP and telemetry. The control thread stops/closes and drains with
  `controlMutex_` released. Late entries stop at the proxy even if the device
  has returned from close or the engine has been destroyed.
- `setM5Configuration` accepts versioned native topology settings and discards
  caller-supplied resource bindings. `startTransport()` selects after
  `SignalPath::prepare()`; recording and reference-tone playback use M4.
  Selection failure leaves complete M4. A compatible stop returns the same
  entry to Ready, while edits, replacement, cancellation and shutdown revoke
  incompatible preparation. Explicit disable revokes the requested topology
  and can retain compatible Ready resources for a later opt-in.
- The stopped boundary primes a resident window using existing prefetch.
  Playback outside resident pages falls back to M4; ongoing prefetch, seek and
  PDC remain deferred. Requested config, Ready and Active metadata, selection,
  last rendered chunk status and declared/effective latency are separate.

**Analytical retention** (`M5RenderWorker::Events`, `M5RenderCoordinator`
default capacity and admission, `AudioEngine::submitM5Preparation`):

| Ownership | Bound |
| --- | --- |
| Executing / pending worker requests | 1 / 1 |
| Coordinator entries, including cancelled work awaiting stop | 2 total |
| Published current Ready / Active / Retiring | ≤1 / ≤1 / ≤1, sharing the two entries; D's engine uses no overlapping callback generations and no Retiring slot on restart |
| Completion / stop-event storage | 32 records each |
| Distinct retained capture generations | ≤3, including one provisional capture |
| Source PCM pinning (separate from derived reservations) | ≤64 MiB per capture, ≤192 MiB for three disjoint generations |
| Worker working / derived PCM / timeline and index | 128 / 64 / 32 MiB aggregate category limits |
| Derived aggregate / cache | 224 MiB / 1 GiB |
| Added SignalPath payload | One 32 KiB M5-only Other scratch buffer, plus vector metadata/allocator overhead and one status field |

Activation changes ownership of the already charged Ready entry in place.
Temporary config values and bounded resident-window service use that same
entry; they add no retained generation. A compatible stop moves it back to
Ready. Replacement can hold a provisional source capture under the existing
three-generation rule; it drains and detaches old Active, then destroys any
reclamation batch outside `controlMutex_` while admission remains serialized
by `m5OperationMutex_`. No replacement is admitted against resources that
still occupy its released reservation. Callback reads use existing resident
pages. `SignalPath::prepare()` already allocated the fixed M5 DSP object at C;
configuration reuses it. There is no extra DSP graph allocation per selection.

**Measured evidence:** the prior preparation allocator witness measured
8,903,622 peak bytes against 10,429,184 reserved in its worker-workspace
case. That is historical preparation evidence, rather than an engine RSS
measurement; D process peak RSS and full aggregate memory remain **NOT VERIFIED**.
The D lifetime and callback allocation tests exercise the
actual selected engine graph; they check retained cache ownership and
callback C++ allocation/free counts, respectively.

## Independent M4 live parity — PASS before and after D

The supplied `/tmp/opencode/t72-baseline/old.pcm` is the direct-DSP witness
accepted for `b260ea120e5cdf8fee57831a167b62c1b6b933d4`, not an AudioEngine
capture. All 55 archived headers match the Git blobs at that SHA. Relinking
the archived `probe.cpp` against `build/m5-t5/baseline-release/libcore_dsp.a`
regenerates the accepted `old.pcm` byte for byte (SHA-256
`e3a0736956a35e17bac9aa8824e04ee2573e23551d5808373bc4301d7d90e061`).
For an identical live comparison, the live witness was built with the
historical `AudioEngine.cpp`/`.h` from that same SHA and this verified historical
library, then with the current engine and library. The fake Oboe/log headers
are byte-identical across the two SHAs. No branch, clone, or worktree was created.

The same stereo PCM16 fixture (48 kHz, 24,000 frames) was passed to both engines:
SHA-256 `af5492baa011d39e389871a29538e769b095456f3fe10344277ebada1704378a`.
The driver uses four tracks with differing clip start/trim/length, pan, fader and
send, channel EQ, style EQ/static carve, style/mute/solo transitions, dry,
ordinary reverb and SmartReverb cases, master gain/limiter and tail drain.
Each case starts at sample 73, with 160 blocks of 256 stereo frames.

| Measure | Historical live | Current live (M5 disabled) |
| --- | ---: | ---: |
| Interleaved samples | 245,760 | 245,760 |
| Peak absolute amplitude | 0.909931123 | 0.909931123 |
| NaN/Inf | 0 | 0 |
| Maximum absolute difference | | **0** (threshold `2e-6`) |

The historical, pre-change candidate, post-routing candidate and D candidate
all have SHA-256
`873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01`.
For each candidate, `maxAbs` against the independent historical capture was 0,
with the same alignment, sample count, peak and fixture. The final comparison
used `live-d-final.pcm`, captured after the last production routing and
activation changes, including the build with the final host barrier hook.
Reconciliation changed only the audio test and this handoff afterward.

## Live AudioEngine RED → GREEN

The Release tests use real `AudioEngine`, typed worker resources and fake Oboe.
The audio fixture uses 64 frames of stereo `0.25` on both Bass and Vocal,
starting at project sample 10, with center pan and unity gain. Both runs use
the same clips and start position. M5 uses the neutral prepared Bass stream
(no modulation/harmonic timeline), default enabled Glue at 48 kHz, no Keys
tail, no reverb send and unity master gain.

The routing reference starts from the analytical center-panned per-channel
sum `2 × 0.25 / sqrt(2)`. It feeds exactly those 64 stereo frames into a
fresh standalone `dsp::m5::Glue` with the same explicit configuration, using
neither AudioEngine, SignalPath, rendered PCM nor captured M4 as reference
input. This checks the integrated topology and Glue contribution against the
standalone DSP kernel. M4 must equal the analytical sum; each interleaved
M5 sample must equal its same-frame/channel Glue reference within `2e-6`,
including the start transient, with all actual and expected values finite. No
sample shifting, gain fitting or cropping is used. The reference also declares
47 samples of latency; the engine reports it effective only after rendering.

| Witness | RED (isolated negative control) | GREEN (D) |
| --- | --- | --- |
| `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency` | Disabled block processing after selection, leaving Active metadata intact: exit 1, `maxAbs(M5−M4)=0` and no effective latency | 128 finite samples; M4 peak `0.353553`, M5 peak `0.530421`, `maxAbs(M5−M4)=0.367757`, `maxAbs(M5−reference)=0`; 47 samples of effective latency |
| `InFlightCallbackPinsActiveBundleEvenWhenCloseReturns` | Bypassed engine output reader drain: editor completed, Active disappeared and the cache emptied while the callback was parked. The process then terminated with SIGSEGV when the reader resumed. | At the drain barrier, fake Oboe had stopped, Active and the cache still existed, and a late callback returned Stop with silence. The admitted callback rendered nonzero PCM; only after it exited could the edit detach and reclaim. |
| `CallbackDoesNotAllocateOrFreeCppObjects` | — | Zero C++ allocations and frees across a successful chunk and a fallback chunk. |

The negative controls were compiled from a temporary copy of `AudioEngine.cpp`
and linked with the same test objects and DSP library. They changed only the
selected behavior: `setM5BlockEnabled(false)` after selection for the PCM
control, or an early return from output `StreamCallback::drain()` for the
lifetime control. Production sources contain neither bypass. Raw logs and PCM
metadata are in `/tmp/opencode/m5-d-witness/{audio-red.log,lifetime-red.log,green.xml,reference-green.xml}`.

To reproduce the negative controls from the current tree, run from the repo
root after the host build (the lifetime control intentionally permits a
use-after-free in the isolated test process):

```bash
ulimit -c 0
python3 - <<'PY'
import os, re, shlex, subprocess
from pathlib import Path

build = Path('/tmp/opencode/m5-r1-build')
work = Path('/tmp/opencode/m5-d-witness')
target = build / 'CMakeFiles/core_dsp_tests.dir'
source = '#include <cstdlib>\n' + Path('app/src/main/cpp/AudioEngine.cpp').read_text()
for line, bypass in (
    ('    void drain(bool output = false) const noexcept {',
     '        if (output && std::getenv("M5_D_BYPASS_DRAIN"))\n            return;'),
    ('            m5DeclaredLatency_ = signalPath_.m5LatencySamples();',
     '            if (std::getenv("M5_D_BYPASS_PROCESSING"))\n'
     '                signalPath_.setM5BlockEnabled(false);'),
):
    assert source.count(line) == 1
    source = source.replace(line, line + '\n' + bypass)
mutant = work / 'AudioEngine-negative.cpp'
obj = work / 'AudioEngine-negative.o'
exe = work / 'core_dsp_tests-negative'
mutant.write_text(source)
make_flags = (target / 'flags.make').read_text()
flags = []
for name in ('CXX_FLAGS', 'CXX_DEFINES', 'CXX_INCLUDES'):
    flags.extend(shlex.split(re.search(r'^' + name + r' = (.*)$', make_flags, re.M)[1]))
subprocess.run(['/usr/bin/c++', *flags, '-c', mutant, '-o', obj], check=True)
link = shlex.split((target / 'link.txt').read_text())
link[next(i for i, arg in enumerate(link) if arg.endswith('/AudioEngine.cpp.o'))] = str(obj)
link[link.index('-o') + 1] = str(exe)
subprocess.run(link, cwd=build, check=True)
for bypass, test in (
    ('PROCESSING', 'NonzeroPcmDiffersFromM4AndReportsEffectiveLatency'),
    ('DRAIN', 'InFlightCallbackPinsActiveBundleEvenWhenCloseReturns'),
):
    result = subprocess.run([exe, f'--gtest_filter=AudioEngineM5StoppedBoundary.{test}'],
                            env=dict(os.environ, **{f'M5_D_BYPASS_{bypass}': '1'}),
                            timeout=20, capture_output=True, text=True)
    print(result.stdout, result.stderr, f'exit={result.returncode}')
    assert result.returncode != 0 and 'Failure' in result.stdout
PY
```

## Real-time audit relative to Checkpoint C

Exact added lines in `AudioEngine::onAudioReady`, immediately after
`signalPath_.process(...)` (`setM5ProjectSample(currentPlayhead)` above it
already exists at C):

```diff
+            if (signalPath_.m5Applied())
+                m5LastBlock_.store(static_cast<int>(signalPath_.m5Status()),
+                                   std::memory_order_relaxed);
```

`m5Applied()` gates reporting to the selected graph; `m5Status()` reads the
actual chunk outcome from the same audio thread; the relaxed atomic `int`
publishes one independent telemetry value. It does not publish resource
ownership or protect DSP state. The stream-owned data callback proxy adds
lock-free reader count increment/decrement and pointer load, one null check
and a call through a borrowed pointer. Rejected stereo float output is filled
with zeros and returns Stop. `drain()` is a control-thread wait only.

The reachable routing changes clear and sum preallocated scratch, store a
chunk status and use the C DSP path. The new live PCM binding constructs a
stack resident-page reader; PCM and timeline consumers use bounded page
lookups, lock-free page pins and memory copies (`M5ResidentReader.cpp`,
`M5PagePool.h`), with no file access or refcounted ownership. No added callback
heap allocation/free, mutex, wait, file/network I/O, JNI, syscall, logging,
HandleRegistry lookup, `shared_ptr` ownership operation, worker/coordinator
lifecycle call, resource reclamation or stream lifecycle call was found.
`CallbackDoesNotAllocateOrFreeCppObjects` measured zero C++ allocations and
frees on successful and fallback live chunks. Targeted harmonic, Glue and
KeysTail RT checks cover their named C/C++ allocation paths. Host source and
instrumentation do not establish sanitizer or device RT acceptance.

## Verification commands

```bash
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 25 --output-on-failure -R '^(AudioEngine|Active/AudioEngineM5ActiveInvalidation|M5SignalPathTest|M5RenderCoordinatorTest|M5RenderPreparationTest|SignalPath|LiveExportParity|StylePresetTransaction|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety|WavFile|WavImporter)|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 20 --repeat until-fail:25 --output-on-failure -R '^(AudioEngineM5StoppedBoundary|Active/AudioEngineM5ActiveInvalidation|M5SignalPathTest\.ProjectBass)'
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 20 --output-on-failure -R '^AudioEngineM5StoppedBoundary\.NonzeroPcmDiffersFromM4AndReportsEffectiveLatency$'
/tmp/opencode/m5-r1-build/core_dsp_tests --gtest_filter=AudioEngineM5StoppedBoundary.NonzeroPcmDiffersFromM4AndReportsEffectiveLatency --gtest_repeat=25 --gtest_output=xml:/tmp/opencode/m5-d-witness/reference-green.xml
ctest --test-dir /tmp/opencode/m5-r1-build -N
git diff --unified=0  # Pass each changed C++ range to clang-format --dry-run --Werror --lines=start:end <file>.
"$HOME/.local/bin/clang-format" --dry-run --Werror core-dsp/tests/witnesses/M5StoppedBoundary{BassRouting,M4Parity}Witness.cpp
git diff --check
```

Before D, Release `-Werror` and **173/173** targeted cases passed, and **20**
existing lifecycle and worker-barrier cases passed 100 repetitions each.
The D Release `-Werror` build and **225/225** targeted CTests passed. All **32**
new cases (30 real-engine/fake-Oboe integration cases and two SignalPath routing
regressions) passed 25 consecutive repetitions each (**800** passes).
The final change to the PCM assertion was recompiled with the same Release
`-Werror` flags; the one affected CTest and all 25 repeats of that strengthened
case passed. By name, the D target includes all **173** prior target cases.
Comparing discovered names against C confirms **682 → 714**, with **32**
additions, **0** removals and **0** renames. The changed
lines and standalone witnesses pass clang-format; `git diff --check` passes.
The production AudioEngine translation unit also passed a host syntax check
against the real Oboe 1.9.3 headers without `AUDIO_ENGINE_HOST_TEST`.
See `/tmp/opencode/m5-d-build-final.log`, `/tmp/opencode/m5-d-tests-final.log`
and `/tmp/opencode/m5-d-repeat-final.log` for the candidate runs,
`/tmp/opencode/m5-d-acceptance-{build,reference}.log` for the witness refresh, and
`/tmp/opencode/m5-d-registrations.log` for its CTest inventory.

Witness commands (run from repo root; `historical` contains `git show` copies of
`AudioEngine.cpp`, `AudioEngine.h`, and the historical fake Oboe/log headers
in the same relative directories; build flags applied to all witnesses):

```bash
w=/tmp/opencode/m5-d-witness
b=/tmp/opencode/m5-r1-build
archive=/tmp/opencode/t72-baseline
historical=$w/historical
sha=b260ea120e5cdf8fee57831a167b62c1b6b933d4
mkdir -p "$w"
for file in app/src/main/cpp/AudioEngine.{cpp,h} core-dsp/tests/support/oboe/{AudioStreamBuilder,Oboe}.h core-dsp/tests/support/android/log.h; do
    mkdir -p "$historical/$(dirname "$file")"
    git show "$sha:$file" > "$historical/$file"
done
flags=(-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror)
lib=build/m5-t5/baseline-release/libcore_dsp.a
c++ "${flags[@]}" -I"$archive/core-dsp/include" "$archive/probe.cpp" "$lib" -o "$w/relinked-probe"
"$w/relinked-probe" > "$w/relinked.pcm"
cmp "$w/relinked.pcm" "$archive/old.pcm"
c++ "${flags[@]}" -Icore-dsp/include core-dsp/tests/witnesses/M5StoppedBoundaryBassRoutingWitness.cpp "$b/libcore_dsp.a" -pthread -o "$w/bass"
"$w/bass"  # Exit 1 at the base; exit 0 with the routing correction.
source=core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp
c++ "${flags[@]}" -I"$historical/app/src/main/cpp" -I"$historical/core-dsp/tests/support" -I"$archive/core-dsp/include" "$source" "$historical/app/src/main/cpp/AudioEngine.cpp" "$lib" -pthread -o "$w/live-historical"
c++ "${flags[@]}" -DAUDIO_ENGINE_HOST_TEST -Iapp/src/main/cpp -Icore-dsp/tests/support -Icore-dsp/include "$source" "$b/CMakeFiles/core_dsp_tests.dir$PWD/app/src/main/cpp/AudioEngine.cpp.o" "$b/libcore_dsp.a" -pthread -o "$w/live-candidate"
python3 - "$w/fixture.wav" <<'PY'
import struct, sys, wave
with wave.open(sys.argv[1], 'wb') as f:
    f.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
    f.writeframes(b''.join(struct.pack('<hh', (n*1237%28001)-14000, (n*701%16001)-8000) for n in range(24000)))
PY
"$w/live-historical" "$w/fixture.wav" > "$w/live-historical.pcm"
"$w/live-candidate" "$w/fixture.wav" > "$w/live-candidate.pcm"
python3 - "$w" <<'PY'
import hashlib, math, pathlib, struct, sys
root = pathlib.Path(sys.argv[1]); arrays = []
for name in ['fixture.wav', 'live-historical.pcm', 'live-candidate.pcm']:
    data = (root / name).read_bytes()
    print(name, hashlib.sha256(data).hexdigest())
    if name.endswith('.pcm'):
        samples = [f for (f,) in struct.iter_unpack('<f', data)]
        assert len(samples) == 245760 and all(map(math.isfinite, samples))
        print(f'samples={len(samples)} peak={max(map(abs, samples)):.9g}')
        arrays.append(samples)
error = max(abs(a-b) for a,b in zip(*arrays))
print(f'maxAbs={error:.9g}')
assert error <= 2e-6
PY
```

The original Bass RED can also be reproduced using C's `SignalPath` source
and header with the same unchanged DSP components:

```bash
base=e24def2348c73821c31d415c839f02565480b0c3
mkdir -p "$w/c-base/include/dsp"
git show "$base:core-dsp/include/dsp/SignalPath.h" > "$w/c-base/include/dsp/SignalPath.h"
git show "$base:core-dsp/src/SignalPath.cpp" > "$w/c-base/SignalPath.cpp"
c++ "${flags[@]}" -I"$w/c-base/include" -Icore-dsp/include \
    core-dsp/tests/witnesses/M5StoppedBoundaryBassRoutingWitness.cpp \
    "$w/c-base/SignalPath.cpp" "$b/libcore_dsp.a" -pthread -o "$w/bass-c-reconciled"
"$w/bass-c-reconciled"  # Expected exit 1, excess live Bass in M5.
"$w/bass"               # Expected exit 0, neutral replacement.
```

## Acceptance disposition

In the tables, unqualified test names are in `AudioEngineM5StoppedBoundary`.
`Edit/<case>` means
`Active/AudioEngineM5ActiveInvalidation.DetachesBeforePublishingChangeAndNeverHotReplaces/<case>`.

| ID | Criterion | Result | Exact evidence |
| --- | --- | --- | --- |
| D-01 | M5 disabled by default | PASS | `DefaultDisabledEvenWithReadyResources`: running PCM equals default M4 with Ready present; no Active. |
| D-02 | Coherent requested configuration | PASS | `setM5Configuration` validates version/rate, strips caller bindings, assigns one value under the control lock; `IncompatibleConfigurationVersionAndRateAreRejected`, `ReadyPublicationDoesNotInterceptRunningM4`, `Edit/Disable`. |
| D-03 | Proven callback quiescence | PASS | `StreamCallback::Read`/`revoke`/`drain`, `closeOutputStream`; `InFlightCallbackPinsActiveBundleEvenWhenCloseReturns` and `StoppedStartPublishesActiveBeforeFirstBlock`. |
| D-04 | Freshness immediately before activation | PASS | `selectM5Locked` final identity/generation/owner and context recheck; `ReadyInvalidatedBeforeStartCannotBecomeActive`, `CommitSerializesWithACompetingSettingsEdit`, `AudioEngineM5Lifecycle.InvalidAndForeignProvenanceCannotAdmit`. |
| D-05 | Complete compatible bundle activation | PASS | `CompleteTypedStreamsBindToOneGeneration`, `MissingStreamKeepsCompleteM4`, `PendingBundleCannotActivate`, `IncompatibleOutputRateCannotActivate`, `IncompatibleAlgorithmCannotBindReady`; exact typed masks and generation checks in `selectM5Locked`. |
| D-06 | Actual M5 PCM | PASS | `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency`: live output matches the analytical-input Glue reference, max error 0. |
| D-07 | Borrowed-resource lifetime | PASS | `InFlightCallbackPinsActiveBundleEvenWhenCloseReturns`, both RED and GREEN; `M5RenderCoordinatorTest.G_ActivationRetiresOnlyAfterGenerationSpecificAcknowledgement`, `LateWorkerStopReleasesRetiringSlotForReuse` (same suite). |
| D-08 | Activation rollback | PASS | `InvalidDspConfigurationRollsBackWithoutPartialActive`, `FailedDeviceStartReturnsBundleToReady`, `ResourceLimitKeepsM4`, `M5RenderCoordinatorTest.StoppedDeactivationLeavesNewerReadyBundleIntact`; routing fallback reference below. |
| D-09 | Safe active invalidation | PASS | All ten `Edit/*` cases, `DestructionRevokesCallbacksOwnedByOldStream` and `InFlightCallbackPinsActiveBundleEvenWhenCloseReturns`; edits drain/detach before publication. |
| D-10 | Reconfigure after prepare | PASS | `CompatibleRestartRebindsSameGenerationAfterPrepare` compares PCM and generation over three re-prepares; `prepareTransportOutputLocked` precedes `selectM5Locked`. |
| D-11 | Correct effective status and latency | PASS | `StoppedStartPublishesActiveBeforeFirstBlock`, `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency`, `BlockOutsidePreparedRangeUsesFullM4AndZeroEffectiveLatency`. |
| D-12 | RT contract | PASS (host) | Exact callback diff, proxy and resident-reader audit above; `CallbackDoesNotAllocateOrFreeCppObjects` plus targeted RT instrumentation. |
| D-13 | Resource budgets | PASS (analytical admission) | `M5RenderCoordinatorTest.F_CategoryAndAggregateBudgetsRejectWithoutPartialAdmission`, `AudioEngineM5Lifecycle.ReplacementsBoundPendingAndActiveSnapshotRetention`, `ResourceLimitKeepsM4`, plus in-place Ready↔Active ownership audit. |
| D-14 | Independent M4 PCM parity | PASS | Historical `b260ea12` live witness versus final D: 245,760 finite samples, bit-identical (`maxAbs=0 ≤ 2e-6`). |
| D-15 | Preserve prior regressions | PASS (targeted) | All 173 named C target cases still pass: e.g. `M5RenderCoordinatorTest.H_WorkerHasOnePendingSlotAndCooperativeStopBarrier`, `AudioEngineRecording.M5PreparationRejectsMixedSnapshotAndPublishesValidRequest`, `AudioEngineRecording.PublishedPcmIsolatedFromRetainedWritableAlias`, `AudioEngineRecording.M5CaptureRejectsProvenanceFromClosedEngineAfterReopen`, `AudioEngineM5Lifecycle.LateReadyCannotReplaceAdmissionResourceLimited`. All 682 registrations preserved. |

### Original integration scenarios

| # | Scenario | Disposition and evidence |
| --- | --- | --- |
| 1 | Default-disabled M4 | PASS — `DefaultDisabledEvenWithReadyResources`. |
| 2 | Ready while playing | PASS — `ReadyPublicationDoesNotInterceptRunningM4`. |
| 3 | Complete stopped activation | PASS — `CompleteTypedStreamsBindToOneGeneration`; `StoppedStartPublishesActiveBeforeFirstBlock`. |
| 4 | Defer activation while callback access remains possible | PASS — the parked-reader test `InFlightCallbackPinsActiveBundleEvenWhenCloseReturns` proves the close/drain barrier; `prepareTransportOutputLocked` uses that same barrier before selection, serialized by the stream operation lock. |
| 5 | Unsupported rate preserves M4 behavior | PASS — `IncompatibleConfigurationVersionAndRateAreRejected` leaves native M5 off; `IncompatibleOutputRateCannotActivate` and `AudioEngineRecording.ActualOutputRateMismatchRejectsMonitorAndPlayback` retain the existing M4 device mismatch rejection. |
| 6 | Missing required stream | PASS — `MissingStreamKeepsCompleteM4`, with M4 PCM. |
| 7 | Reject stale identity/revision/generation | PASS — `ReadyInvalidatedBeforeStartCannotBecomeActive`; `M5RenderCoordinatorTest.C_StaleGenerationCannotCompleteReusedIdentity`; final revalidation in `selectM5Locked`. |
| 8 | Reject foreign engine epoch | PASS — `AudioEngineM5Lifecycle.InvalidAndForeignProvenanceCannotAdmit`; `matchesM5ContextLocked` also validates the epoch at selection. |
| 9 | Mutation between Ready acquisition and commit | PASS — `CommitSerializesWithACompetingSettingsEdit`; the edit serializes after the transaction, detaches before publishing, and restart cannot select the stale bundle. |
| 10 | Actual M5-dependent PCM | PASS — `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency`, standalone Glue reference above. |
| 11 | Roll back to complete M4 | PASS — `InvalidDspConfigurationRollsBackWithoutPartialActive`, `FailedDeviceStartReturnsBundleToReady`, `BlockOutsidePreparedRangeUsesFullM4AndZeroEffectiveLatency` and the wet fallback reference below. |
| 12 | Stop/start topology and ownership | PASS — `CompatibleRestartRebindsSameGenerationAfterPrepare`; `Edit/ReplaceRequest` selects the replacement only on restart. |
| 13 | Repeated prepare requires rebind | PASS — `CompatibleRestartRebindsSameGenerationAfterPrepare`: three consecutive restarts reproduce the first M5 block. |
| 14 | Explicit disable and restore M4 | PASS — `Edit/Disable`; `setM5Configuration` clears requested topology and the stopped restart takes the default path. |
| 15 | Active source mutation | PASS — `Edit/Geometry`, `Edit/Role`, and parked PCM read versus clip clear. |
| 16 | Active settings mutation | PASS — `Edit/Gain` and `CommitSerializesWithACompetingSettingsEdit`. |
| 17 | Active project replacement | PASS — `Edit/ReplaceProject` and `Edit/BeginUpdate`. |
| 18 | Active project close | PASS — `Edit/CloseProject`. |
| 19 | Request replacement cannot reclaim a callback borrow | PASS — `Edit/ReplaceRequest`; `submitM5Preparation` uses the same tested drain and detach barrier before invalidation/admission. |
| 20 | Shutdown cannot reclaim a callback borrow | PASS — `Edit/Shutdown`, parked-reader barrier and `AudioEngineM5Lifecycle.ShutdownCancelsCurrentActiveAndJoins`; shutdown drains Active before worker stop. |
| 21 | Destruction with M5 Active | PASS — `DestructionRevokesCallbacksOwnedByOldStream`: cache reclaimed, stale stream data and error entry points cannot access destroyed engine. |
| 22 | ResourceLimited fallback | PASS — `ResourceLimitKeepsM4`, `AudioEngineM5Lifecycle.LateReadyCannotReplaceAdmissionResourceLimited`. |
| 23 | Effective status and latency | PASS — pre-first-block, successful Glue and range-fallback cases in D-11. |
| 24 | Repeated activation/deactivation does not accumulate generations | PASS — same-generation checks through three restarts in `CompatibleRestartRebindsSameGenerationAfterPrepare`, in-place coordinator transition and C's retention test in D-13. |
| 25 | Earlier A/B/C0a/C0b/C regressions | PASS — D-15 named evidence and name-by-name C target containment. |

### Authorized Bass routing scenarios

| Scenario | Disposition and evidence |
| --- | --- |
| Neutral replacement removes duplication | PASS — standalone Bass witness RED `0.353553385` versus M4 `0.176776692`; GREEN all `0.176776692`, 128 samples, zero error. |
| Non-neutral replacement and unrelated tracks remain audible | PASS — `M5SignalPathTest.ProjectBassReplacementPreservesEveryOtherDryRole`, analytical PCM for Bass only, Bass/Other, and all four dry roles including Riff and Vocal. |
| Successful wet ownership | PASS — `M5SignalPathTest.ProjectBassAndWetOwnershipCommitOnlyOnSuccessfulBlock`, successful chunks compared to the M4 reverb reference with only Keys send removed, plus prepared KeysTail. |
| Failed block preserves full dry/wet/master path, no partial leak | PASS — same test alternates successful and forced Missing/Stale/Invalid/Unavailable tail reads after Bass read, compares entire PCM against M4 with original sends on failure. `SignalPath::process` computes track DSP once before branching; reverb and limiter execute in only the successful or fallback branch. |

### Remaining gates

| Gate | Remaining obligation |
| --- | --- |
| T7.3b.1 Integration Gate | Full regression, ASan+UBSan, TSan, Android build/runtime and device HIL are **NOT VERIFIED** for D. Obtain required evidence on the exact integration candidate and architect acceptance before advancement. |
| T7.3b.2 | Running-playback replacement and safe retirement during live transitions. |
| T7.3b.3 | Seek/window readiness, transport reconstruction and PDC/latency alignment. |
| T7.3c | Production JNI/Kotlin/UI configuration and cache-root wiring. |
| T7.4 | Aggregate memory measurement against 224 MiB, repair of missing witness metrics artifact, and final aggregate CI verification. |

T7.3b.1 integration, full live/export parity and PDC acceptance remain open.
