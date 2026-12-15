# M5-T7.3b.3-R1 — Failure classification and coordinate safety

## Baseline and independent findings

The clean source branch `feat/m5-spec021-signal-path-integration` and its
remote both pointed to `5a4864502761853bb6f3a84add267477d3edd101` (tree
`ea1d5920e2c0f596408807670c9f119b3959e55d`). The integration target
`origin/feat/m5-adaptive-acoustics` and remote were
`74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`; its local checkout ref was
behind at `d573091`. Local and remote main were
`8e4b0454335d7c4005952a02d694ab482914a09b`. The pre-edit Release manifest
listed 766 registrations.

P1: the independent Glue probe (48 kHz, resident `[0,512)`, 64-frame blocks)
processed project sample 0 with one successful read and 47 frames of latency.
The next call at `INT64_MAX` returned `Invalid` in coordinate preflight before
any resource access. `SignalPath` used that result to latch complete M4, so
returning to sample 64 still produced `Invalid`, zero effective latency and
no further reads. The probe exited 1; I04 and I16 failed and the B02
classification was contradicted. The running seek command could publish
exactly this coordinate. P3: the W06 sticky-range diagnostic reused the
reference peak as the candidate peak and printed a constant non-finite count.

## Coordinate and status contracts

- Project samples are nonnegative signed 64-bit frame indices. A nonempty
  half-open interval requires `frames <= INT64_MAX - start`; an exclusive
  end exactly equal to `INT64_MAX` is valid. `INT64_MAX` is the exhausted
  cursor, never a seek target. There is no duration cap below this boundary.
  JNI already rejects negative values; the C++ API retains its existing
  negative-to-zero normalization. Rewind remains a seek to zero.
- The seek rejection precedes the competing-transport intent and both
  control locks. It cannot replace a pending target, change a stopped
  cursor, invalidate alignment or spectrum, or request or consume a reset.
  Valid running seeks and rewind still reset when consumed; valid stopped
  seeks still request a reset, and close can consume a pending valid seek.
- The old callback's chunk-end arithmetic was already saturating, as were
  the spectrum stamps and the metronome's frame span. The defect was a
  mismatch: the graph and spectrum were given the original device length
  after the project end was capped. Now only the representable prefix enters
  the project graph, with the remaining device output silent apart from
  independent audition audio. With no project frames, there is no project
  graph tick. A valid seek away from the exhausted cursor uses the same
  reset boundary as any other seek.
- On an enabled `SignalPath`, a malformed nonempty block writes silence to
  the bounded output span and returns before touching graph state, status,
  the resource readers, or the latch. The supplied coordinate consumes no
  interval; the caller may retry at the correct coordinate. An actual seek
  across project time uses an explicit reset. Existing zero-frame,
  oversized-buffer clamping, disabled and gated behavior stays intact.
  Tap and meter observations still describe the last processed block.
- The lower-level `M5PathStatus::Invalid` still represents bad preparation
  (unsupported rate or DSP configuration), invalid prepared stream metadata,
  invalid process arguments (block shape/coordinate or null buffers),
  corrupt controls, or an invalid prepared PCM reader result. In production
  the PCM reader maps resident cache `Invalid` to PCM `Invalid`; the M5 path
  maps corrupt controls and PCM `Invalid` to path `Invalid`. `AudioEngine`
  also uses `Invalid` for a rejected stopped selection/configuration. These
  stopped-selection failures do not enter the runtime latch. At the
  `SignalPath` processing seam the buffers are non-null, the size is bounded,
  and the shared coordinate predicate is checked before processing. The
  remaining applicable `Missing`, `Stale`, `Invalid` and `Unavailable`
  results are resource failures. They render a complete M4 interval and
  latch until a valid stopped-boundary activation. There is no new status
  discriminator or automatic recovery.

## Executable RED

Before modifying production, the Release build and this same selection
were executed with the tracked fixtures:

```bash
cmake --build build/m5-t7/release -j2
ctest --test-dir build/m5-t7/release -j1 -V -R \
  'InvalidCoordinateDoesNotLatchResourceFallback|InvalidSeekDoesNotPublishOrInterruptM5History|CallbackRendersOnlyRepresentableProjectFrames'
```

Build exit 0; CTest exit 8, 0/3 passed. Raw logs:
`/tmp/opencode/t733-r1-red-build.log`, `/tmp/opencode/t733-r1-red.log`.

| Witness | Actual RED assertion and numerical evidence |
| --- | --- |
| `M5SignalPathTest.InvalidCoordinateDoesNotLatchResourceFallback` | `[0,64)` was Ready, read count 1, peak 0.535057 and `maxAbs=0`. Starts `9223372036854775807`, `9223372036854775744` (`INT64_MAX−63`), and `−1` each returned 128 nonzero samples and left `Invalid` instead of returning silence with the last status unchanged; reads stayed 1. On return to `[64,128)`, status remained `Invalid`, reads 1 instead of 2, declared latency 47, candidate/reference peaks 0.240416/0.513601, `maxAbs=0.541885`, and zero non-finite samples. |
| `AudioEngineM5Seek.InvalidSeekDoesNotPublishOrInterruptM5History` | Both stopped and running commands published `9223372036854775807`. Initial running `[10,74)` matched the separate reference (peak 0.756227). Continuation expected cursor 138, Ready, 47 effective frames and 2 reads; actual cursor was `INT64_MAX`, Invalid, 0 effective, and 1 read. Peak 0 vs 0.796617; `maxAbs=0.796617`. The same invalid command replaced the pending valid seek to 100; expected cursor 164, read count 3 and peak 0.886166, but actual cursor stayed at `INT64_MAX`, read count 1 and peak 0 (`maxAbs=0.886166`). |
| `AudioEngineM5Seek.CallbackRendersOnlyRepresentableProjectFrames` | A full 64-frame fit from `9223372036854775743` matched the reference, peak 0.862063. A 64-frame device block starting at `9223372036854775806` had the expected last stereo project sample and silent suffix (peak 0.723403), but requesting a 4096-frame device block at that same coordinate published one complete spectrum frame instead of zero. The exhausted cursor was `INT64_MAX`, with PCM peak 0; a valid return to frame 10 matched the separate reference. |

## Executable GREEN

The same build and CTest selection exited 0: 3/3 passed in 0.19 s
(`/tmp/opencode/t733-r1/green-build.log`, `/tmp/opencode/t733-r1/green.log`).

| Case | Project coordinate, read and latency evidence | Candidate/reference PCM |
| --- | --- | --- |
| Healthy direct Glue | `[0,64)`, Ready, 1 cumulative read, 47 declared/effective frames | Peaks 0.535057/0.535057, `maxAbs=0`, non-finite 0 |
| Malformed direct calls | `INT64_MAX`, `INT64_MAX−63`, and `−1`; no consumed interval, cumulative reads stayed 1, last status Ready and declared latency 47 | Each output is 128 zero samples; no effective latency is attributed to a rejected block |
| Direct continuation | `[64,128)`, Ready, 2 cumulative reads, 47 declared/effective frames | Peaks 0.513601/0.513601, `maxAbs=0`, non-finite 0 |
| Invalid stopped and running seek | `INT64_MAX` leaves stopped cursor 10; after `[10,74)` the invalid running command publishes nothing; continuation ends at 138, Ready, 2 cumulative reads, 47 effective | Initial peaks 0.756227/0.756227; continuation 0.796617/0.796617; both `maxAbs=0` and finite |
| Pending valid seek preserved | Pending target 100 survives rejected command; `[100,164)` is Ready, cumulative reads 3 | Peaks 0.886166/0.886166, `maxAbs=0`, finite |
| Integer endpoint | `[INT64_MAX−64, INT64_MAX)` fits exactly; starting at `INT64_MAX−1` renders one project frame and the 4096-device-frame witness publishes zero spectrum windows. Cursor remains `INT64_MAX` while exhausted; a valid seek returns to `[10,74)`. | Exact-fit/prefix/return peaks 0.862063/0.723403/0.862063, all `maxAbs=0` against M4 with 0/0 latency. Exhausted output has peak 0. |

The direct reference is a separate graph that processes only the two adjacent
valid blocks. It retains the history that the candidate must retain, and is
never exposed to the malformed-call path. In the engine the reference for
reject-then-continue is a separate uninterrupted engine. The pending valid
seek uses a separate fresh engine at 100, exercising the existing coherent
reset instead of feeding stale history forward.

## Classification, numerical evidence and RT measurements

The strict Release targeted run (`ctest --test-dir build/m5-t7/release -j1
-V -R <selection>`) passed 51/51 in 1.58 s, exit 0; the invocation is in
`/tmp/opencode/t733-r1/regression.sh` and the selected registrations and
metrics are in `/tmp/opencode/t733-r1/targeted.log`.
The selection included the eight checkpoint-A witnesses, W01–W06 and B2
replacement/coordinator lifecycle witnesses, complete M4 dry/wet fallback,
runtime Glue/MicroDetune bypass, and the allocation counter calibration.

| Input or source status | Result | Measured evidence |
| --- | --- | --- |
| Resident `[64,96)`, exact prepared-end fit `[160,192)` | Ready, 47/47, one read each | Finite; distinct from the M4 negative control. The new continuous M5 oracle matches healthy/resumed Glue exactly. |
| Before range `[32,64)`, starts at end `[192,224)`, crossing `[176,208)` | Missing, 47/0; zero reads each in the fresh cases | M4 reference and candidate peaks 0.234808, `maxAbs=0`, non-finite 0. |
| Return to `[96,128)` after range failure | Still Missing, 47/0; cumulative count stays 1 | W06 now measures both peaks (0.234808) and the non-finite count (0); `maxAbs=0` on 64 samples. |
| PCM `Missing`, `Stale`, `Invalid`, `Unavailable` | Each is preserved after the reader returns to Ready, with no more Bass or wet reads | Existing mixed dry/wet ownership witness now checks stickiness for each status. Per-status worst restoration `maxAbs` was 1.49e−8 / 1.49012e−8 / 1.49e−8 / 1.49e−8; all finite, reference peaks 0.227376–0.236953. This no-Glue configuration declares zero latency. |
| Ordinary block gating, then re-enable | Disabled while gated, zero reads and complete M4; re-enable healthy processing. Toggling after a real failure keeps the latch. | W05 M4 peak 0.219203 and `maxAbs=0`; failure and post-toggle both keep 2 cumulative reads. |
| Runtime stage bypass | Glue and MicroDetune bypass preserve the accepted PDC | Both existing runtime/aligned-bypass reference witnesses passed. |
| Malformed coordinate/seek | No consumed interval and no new resource result | The GREEN witnesses above distinguish this from the processed intervals in the resource cases. |

P3 correction: the W06 sticky range subcase now measures candidate peak from
the candidate buffer and counts non-finite entries from candidate or reference,
with an explicit zero-count assertion on every processed block. The
`maxAbs`, reference peak, status and read-count assertions remain.

The complete M4 dry/wet test compared three 128-sample blocks at 1536,
1600 and 1664, all finite and exact (`maxAbs=0`), dry peak 0.212132 and
wet-difference peaks 0.00178191, 0.00133643 and 0.00133643. The engine W02
crossing `[234,298)` changed effective latency from 47 to 0 and matched
complete M4 (`maxAbs=0`); seek back, independent FX reset and rewind
retained M4 and the total of two prior prepared reads.

Measured C++ allocations/frees:

| Callback witness | Scope | Allocations/frees |
| --- | --- | --- |
| Existing A16 | Consumed seek and continuation; cursors 164/228, effective latency 47, 256 finite samples, peak 0.886166 | 0/0 |
| Existing W02/B3 | Five measured callbacks: two healthy, first failure, latched continuation, resident return | 0/0 on each |
| New rejected-command continuation | One callback at `[74,138)`, 128 finite samples, peak 0.796617 | 0/0 |
| New endpoint | Clipped one-frame prefix and exhausted callback | 0/0 |

## Production diff and RT audit

<details>
<summary>Complete production diff</summary>

```diff
diff --git a/app/src/main/cpp/AudioEngine.cpp b/app/src/main/cpp/AudioEngine.cpp
index 92d39fd..45cee3c 100644
--- a/app/src/main/cpp/AudioEngine.cpp
+++ b/app/src/main/cpp/AudioEngine.cpp
@@ -727,0 +728,3 @@ void AudioEngine::setPlayheadFrames(std::int64_t frame) {
+    // The maximum coordinate is an exclusive end, not a playable frame.
+    if (frame == std::numeric_limits<std::int64_t>::max())
+        return;
@@ -2784,2 +2787,6 @@ oboe::DataCallbackResult AudioEngine::onAudioReady(oboe::AudioStream *stream, vo
-        while (offset < totalFrames) {
-            const std::size_t chunkFrames = std::min(kMaxCallbackFrames, totalFrames - offset);
+        // Render only the representable project prefix. The rest of the
+        // device buffer is already silent and must not advance the graph.
+        const auto projectFrames = static_cast<std::size_t>(std::min<std::int64_t>(
+            numFrames, std::numeric_limits<std::int64_t>::max() - currentPlayhead));
+        while (offset < projectFrames) {
+            const std::size_t chunkFrames = std::min(kMaxCallbackFrames, projectFrames - offset);
@@ -2787,4 +2794 @@ oboe::DataCallbackResult AudioEngine::onAudioReady(oboe::AudioStream *stream, vo
-            const std::int64_t blockEnd =
-                currentPlayhead +
-                std::min(static_cast<std::int64_t>(chunkFrames),
-                         std::numeric_limits<std::int64_t>::max() - currentPlayhead);
+            const std::int64_t blockEnd = currentPlayhead + static_cast<std::int64_t>(chunkFrames);
diff --git a/core-dsp/include/dsp/SignalPath.h b/core-dsp/include/dsp/SignalPath.h
index d704682..6d4585f 100644
--- a/core-dsp/include/dsp/SignalPath.h
+++ b/core-dsp/include/dsp/SignalPath.h
@@ -139,0 +140,2 @@ class SignalPath {
+    // With M5 enabled, an invalid project interval yields silence, consumes no
+    // project frames and leaves the DSP state and last processing status intact.
diff --git a/core-dsp/include/dsp/m5/M5SignalPath.h b/core-dsp/include/dsp/m5/M5SignalPath.h
index 72120c7..025927d 100644
--- a/core-dsp/include/dsp/m5/M5SignalPath.h
+++ b/core-dsp/include/dsp/m5/M5SignalPath.h
@@ -75,0 +76 @@ class M5SignalPath {
+    [[nodiscard]] bool hasValidBlockCoordinates(std::size_t frames) const noexcept;
@@ -97 +98 @@ class M5SignalPath {
-    M5PathStatus preflight(std::int64_t sample, std::size_t frames) const noexcept;
+    M5PathStatus preflight(std::size_t frames) const noexcept;
diff --git a/core-dsp/src/SignalPath.cpp b/core-dsp/src/SignalPath.cpp
index f08a15e..3147ea1 100644
--- a/core-dsp/src/SignalPath.cpp
+++ b/core-dsp/src/SignalPath.cpp
@@ -180 +180 @@ void SignalPath::process(std::span<const SignalPathTrack> tracks, float *outSter
-    if (!prepared_) {
+    if (!prepared_ || (m5Configured_ && !m5Path_->hasValidBlockCoordinates(numFrames))) {
@@ -574 +574,3 @@ void SignalPath::process(std::span<const SignalPathTrack> tracks, float *outSter
-        m5FallbackLatched_ = true;
+        // The block shape and coordinate were validated before touching the
+        // graph. Invalid here, like Missing/Stale/Unavailable, is a resource failure.
+        m5FallbackLatched_ = m5Status_ != m5::M5PathStatus::Disabled;
diff --git a/core-dsp/src/m5/M5SignalPath.cpp b/core-dsp/src/m5/M5SignalPath.cpp
index 8448621..dcd8a7a 100644
--- a/core-dsp/src/m5/M5SignalPath.cpp
+++ b/core-dsp/src/m5/M5SignalPath.cpp
@@ -184 +184,7 @@ std::size_t M5SignalPath::preparedBytes() const noexcept { return sizeof(*this);
-M5PathStatus M5SignalPath::preflight(std::int64_t sample, std::size_t frames) const noexcept {
+bool M5SignalPath::hasValidBlockCoordinates(std::size_t frames) const noexcept {
+    return frames > 0 && frames <= kMaxFrames && projectSample_ >= 0 &&
+           projectSample_ <=
+               std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(frames);
+}
+
+M5PathStatus M5SignalPath::preflight(std::size_t frames) const noexcept {
@@ -189,2 +195 @@ M5PathStatus M5SignalPath::preflight(std::int64_t sample, std::size_t frames) co
-    if (frames == 0 || frames > kMaxFrames || sample < 0 ||
-        sample > std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(frames))
+    if (!hasValidBlockCoordinates(frames))
@@ -191,0 +197 @@ M5PathStatus M5SignalPath::preflight(std::int64_t sample, std::size_t frames) co
+    const auto sample = projectSample_;
@@ -216 +222 @@ M5PathStatus M5SignalPath::process(float *bassL, float *bassR, float *riffL, flo
-    const auto initial = preflight(projectSample_, frames);
+    const auto initial = preflight(frames);
@@ -400 +406 @@ M5PathStatus M5SignalPath::processInterleaved(float *bass, float *riff, const fl
-    const auto initial = preflight(projectSample_, frames);
+    const auto initial = preflight(frames);
```

</details>

Reproduce the production-only diff:

```bash
git diff 5a4864502761853bb6f3a84add267477d3edd101 HEAD -- \
  app/src/main/cpp/AudioEngine.cpp \
  core-dsp/include/dsp/SignalPath.h core-dsp/include/dsp/m5/M5SignalPath.h \
  core-dsp/src/SignalPath.cpp core-dsp/src/m5/M5SignalPath.cpp
```

The callback changes replace a saturated sum on each chunk with one
representable prefix calculation and a bounded addition. All incoming project
cursors are nonnegative (initial/rewind zero, normalized recording and seek
targets, a previously bounded callback cursor, or a valid drained seek).
`remaining = INT64_MAX - cursor` is therefore representable; each positive
chunk is at most the remaining project interval and the preallocated scratch
capacity. Clip overlap and spectrum counts are bounded by the chunk;
the metronome independently bounds its sample arithmetic. Alignment compares
nonnegative project coordinates off-thread; relative differences fit int64.
No change to the stream clocks or recording placement.

The malformed-block branch fills at most the normal bounded stereo output
and returns before the callback-owned graph mutates. The consumed valid-seek
branch and independent reset exchange use the existing reset path. Existing
resident readers use fixed scratch and borrowed page slots; the correction
adds only arithmetic, control flow and a bounded fill. The changed callback
paths have no direct C allocation/free, C++ allocation/free, locks, waits,
I/O, JNI, ownership transfer or reclamation. The rejection adds no lock or
publication on the control thread. Existing callback pinning, lock order,
DSP storage, and prepared-resource budgets are unaffected.

## Historical M4 parity procedure

Use the genuine historical source and the compatible historical DSP archive
from [B3](HANDOFF-T7.3B3-B3.md#historical-m4), with the same WAV fixture.
The archive SHA-256 is
`5f33f28ebdeada911933dca35db9f8fe4e26e747017c584691668adc550e8979`; the WAV
SHA-256 is `af5492baa011d39e389871a29538e769b095456f3fe10344277ebada1704378a`.

```bash
w=/tmp/opencode/t733-r1
h=$w/historical
b=build/m5-t7/release
sha=b260ea120e5cdf8fee57831a167b62c1b6b933d4
p=core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp
legacy=build/m5-t5/baseline-release/libcore_dsp.a
fixture=/tmp/opencode/t733/fixture.wav
flags=(-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror)
mkdir -p "$h"
git archive "$sha" app/src/main/cpp/AudioEngine.cpp app/src/main/cpp/AudioEngine.h \
    core-dsp/include core-dsp/tests/support | tar -x -C "$h"
c++ "${flags[@]}" -I"$h/app/src/main/cpp" -I"$h/core-dsp/tests/support" \
    -I"$h/core-dsp/include" "$p" "$h/app/src/main/cpp/AudioEngine.cpp" \
    "$legacy" -pthread -o "$w/historical-live"
c++ "${flags[@]}" -DAUDIO_ENGINE_HOST_TEST -Iapp/src/main/cpp -Icore-dsp/tests/support \
    -Icore-dsp/include "$p" "$b/CMakeFiles/core_dsp_tests.dir$PWD/app/src/main/cpp/AudioEngine.cpp.o" \
    "$b/libcore_dsp.a" -pthread -o "$w/candidate-live"
"$w/historical-live" "$fixture" > "$w/historical.pcm"
"$w/candidate-live" "$fixture" > "$w/candidate.pcm"
```

Decode each output as float32 little-endian, require 245,760 interleaved
samples in each capture, count non-finite values, and compare independent
absolute peaks and the maximum absolute sample difference.

Both compiles, both captures and the comparison exited 0
(`/tmp/opencode/t733-r1/parity.log`). Each capture has 245,760 finite samples;
both peaks are `0.9099311232566833`, `maxAbs=0`, and the PCM is bitwise identical.

| Artifact | SHA-256 |
| --- | --- |
| Historical `AudioEngine.cpp` | `03b9d054964873dd4cd168f44f90712abcce31604a00dbb5ddaeba6b3e552647` |
| Historical `AudioEngine.h` | `e6917f809c45df01802147e244d01ac95b399c485a27666f4947eeaf2a08afac` |
| Candidate archive | `5265f948983501b15499d8191b2d15c7e213f83658961d49bb008f7a61e6307d` |
| Historical executable | `3ddf6fabba1e502fdaeeb1f9754d7db54e0094ff43fb3d403f796fcba0bc97ff` |
| Candidate executable | `71c2330e448706b153510b4dff9fdbc7eb522a6d990b4ffcbeb5b5b7d1c070de` |
| Historical and candidate PCM | `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01` |

## Repetitions and full regression

The strict C++20 Release build reused `build/m5-t7/release` with
`-Wall -Wextra -Wpedantic -Werror`, incrementally at `-j2`. The three new
witnesses each passed 25/25 (`ctest -j1 --repeat until-fail:25` with the
GREEN filter; 75 executions in 2.51 s, exit 0; `repeat.log`).

`ctest --test-dir build/m5-t7/release -j1 --output-on-failure --output-junit
/tmp/opencode/t733-r1/native-release.xml` exited 0: 769/769 passed, no skips
or disabled tests, 82.13 s (`full.log`). The JUnit archive input has SHA-256
`2563faf4a785afd18e23731e7139aafe885f98df9273f2e8ecfd9626a990311b`.
Comparing the saved `--show-only=json-v1` manifests preserved all 766 baseline
names and added only the three R1 witnesses.

Full CI-scope formatting passed with clang-format 18.1.8:
`find core-dsp app/src/main/cpp -type f \( -name '*.h' -o -name '*.cpp' \)
-print0 | xargs -0 -r clang-format --dry-run --Werror`. `git diff --check`
also exited 0. Host sanitizers and Android/Kotlin verification run in CI.

## Acceptance traceability

| Gate | Applicable evidence |
| --- | --- |
| I04 / B02 | The direct reject witness proves no resource read or latch on malformed input; the engine witnesses prove rejection before publication and no padded project interval. The PCM status matrix exercises all four resource failures and restoration without recovery; W02 retains complete M4 on the real engine range failure. |
| I16 / P3 | The local RED/GREEN, range-boundary metrics and candidate verification replace the contradicted classification and W06 diagnostic. This is internal evidence for focused independent re-audit. |
| A01–A08 | Checkpoint A's RED and A02 duplicate-reset negative experiment remain applicable to valid-coordinate seek/reset because the publication and consumption reset mechanism is the same. The normal running, stopped, pending-target, FX-reset and fresh-history witnesses are the positive regression checks. R1 adds rejected stopped/running coverage and proves a pending valid seek is preserved. |
| A09–A11 | No change to the physical latency, bypass or alignment algorithm. At ordinary coordinates the chunks and partition boundaries are the same; the extra limit applies only at the signed representation boundary. Existing physical impulse, stage bypass and partition witnesses cover the accepted behaviors. |
| A12–A14 | A valid pending seek still consumes on close without replay. Lock order, transport arbitration, controlled replacement and recording/overdub ownership are unchanged. Accepted race/arbitration evidence is backed by the corresponding regression registrations. |
| A15–A16 | Reproduce historical live M4 parity and measure allocation/free around consumed seek, rejected-seek continuation and the integer endpoint. |
| B01, B03–B09 | Keep failure sticky after resource restoration, seek, rewind, FX reset and gate toggling; a valid stopped activation establishes fresh history. Detached and disabled status are covered by W04 and the existing gate tests. |
| B10–B12 | Complete dry/wet fallback against continuous M4, the measured first-failure and subsequent fallback callbacks, and all eight A witnesses remain the relevant checks. |

Limitations retained: the first genuine emergency fallback can transition from
declared latency L to zero effective latency. The PCM and RT witnesses are host
evidence; hardware acceptance and T7.4 aggregate resource measurements remain
open. Preserve `M5-RT-CALLBACK-SERIALIZATION-01`,
`M5-TRANSPORT-PROVISIONAL-AUDIO-01`, and `QA-INFRA-ASAN-EVIDENCE-01`.

## Candidate verification

The normal source-branch push uses `[verify-no-storage]` in the implementation
commit body. The existing workflow conditions examine the full head commit
message, so all five mandatory jobs run on the implementation SHA and no
tree-identical marker is needed. The extended ASan/UBSan test step sets
`UBSAN_OPTIONS=halt_on_error=1`, providing the fail-fast arithmetic check on
the same SHA. CI conclusions and archive metadata are reported separately
from local PCM and JUnit evidence. Integration still requires architect acceptance.
