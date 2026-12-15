# M5-T7.3b.3-B3 — Policy C acceptance evidence

Baseline: accepted A `4c11f5d8d818ea20ac728eff82111b9b574eda88`, parent
`74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`. A is unchanged. This is an internal
gate; the integrated candidate requires independent audit.

## B2 reconciliation and ownership

[B1](HANDOFF-T7.3B3-B1.md) records the executed RED/GREEN.
[B2](HANDOFF-T7.3B3-B2.md) §§4–7 contain the exact W01–W06 names, commands/results,
assertions and numeric tables. The seven B1/B2 witnesses passed, as did signal path
65/65, checkpoint A 8/8, stopped boundary 20/20, compatibility 6/6, and runtime
bypass 2/2. B3 extends W02 with instrumentation and adds one wet witness.

- `SignalPath::process` attempts M5 only on a configured, Ready topology and only
  until the first failure. `M5SignalPath::preflight`/`process` report actual
  `Missing`, `Stale`, `Invalid`, or `Unavailable` failures. `Disabled` is unreachable
  under the outer production guard; runtime stage bypass is a successful M5 path.
  Prepared resource reads/validation precede adaptive processing and output commit.
- `m5FallbackLatched_` is callback-owned. Ordinary reset does not touch it. A gate
  toggle can suppress processing without clearing or setting the latch or replacing
  its reason. Disabled configuration and detachment publish `Disabled` and 0
  declared M5 frames; invalid configuration has no applied topology. The detached
  inner graph clears borrowed PCM and control sources. Its gate cannot revive them.
- The sole production `configureM5` caller is `AudioEngine::selectM5Locked` via
  `openTransportOutputLocked`. `prepareTransportOutputLocked` revokes callback
  admission, closes and drains the old stream before detach/prepare; it does not
  start the replacement before configuration. The control thread clears the latch
  only after a successful Ready configure while callbacks are quiescent. During
  playback, control reads the existing atomic last-block result and its own locked
  requested/active/declared fields, never the latch. No new non-atomic concurrent
  access, ownership transfer, reclamation, or worker interaction.
- The exact B production hunks are `git diff 4c11f5d HEAD -- core-dsp/include/dsp/SignalPath.h core-dsp/src/SignalPath.cpp`
  at the B checkpoint. One bool occupies existing padding on Linux x86_64
  (`sizeof(SignalPath)` 218800 → 218800); no heap/PCM growth, additional copy,
  or extra generation. One constant-time latch check per applicable block,
  one store on first failure and one successful stopped configure clear. Latched
  blocks skip M5 DSP and resource lookups; existing staging and M4 work remain
  bounded. A moves the existing DSP reset to the consumed seek boundary and removes
  one redundant control-side store.
- The changed callback path adds no direct C allocation/free, locks, waits, I/O,
  syscalls, logging or JNI. AudioEngine's production prepared reader uses bounded
  resident-page reads, not the file store's I/O path. The lock order is unchanged:
  `m5Operation → streamOperation → control → worker`. Budgets remain 128 MiB
  worker/temp, 64 MiB resident PCM, 32 MiB timeline/indexes, 224 MiB aggregate,
  1 GiB disk. Aggregate measurement is T7.4.

## Numerical evidence

Physical PCM at 48 kHz, reusing A09/A10 with unchanged healthy processing:

| Topology | Frames | Witness and assertion |
| --- | ---: | --- |
| Disabled or no delay stages | 0 | `M5SignalPathTest.DisabledTopologyHasNoLatencyAndDoesNotReadSources` (declared); `M5SignalPathTest.BlockGateKeepsConfigurationButDetachRequiresFreshBorrowedSources` (nonzero sample zero, exact standalone M4); `M5SignalPathTest.ActiveSignalPathRoutesPreparedBassAndLeavesRiffAdaptiveInput` (immediate expected PCM, including sample zero) |
| MicroDetune | 12 | `M5SignalPathTest.ActiveSignalPathPhysicallyAlignsParallelImpulseAtBothRates` (silence before 12, nonzero aligned stereo at 12) |
| Glue | 47 | `M5SignalPathTest.ActiveSignalPathGlueAddsPhysicalDelayAfterParallelSum` (silence before 47, exact stereo impulse at 47); `Glue.ImpulseLatencyDryWetAndOutputCeiling` |
| Serial MicroDetune + Glue | 59 | `M5SignalPathTest.ActiveSignalPathPhysicallyAlignsSerialPdcAtBothRates` (silence before 59, exact stereo impulse at 59) |

These PCM measurements are separate from status-derived effective latency. In W02,
requested/applied Glue and declared 47 survive the first `Missing` block, with
effective latency dropping from 47 to 0. Returning to resident coordinates,
independent FX reset, and rewind do not restore M5. W03's valid stopped activation
restores 47 and matches a fresh graph. B1 and the independent M4 references prove
no added M5 delay in the tested fallback paths, without asserting universal zero
algorithmic latency for M4. The initial emergency L-to-zero transition is accepted;
there is no compensation, crossfade, state migration, preroll or new prefetch.

### Historical M4

Genuine `b260ea120e5cdf8fee57831a167b62c1b6b933d4`. Historical headers and fake
Oboe/log extracted from that SHA; legacy archive is the same compatible archive as
A §5. Reconstructed the fixture exactly from [T7.3b.1-D](HANDOFF-T7.3B1-D.md).

```bash
w=/tmp/opencode/t733
h=$w/historical
b=build/m5-t7/release
sha=b260ea120e5cdf8fee57831a167b62c1b6b933d4
p=core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp
git archive "$sha" app/src/main/cpp/AudioEngine.cpp app/src/main/cpp/AudioEngine.h \
  core-dsp/include core-dsp/tests/support | tar -x -C "$h"
flags=(-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror)
c++ "${flags[@]}" -I"$h/app/src/main/cpp" -I"$h/core-dsp/tests/support" \
  -I"$h/core-dsp/include" "$p" "$h/app/src/main/cpp/AudioEngine.cpp" \
  build/m5-t5/baseline-release/libcore_dsp.a -pthread -o "$w/historical-live"
c++ "${flags[@]}" -DAUDIO_ENGINE_HOST_TEST -Iapp/src/main/cpp -Icore-dsp/tests/support \
  -Icore-dsp/include "$p" "$b/CMakeFiles/core_dsp_tests.dir$PWD/app/src/main/cpp/AudioEngine.cpp.o" \
  "$b/libcore_dsp.a" -pthread -o "$w/candidate-live"
"$w/historical-live" "$w/fixture.wav" > "$w/historical.pcm"
"$w/candidate-live" "$w/fixture.wav" > "$w/candidate.pcm"
```

Both captures and float32-LE comparison exited 0: 245760 finite interleaved samples
per capture; both absolute peaks 0.909931123; maxAbs 0; bitwise identical.

| Artifact | SHA-256 |
| --- | --- |
| Historical `AudioEngine.cpp` | `03b9d054964873dd4cd168f44f90712abcce31604a00dbb5ddaeba6b3e552647` |
| Historical `AudioEngine.h` | `e6917f809c45df01802147e244d01ac95b399c485a27666f4947eeaf2a08afac` |
| Historical archive | `5f33f28ebdeada911933dca35db9f8fe4e26e747017c584691668adc550e8979` |
| Candidate archive | `b83340b712eb38ad98875c68572dae792443a178ad8c6d97eb9336fee2521e6c` |
| WAV fixture | `af5492baa011d39e389871a29538e769b095456f3fe10344277ebada1704378a` |
| Historical executable | `3ddf6fabba1e502fdaeeb1f9754d7db54e0094ff43fb3d403f796fcba0bc97ff` |
| Candidate executable | `e8d0cc9faadf6aee66781e5f1d55382db582bb4ba03d21c4150b1653f90d00b2` |
| Both PCM captures | `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01` |

## Measured dry/wet and callback results

`M5SignalPathTest.LatchedFallbackMatchesContinuousM4WithAudibleWetReturn` uses
48 kHz stereo, 64-frame blocks, 24 successful M5 warmup blocks, a nonzero Bass
send (0.4), master reverb return (0.35), and an `Unavailable` read followed by
explicit restoration. A separately prepared no-M5 reference runs every block with
the same inputs and no resets. A second M4 path with reverb off isolates the wet
contribution (default limiter off). Candidate, reference and dry control were
finite; each comparison covers 128 samples. A single reverb tick per sample and
complete dry/wet routing follow from exact continuity against the independent
reference and the mutually exclusive Ready-return / M4 branch.

| Block | Resource | Dry peak | Reference wet-difference peak | maxAbs |
| --- | --- | ---: | ---: | ---: |
| `[1536,1600)` | Unavailable | 0.212132 | 0.00178191 | 0 |
| `[1600,1664)` | Restored | 0.212132 | 0.00133643 | 0 |
| `[1664,1728)` | Ready, still latched | 0.212132 | 0.00133643 | 0 |

`AudioEngineM5Seek.FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind`
uses the provided real output callback via fake Oboe. Transport/setup, output
comparison, and public status queries are outside each measured interval.
Only the callback invocation and result assignment are measured. Resident
availability returns by a seek back into the still-resident `[10,266)` interval,
without a new generation or activation. Explicit source status restoration is
separately tested at `SignalPath` in B1 and the wet witness.

| Phase | Callbacks | Project interval | Frames | Block result | Declared / effective | C++ new / delete |
| --- | ---: | --- | ---: | --- | --- | --- |
| Healthy M5 | 1 | `[10,74)` | 64 | Ready | 47 / 47 | 0 / 0 |
| Healthy M5 | 1 | `[74,138)` | 64 | Ready | 47 / 47 | 0 / 0 |
| First range failure | 1 | `[234,298)` | 64 | Missing | 47 / 0 | 0 / 0 |
| Latched continuation | 1 | `[298,362)` | 64 | Missing | 47 / 0 | 0 / 0 |
| Resident again | 1 | `[100,164)` | 64 | Missing | 47 / 0 | 0 / 0 |

Total: 5 measured callbacks, 320 frames, 640 interleaved samples. Two resident
reads throughout the failure and later callbacks, including the independent FX
reset and rewind. `measureCppAllocations` interposes scalar/array, sized delete,
aligned and nothrow global C++ operators on the calling thread. It does not
measure direct C allocator calls, un-interposed libraries, other threads, or
Android hardware. Source audit covers the changed path separately.

Execution: `./build/m5-t7/release/core_dsp_tests --gtest_filter='AudioEngineM5Seek.FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind:M5SignalPathTest.LatchedFallbackMatchesContinuousM4WithAudibleWetReturn'`
exited 0, 2/2; transcript `/tmp/opencode/t733/measurements.log`. Strict incremental
Release build `cmake --build build/m5-t7/release --target core_dsp_tests -j2`
passed. Targeted PDC/bypass/resource selection 10/10 and A witnesses 8/8 passed.

## B01–B12 internal acceptance

All `M5SignalPathTest` and `AudioEngineM5Seek` rows are host witnesses under
`core-dsp/tests/`. B2 witness abbreviations below map to the exact names in B2 §4.

| ID | Witness | Assertion and executed result | Evidence | Disposition |
| --- | --- | --- | --- | --- |
| B01 | `M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History` | RED exit 8, maxAbs 0/0.603662/0.583892, latency 47→0→47; GREEN exit 0, maxAbs 0/0/0, latency 47→0→0→0 | B1 §§3, 5; GREEN repeated | PASS |
| B02 | `M5SignalPathTest.ProjectBassAndWetOwnershipCommitOnlyOnSuccessfulBlock`; W02 | Four applicable resource statuses; first engine fallback maxAbs 0 against M4 | B2 §3; targeted 10/10; W02 above | PASS |
| B03 | `M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History`; W01/W06 | Explicit Ready restoration, including after ordinary reset; unchanged failure and no later reads; maxAbs 0 | B1 §5, B2 §§4–5; repeated below | PASS |
| B04 | W02 `AudioEngineM5Seek.FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind` | Real running seek and rewind preserve the latch; each maxAbs 0 | B2 §5; instrumented W02 above | PASS |
| B05 | W02 | Real independent reset request consumed, output matches fresh complete M4 at 164, maxAbs 0, no read | B2 §5; W02 above | PASS |
| B06 | W02 | Effective 47→0 on first failure and stays 0 | Measured table above | PASS |
| B07 | W02/W03 | Applied activation and declared 47 retained, processing `Missing` / effective 0; stopped Ready restores effective 47 | B2 §5; W02 above | PASS |
| B08 | W03 `AudioEngineM5Seek.ValidStoppedActivationClearsFallbackAndStartsWithFreshHistory` | Two blocks maxAbs 0 against fresh M5, 47/47, reads resume | B2 §5; repeated below | PASS |
| B09 | W04 `M5SignalPathTest.InvalidAndDetachedGraphsHideObsoleteFallbackStatusUntilValidActivation` | Invalid gives complete M4 (maxAbs 0), no obsolete read; detach Disabled/0 | B2 §5; repeated below | PASS |
| B10 | `M5SignalPathTest.LatchedFallbackMatchesContinuousM4WithAudibleWetReturn` | Nonzero dry/wet, 384 finite interleaved samples across 3 fallback blocks; maxAbs 0 | Dry/wet table above | PASS |
| B11 | W02; `M5TimbralMirrorRtSafetyTest.CounterDetectsScalarArraySizedAlignedAndNothrowActivity` (counter calibration) | W02: 5 callbacks, 0/0; callback ownership and bounded-work audit | Measured table and source audit above | PASS |
| B12 | Eight exact A witnesses in B2 §6 and [A](HANDOFF-T7.3B3-A.md) | All eight reran, 8/8 | `/tmp/opencode/t733/a8.log` | PASS |

Supplementary: W04 detached/disabled, W05 gate off/on and runtime bypass,
W06 exclusive-end range boundaries and read suppression, historical M4 PCM,
and physical PDC all pass. The preexisting registration
`M5SignalPathTest.FailedPreparedReadFallsBackAtomicallyAndRecovers` retains its
name; automatic recovery was intentionally replaced by sticky fallback.

### Critical repetitions

`ctest --test-dir build/m5-t7/release -j1 --repeat until-fail:25 --output-on-failure`
selected these eight exact names; 25/25 per witness, 200 total, exit 0, 7.19 s
(`/tmp/opencode/t733/critical.log`).

- `M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History`
- `M5SignalPathTest.LatchedFallbackMatchesContinuousM4WithAudibleWetReturn`
- `M5SignalPathTest.OrdinaryResetPreservesLatchedCompleteM4Fallback`
- `M5SignalPathTest.InvalidAndDetachedGraphsHideObsoleteFallbackStatusUntilValidActivation`
- `M5SignalPathTest.BlockGateCannotCreateOrClearResourceFailureLatch`
- `M5SignalPathTest.PreparedRangeBoundariesAreAtomicAndLatchSuppressesFurtherReads`
- `AudioEngineM5Seek.FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind`
- `AudioEngineM5Seek.ValidStoppedActivationClearsFallbackAndStartsWithFreshHistory`

The accepted 100 A repetitions are reused. No new synchronization mechanism
or sleep-based stress case was introduced.

## Checkpoint C — Integrated candidate

Production and tests are exactly those of checkpoint B
`ed171be25f1ae0fe8c7073f697abaa10d5b7c384` (tree
`bf278ba5c2a2e66b7fe79f17575082c01fa99a1a`); C records evidence only.
A remains `4c11f5d8d818ea20ac728eff82111b9b574eda88`.

| A gate | Integrated reconciliation | Disposition |
| --- | --- | --- |
| A01 | Accepted D1 RED/GREEN; unchanged running seek witness | PASS |
| A02 | Accepted duplicate-reset negative variant detects 0.870775 on continuation; candidate remains coherent | PASS |
| A03 | Latest seek target 100 wins, two blocks exact | PASS |
| A04 | Independent FX reset survives before/after publication/consumption | PASS |
| A05 | Stopped seek at 300 uses the absolute prepared coordinate | PASS |
| A06 | Running seek first block and continuation use fresh DSP, maxAbs 0 | PASS |
| A07 | Seek and close/restart agree with fresh PDC history | PASS |
| A08 | Standalone Glue matches at the exact stopped coordinate; wrong-offset contrast | PASS |
| A09 | Physical onset 0/12/47/59 at 48 kHz for the tested topologies | PASS |
| A10 | Glue and MicroDetune bypass retain physical alignment | PASS |
| A11 | Three seek partitions match; standalone partition sweep retained | PASS |
| A12 | Pending seek consumed on close, no replay; restarted PCM exact | PASS |
| A13 | Stop/close/replacement/provisional and seek arbitration preserved | PASS |
| A14 | Recording/overdub stream identities and start counts preserved | PASS |
| A15 | New historical rerun: 245760 finite samples, maxAbs 0, bitwise identical | PASS |
| A16 | Two seek-specific callbacks; measured 0 C++ allocations and 0 frees | PASS |

Exact A witness names and accepted inputs are in [A §8](HANDOFF-T7.3B3-A.md#8-final-a01a16-acceptance-matrix).
B01–B12 use the final matrix above. The lifecycle and physical evidence is
applicable to the integrated candidate; accepted RED and duplicate-reset
variants were not rebuilt.

The candidate has 766 unique CTest registrations. Exact set comparison found
0 missing from the 750 pre-A, 758 accepted-A, or 765 B2 names (16, 8, or 1
candidate additions relative to those sets). B2 came from a pre-edit CTest JSON
capture. Pre-A and A were reconstructed from exact tracked `TEST`/`TEST_F`
declarations at their SHAs in the two changed test files and the retained
unchanged registrations; parameterized declarations and CMake registration
rules did not change. Sorted lists and raw manifests are in `/tmp/opencode/t733`.
CI-format scope (`core-dsp` and `app/src/main/cpp`, all `.h` and `.cpp`) passed
with clang-format 18.1.8. `git diff --check` passed.

`cmake --build build/m5-t7/release -j2` passed using C++20 Release and
`-Wall -Wextra -Wpedantic -Werror`. `ctest --test-dir build/m5-t7/release -j1
--output-on-failure --output-junit /tmp/opencode/t733/native-release.xml` exited
0: **766/766 PASS, 83.56 s, 0 skipped, 0 disabled**. The inspected local
JUnit has exactly the candidate CTest names, 0 failures, and SHA-256
`5ada05b721597ccd67f16c145d2bbbfed285f36673962be876149480b5dbe568`.

The verification push uses a tree-identical `[verify-no-storage]` marker per
[T7.3b.2-C](HANDOFF-T7.3B2-C.md). On this branch it enables the exact-SHA Release,
ASan+UBSan, TSan and Android/Kotlin jobs in addition to clang-format. Extended
CI uses smoke; its aggregate evidence report is tracked separately from the job
conclusions. Candidate audit and integration remain pending.

Remaining limitations and open risks: the initial emergency L→0 transition,
host fixture rather than hardware acceptance, T7.4 aggregate measurement,
`M5-RT-CALLBACK-SERIALIZATION-01`, `M5-TRANSPORT-PROVISIONAL-AUDIO-01`,
and `QA-INFRA-ASAN-EVIDENCE-01`.
