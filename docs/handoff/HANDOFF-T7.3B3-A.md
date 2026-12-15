# M5-T7.3b.3-A — Coherent Seek Transaction and PDC Verification

Status: `ACCEPTED — A01–A16 PASS` (M5-T7.3b.3-A checkpoint A).

Branch: `feat/m5-spec021-signal-path-integration`
Accepted candidate base SHA: `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`
Implementation/integration remote head at acceptance: `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`
Expected main at acceptance: `8e4b0454335d7c4005952a02d694ab482914a09b`
Accepted T7.3b.2 code SHA: `9985d3e02b75bdc855f09249d54d62c5ea288b35`

Working tree when this acceptance report was prepared:

```text
 M app/src/main/cpp/AudioEngine.cpp
 M core-dsp/tests/AudioEngineRecordingTest.cpp
?? docs/handoff/HANDOFF-T7.3B3-A.md
```

The accepted candidate was initially uncommitted. The architect subsequently accepted checkpoint A;
the accepted candidate was then committed locally with the exact message
`fix(m5): make seek and DSP reset coherent (#T7.3b.3-A)`. No push, merge, integration update, reset,
rebase, branch switch or worktree operation was performed.

## Architect acceptance

- Verdict: **ACCEPTED — A01–A16 PASS**.
- Accepted checkpoint: `M5-T7.3b.3-A`.
- Expected checkpoint parent SHA: `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`.
- Accepted implementation branch: `feat/m5-spec021-signal-path-integration`.
- Accepted file scope:
  - `app/src/main/cpp/AudioEngine.cpp`
  - `core-dsp/tests/AudioEngineRecordingTest.cpp`
  - `docs/handoff/HANDOFF-T7.3B3-A.md`

Accepted evidence summary:

| Evidence | Accepted result |
| --- | --- |
| A01–A16 | 16 / 16 PASS |
| CTest registrations | 758 |
| Baseline test-name preservation | 750 / 750, 0 missing |
| AudioEngine selection | 130 / 130 PASS |
| Focused seek/rewind | 8 / 8 PASS |
| DSP/PDC selection | 45 / 45 PASS |
| Transport arbitration | 22 / 22 PASS |
| Critical repetitions | 100 / 100 PASS |
| Historical M4 parity | 245760 finite samples; maxAbs 0; bitwise identical |
| Seek-specific C++ allocation/free | 0 / 0 |
| Full CI-scope clang-format | PASS |
| `git diff --check` | PASS |

## 1. Defect D1 correction and seek/reset contract

Problem: `AudioEngine::setPlayheadFrames` published `pendingSeekFrame_` and separately
`requestFxReset()`. `onAudioReady` consumed the seek first without resetting DSP, processed at the
new target using pre-seek history, and reset only on a later callback.

Correction in `app/src/main/cpp/AudioEngine.cpp`:

- A running seek no longer publishes a redundant seek-associated FX reset. The consumed seek
  establishes the reset in the same callback.
- A running rewind is the same transaction with target zero and likewise publishes no redundant
  reset.
- A stopped seek and stopped rewind retain their reset publication because no callback will derive
  a reset from the stopped coordinate.
- `onAudioReady` evaluates `independentFxReset = fxResetRequested_.exchange(false, acq_rel)`
  unconditionally at the active block boundary. A consumed seek or an independent request causes
  `masterLimiter_.reset()` and `signalPath_.reset()`.
- `closeOutputStream` exchanges a pending seek and stores it into the stopped software coordinate;
  it does not clear an independent reset request.

The accepted A-R2.1 correction is preserved unchanged.

## 2. Accepted A-R2.1 and A-R2.2 evidence

### 2.1 D1 executable RED/GREEN

Accepted witness: `AudioEngineM5Seek.RunningSeekResetsDspAtConsumedTarget`
(`core-dsp/tests/AudioEngineRecordingTest.cpp:2558`).

Configuration: Glue topology, declared/effective latency 47, seek target 100, two stereo blocks
covering project coordinates 100→164 and 164→228 (128 frames, 256 interleaved samples).

| Run | First block maxAbs | Continuation maxAbs | Status |
| --- | --- | --- | --- |
| Original RED, isolated `/tmp/opencode/d1-red` | 0.886626 | 0.870775 | expected FAIL |
| GREEN, candidate `build/m5-t7/release` | 0 | 0 | PASS |

The RED and GREEN artifacts were not rebuilt or rerun in A-R2.3.

### 2.2 W01–W06 accepted functional witnesses

All accepted GREEN comparisons have maxAbs 0 and no non-finite samples.

| Group | Exact witness | Target / coordinates | Compared frames / interleaved samples | Declared/effective latency | Peak | maxAbs / contrast | Result |
| --- | --- | --- | --- | --- | --- | --- | --- |
| W01 | D1 witness in isolated `/tmp/opencode/d1-dup` | 100; 100→164→228 | 128 / 256 | 47 / 47 | 0.886166 / 0.89909 | 0 / **0.870775** | FAIL, exit 1 — executed negative variant |
| W02 | `AudioEngineM5Seek.LatestPublishedSeekWinsBeforeConsumption` | 140 then 100; only 100→164→228 | 128 / 256 | 47 / 47 | 0.886166 | 0 / 0; earlier target differs by 0.0608211 | PASS |
| W03 | `AudioEngineM5Seek.IndependentFxResetSurvivesSeekBoundaries` | 100, 200, 264; three cases | 3 × 64 / 3 × 128 | 47 / 47 | 0.886166 / 0.909296 / 0.938549 | 0 / 0 / 0; continuing graph differs by 0.946656 | PASS |
| W04 | `AudioEngineM5Rewind.RunningRewindResetsDspAtProjectZero` | rewind→0; 0→64→128 | 128 / 256 | 47 / 47 | 0.756227 / 0.796617 | 0 / 0 | PASS |
| W05 | `AudioEngineM5Seek.StoppedSeekReadsPreparedPcmAtAbsoluteTarget` | stopped seek 300; 300→364 | 64 / 128 | 47 / 47 | 0.94607 | 0; wrong-offset control 0.116373 | PASS |
| W06 | `AudioEngineM5Seek.PartitionInvarianceAfterRunningSeek` | 100; 100→228 | 128 / 256 | 47 / 47 | 0.886166 | 0 for `{32,32,32,32}` and `{17,23,45,43}` against `{64,64}` | PASS |

W04 clarification: one stereo block is 64 frames and 128 interleaved samples. The two-block rewind
witness compares 128 frames and 256 interleaved samples in total.

### 2.3 Accepted witness interpretation

- **W01 is an executed negative variant.** The isolated candidate copy adds exactly one additional
  seek-associated reset on the following block. The first block remains maxAbs 0; the continuation
  detects the duplicate reset at maxAbs 0.870775 and exits 1. The candidate tree contains no such
  variant.
- **W02, W03, W05 and W06 contrast references are not negative variants.** They compare a candidate
  path with an independently fresh or continuing graph to prove target selection, reset
  observability, absolute positioning and partition invariance.
- **W04** executes the production `rewindTransport()` path while running, proves the first and
  continuation blocks against fresh references at project zero, and remains on the Ready M5 path.
- **W05** uses standalone `dsp::m5::Glue`, not another AudioEngine stopped-seek path. The absolute
  prepared PCM coordinate and `sqrt(2)` track sum match exactly; the wrong-offset reference differs
  by 0.116373. Physical latency is independently probed by a Glue impulse at index 47.
- **W06** uses two additional distinct partitions plus the reference partition over the same seek
  and project interval. The exhaustive standalone sweep remains
  `M5SignalPathTest.ActiveSignalPathIsPartitionInvariantAcrossSupportedBlocks`.

## 3. A12 — pending seek consumed during stream close

New witness: `AudioEngineM5Seek.PendingSeekIsConsumedDuringCloseWithoutReplay`
(`core-dsp/tests/AudioEngineRecordingTest.cpp:2957`).

Scenario and assertions:

1. Start with compatible, fully resident M5 resources and verify `m5PreparationStatus().active`.
2. Process two nonzero blocks to establish DSP history.
3. Publish a running seek to target 220 and defer callback consumption.
4. Execute the production `stopTransport()`/close path.
5. Verify the stopped software coordinate is exactly 220.
6. Publish a stopped probe coordinate 380. `playheadFrames()` must be 380, which proves no pending
   seek still overrides the stopped coordinate; then restore 220 for the required restart path.
7. Restart through the existing stopped-boundary activation path and verify the M5 bundle is Active
   and Ready, with no checkpoint-B fallback.
8. Process the first and continuation blocks and compare them with a fresh DSP reference at 220.

| Evidence | Result |
| --- | --- |
| Stopped coordinate | 220 exactly |
| First restarted block | starts at 220, ends at 284 |
| Continuation block | ends at 348 |
| Compared frames / interleaved samples | 128 / 256 |
| Declared / effective latency | 47 / 47 |
| Peak | 0.922173 |
| First / continuation maxAbs | 0 / 0 |
| Non-finite samples | 0 |

The fresh-reference equality establishes that no stale PDC history survives and that no duplicate
seek-specific reset occurs. The W01 executed negative control is the distinct reset-detectability
contrast. Command: `./core_dsp_tests --gtest_filter=AudioEngineM5Seek.PendingSeekIsConsumedDuringCloseWithoutReplay`; exit 0.

## 4. A16 — seek-specific callback allocation/free

New witness: `AudioEngineM5Seek.SeekCallbackDoesNotAllocateOrFreeCppObjects`
(`core-dsp/tests/AudioEngineRecordingTest.cpp:3042`).

The witness reuses the existing explicit global C++ `new`/`delete` interposition and
`dsp::test::measureCppAllocations` from `core-dsp/tests/M5TimbralMirrorRtSafetyTest.cpp`. The seek
publication hook is outside the measured interval. The measured interval contains only two real
output callbacks: the first consumes the running seek and resets the M5 graph; the second verifies
the subsequent callback.

| Measurement | Result |
| --- | --- |
| C++ allocations | **0** |
| C++ frees | **0** |
| Callback count | 2 |
| Compared frames / interleaved samples | 128 / 256 |
| First observed coordinate | 164 exactly |
| Final observed coordinate | 228 exactly |
| Effective latency | 47 |
| Peak | 0.886166 |
| Non-finite samples | 0 |

Command: `./core_dsp_tests --gtest_filter=AudioEngineM5Seek.SeekCallbackDoesNotAllocateOrFreeCppObjects`; exit 0. This is explicit allocation/free instrumentation, not a sanitizer substitute.

## 5. A15 — historical M4 parity

The established historical witness was reused: `core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp`.

Reference provenance:

- Historical source commit: `b260ea120e5cdf8fee57831a167b62c1b6b933d4`
  (`feat(m5): implement harmonic context and harmonic returns (#T4)`).
- Historical `AudioEngine.cpp` was extracted with `git show` from that commit; SHA-256
  `03b9d054964873dd4cd168f44f90712abcce31604a00dbb5ddaeba6b3e552647`.
- Historical `AudioEngine.h` SHA-256:
  `e6917f809c45df01802147e244d01ac95b399c485a27666f4947eeaf2a08afac`.
- Historical fake Oboe/log headers were extracted from the same commit.
- Historical archive headers: `/tmp/opencode/t72-baseline/core-dsp/include`.
- Historical object archive: `build/m5-t5/baseline-release/libcore_dsp.a`, SHA-256
  `5f33f28ebdeada911933dca35db9f8fe4e26e747017c584691668adc550e8979`.
- Fixture: `/tmp/opencode/m5-d-witness/fixture.wav`, SHA-256
  `af5492baa011d39e389871a29538e769b095456f3fe10344277ebada1704378a`.

Actual build/run commands (paths retained for audit):

```bash
flags=(-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror)
w=/tmp/opencode/m5-d-witness
historical=$w/historical-r23
archive=/tmp/opencode/t72-baseline
source=core-dsp/tests/witnesses/M5StoppedBoundaryM4ParityWitness.cpp

c++ "${flags[@]}" -I"$historical/app/src/main/cpp" \
  -I"$historical/core-dsp/tests/support" -I"$archive/core-dsp/include" \
  "$source" "$historical/app/src/main/cpp/AudioEngine.cpp" \
  build/m5-t5/baseline-release/libcore_dsp.a -pthread \
  -o "$w/live-historical-r23"

c++ "${flags[@]}" -DAUDIO_ENGINE_HOST_TEST -Iapp/src/main/cpp \
  -Icore-dsp/tests/support -Icore-dsp/include "$source" \
  build/m5-t7/release/CMakeFiles/core_dsp_tests.dir$PWD/app/src/main/cpp/AudioEngine.cpp.o \
  build/m5-t7/release/libcore_dsp.a -pthread \
  -o "$w/live-candidate-r23-final"

"$w/live-historical-r23" "$w/fixture.wav" > "$w/live-historical-r23-final.pcm"
"$w/live-candidate-r23-final" "$w/fixture.wav" > "$w/live-candidate-r23-final.pcm"
```

| Historical parity result | Value |
| --- | --- |
| Compared interleaved samples | 245760 |
| Non-finite samples | 0 / 245760 |
| Reference peak | 0.909931123 |
| Candidate peak | 0.909931123 |
| maxAbs | 0 |
| Historical PCM SHA-256 | `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01` |
| Candidate PCM SHA-256 | `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01` |
| Exit status | 0 |

The historical and candidate PCM artifacts are bitwise identical. This is historical M4 parity, not a
claim based on the current AudioEngine regression suite.

## 6. A13/A14 — existing regression reconciliation

The requested A13/A14 labels differ from the earlier T7.3b.2 handoff, where related arbitration was
reported under A07–A09/A11 and REV-A03. The original checkpoint-A matrix has exactly A01–A16.

### 6.1 A13 transport arbitration

| Scenario | Exact existing witness | Executed assertion/evidence | Coverage class |
| --- | --- | --- | --- |
| Stop concurrent with transition | `AudioEngineM5Transition.StopPublishedDuringDrainPreventsRestart` | One output-open attempt, transport inactive, `Superseded(firstSample + 16)`; helper also requires no Active bundle, no block result and zero effective M5 latency | Unchanged transport arbitration |
| Close concurrent with transition | `AudioEngineM5Transition.ProjectCloseDuringDrainPreventsRestart` | Project context closed, one output-open attempt, transport inactive, `Superseded(firstSample + 16)` | Unchanged transport arbitration |
| Project replacement | `AudioEngineM5Transition.ProjectReplacementDuringDrainPreventsRestart` | Replacement commits project id `replacement`; one output-open attempt; transport inactive; `Superseded(firstSample + 16)` | Unchanged transport arbitration |
| Provisional restart arbitration | `AudioEngineM5Transition.StopDuringDeviceStartRollsBackProvisionalStream` | Provisional stream starts but remains uncommitted; Stop closes it, final transport/playback inactive, transition `Superseded`, late callback returns `Stop` with zeroed output | Unchanged transport arbitration |
| Seek during drained transition | `AudioEngineM5Transition.PendingSeekWinsOverDrainedSampleAndIsNotReplayed` | Pending target 42 wins over the drained sample, is not replayed, and both restarted M4 blocks start at 42 | Seek-specific accepted arbitration |
| Seek versus cancellation | `AudioEngineM5Transition.CompletingEarlierSeekDoesNotClearPendingCancellation` | Completing seek reaches its target; pending cancellation still wins; transition `Superseded(target)` | Unchanged transport arbitration with a seek participant |

### 6.2 A14 recording and overdub preservation

| Scenario | Exact existing witness | Executed assertion/evidence | Coverage class |
| --- | --- | --- | --- |
| Pending recording priority | `AudioEngineM5Transition.PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture` | Recording wins a pending Gain, becomes active, and Gain opens no playback stream; recorded frames 16 | Unchanged transport/recording arbitration |
| Active recording preservation | `AudioEngineM5Transition.PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture` | Input and monitor identities remain unchanged, each `starts == 1`, capture continues across the edit | Unchanged transport/recording arbitration |
| Active M4 overdub preservation | `AudioEngineM5Transition.GainLeavesAnActiveM4OverdubOnTheSameStreams` | Recording and transport stay active; input/output identities and start counts remain unchanged; no transition; recorded frames 16 | Unchanged transport/recording arbitration |
| No automatic capture restart | Both recording witnesses above | Pointer identity, unchanged `starts == 1`, unchanged output-open count and continued capture prove the edit does not close/reopen or restart capture or its monitor | Assertion-level unchanged coverage |

There is no separately named `NoAutomaticCaptureRestart` test; the assertion-level evidence is in the
two witnesses above. There is also no direct concurrent Stop-versus-seek race witness: the accepted
coverage is Stop-versus-transition, seek-versus-cancellation, and the new sequential A12
pending-seek/close path. The requested “stop concurrent with seek **or** transition” scenario is
covered by the committed transition variant.

## 7. Critical deterministic repetitions

Command:

```bash
ctest -j1 --repeat until-fail:25 --output-on-failure \
  -R '^AudioEngineM5Seek\.(RunningSeekResetsDspAtConsumedTarget|LatestPublishedSeekWinsBeforeConsumption|IndependentFxResetSurvivesSeekBoundaries|PendingSeekIsConsumedDuringCloseWithoutReplay)$'
```

| Witness | Repetitions | Result |
| --- | --- | --- |
| `AudioEngineM5Seek.RunningSeekResetsDspAtConsumedTarget` | 25 / 25 | PASS |
| `AudioEngineM5Seek.LatestPublishedSeekWinsBeforeConsumption` | 25 / 25 | PASS |
| `AudioEngineM5Seek.IndependentFxResetSurvivesSeekBoundaries` | 25 / 25 | PASS |
| `AudioEngineM5Seek.PendingSeekIsConsumedDuringCloseWithoutReplay` | 25 / 25 | PASS |

Total executions: **100**. Total CTest time: 4.03 s. Exit status 0. No sleep-based stress test,
uncontrolled background work or isolated RED rebuild was used.

## 8. Final A01–A16 acceptance matrix

| ID | Exact witness / evidence | Relevant assertion or numerical evidence | Executed result and evidence location | Disposition |
| --- | --- | --- | --- | --- |
| A01 | `AudioEngineM5Seek.RunningSeekResetsDspAtConsumedTarget` | RED 0.886626 / 0.870775; GREEN 0 / 0 | Executed in accepted A-R2.1; `/tmp/opencode/d1-red`, candidate log | PASS |
| A02 | D1 witness with duplicate-reset variant in `/tmp/opencode/d1-dup` | First 0; continuation 0.870775; exit 1 | Executed negative variant in accepted A-R2.2; variant absent from candidate | PASS |
| A03 | `AudioEngineM5Seek.LatestPublishedSeekWinsBeforeConsumption` | Only 100 processed; 100→164→228; maxAbs 0; earlier target differs 0.0608211 | Executed A-R2.2; test line 2602 | PASS |
| A04 | `AudioEngineM5Seek.IndependentFxResetSurvivesSeekBoundaries` | Reset before/after publication/after consumption each maxAbs 0; continuing graph differs 0.946656 | Executed A-R2.2; test line 2661 | PASS |
| A05 | `AudioEngineM5Seek.StoppedSeekReadsPreparedPcmAtAbsoluteTarget` | Stopped nonzero target 300; 300→364; maxAbs 0 | Executed A-R2.2; test line 2780 | PASS |
| A06 | `AudioEngineM5Seek.RunningSeekResetsDspAtConsumedTarget` | Running seek target 100; first/continuation maxAbs 0; latency 47 | Executed A-R2.1; test line 2558 | PASS |
| A07 | D1 witness and A12 close witness | Fresh-reference first/continuation maxAbs 0 after seek/close; no stale PDC history | Executed A-R2.1 and A-R2.3; test lines 2558 and 2957 | PASS |
| A08 | `AudioEngineM5Seek.StoppedSeekReadsPreparedPcmAtAbsoluteTarget` | Standalone Glue absolute-coordinate reference maxAbs 0; wrong offset differs 0.116373 | Executed A-R2.2; test line 2780 | PASS |
| A09 | `M5SignalPathTest.DisabledTopologyHasNoLatencyAndDoesNotReadSources`; `...BlockGateKeepsConfigurationButDetachRequiresFreshBorrowedSources`; `...ActiveSignalPathPhysicallyAlignsParallelImpulseAtBothRates`; `...ActiveSignalPathGlueAddsPhysicalDelayAfterParallelSum`; `...ActiveSignalPathPhysicallyAlignsSerialPdcAtBothRates`; `Glue.ImpulseLatencyDryWetAndOutputCeiling` | Physical onset: 0; 12; 47; 59 frames respectively; independent impulse peak at 47 | Executed accepted A-R2.2; `M5SignalPathTest.cpp:184,234,441,482,517`; `GlueTest.cpp:156` | PASS |
| A10 | `Glue.ImpulseLatencyDryWetAndOutputCeiling`; `Glue.RuntimeMixDriveBiasAndBypassAgainstSmoothReference`; `MicroDetune.AlignedBypassAndAcceptedPdc`; M5 Glue physical-delay witness | Bypass retains 47; MicroDetune retains 12 and accepted serial total 59 | Executed accepted A-R2.2; `GlueTest.cpp:156,199`; `MicroDetuneTest.cpp:134` | PASS |
| A11 | `AudioEngineM5Seek.PartitionInvarianceAfterRunningSeek`; `M5SignalPathTest.ActiveSignalPathIsPartitionInvariantAcrossSupportedBlocks` | Three distinct partitions after seek 100, final 228, all maxAbs 0 | Executed accepted A-R2.2; test lines 2893 and `M5SignalPathTest.cpp:829` | PASS |
| A12 | `AudioEngineM5Seek.PendingSeekIsConsumedDuringCloseWithoutReplay` | Stopped 220; restart 220→284→348; fresh-reference maxAbs 0; latency 47; non-finite 0 | Executed A-R2.3; test line 2957; `/tmp/opencode/r23-a12-a16.log` | PASS |
| A13 | A13 arbitration witnesses in section 6.1 | Stop/close/replacement/provisional arbitration results plus seek-specific pending-seek arbitration | Existing regression suite executed 22/22 PASS; `/tmp/opencode/r23-regression.log` | PASS |
| A14 | `AudioEngineM5Transition.PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture`; `AudioEngineM5Transition.GainLeavesAnActiveM4OverdubOnTheSameStreams` | Same capture/monitor identities and start counts; recorded frames 16; no automatic restart | Existing regression suite executed 22/22 PASS; `/tmp/opencode/r23-regression.log` | PASS |
| A15 | `M5StoppedBoundaryM4ParityWitness.cpp` with genuine historical commit/archive | 245760 finite samples; reference/candidate peak 0.909931123; maxAbs 0; identical SHA-256 | Executed A-R2.3; `/tmp/opencode/r23-historical-parity.log` | PASS |
| A16 | `AudioEngineM5Seek.SeekCallbackDoesNotAllocateOrFreeCppObjects` | allocations 0; frees 0; callbacks 2; coordinates 164/228; effective latency 47; finite nonzero PCM | Executed A-R2.3; test line 3042; `/tmp/opencode/r23-a12-a16.log` | PASS |

Running rewind is included as additional accepted seek-transaction evidence:
`AudioEngineM5Rewind.RunningRewindResetsDspAtProjectZero` (test line 2733), target 0,
first/continuation maxAbs 0, latency 47.

## 9. Report reconciliation

1. The original checkpoint-A matrix is **A01–A16**, exactly 16 requirements. Earlier references to
   A01–A18 were incorrect.
2. W04 compares 128 samples per stereo block and 256 interleaved samples across its two blocks;
   the earlier total of 128 was incorrect.
3. A09/A10 are physical impulse/onset witnesses. The separate engine status assertions report
   declared/effective latency 47; neither substitutes for the independent physical-latency proof.
4. W01 is an executed negative variant. W02/W03/W05/W06 contrasts are reference comparisons, not
   rebuilt negative variants.
5. Baseline and candidate CTest JSON manifests were compared by exact test-name set: 750 baseline
   names, 758 candidate names, **0 missing**, 8 added. A count increase alone was not used as proof.

## 10. Exact production diff and final RT source audit

Exact production diff relative to `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`:
`app/src/main/cpp/AudioEngine.cpp`, **19 insertions, 6 deletions**.

Audit result:

- Running seek and running rewind no longer publish a redundant associated FX reset.
- Stopped seek and stopped rewind retain one reset publication, as before.
- `pendingSeekFrame_.exchange(-1)` and `fxResetRequested_.exchange(false, acq_rel)` are existing
  atomic operations. No new production atomic operation is introduced. The change removes one
  redundant control-thread atomic store for a running seek/rewind.
- The independent reset exchange remains unconditional at the active block boundary and cannot be
  skipped by short-circuit evaluation.
- A consumed seek triggers `masterLimiter_.reset()` and `signalPath_.reset()` before processing.
- `closeOutputStream` does not clear `fxResetRequested_`; no independent reset is unconditionally
  cleared during close.
- No production allocation/free, mutex, blocking wait, I/O, JNI, ownership transfer or reclamation
  was added.
- Reset work is bounded: fixed-size limiter/signal-path state, fixed track/bass/tail state and
  fixed M5 stage state; it performs no heap allocation.
- The `daw::test::afterRunningSeekPublication` pointer is defined and called only under
  `#ifdef AUDIO_ENGINE_HOST_TEST`; it is excluded from Android production builds.
- No checkpoint-B fallback latch, prefetch or other new architecture was added.
- D2 remains pending checkpoint B.

Analytical incremental cost: a running seek/rewind performs one fewer atomic boolean store on the
control thread. The required reset is shifted from the following callback to the consumed-seek
callback, so total reset work across the two callbacks is unchanged. Incremental production memory
cost is zero; no object, buffer or ownership lifetime changes. The host-only hook adds no production
storage.

## 11. Build, targeted regression and hygiene

All commands used `build/m5-t7/release` and CTest `-j1` where applicable.

| Check | Result |
| --- | --- |
| Incremental Release target `core_dsp_tests`, `-j2`, `-Wall -Wextra -Wpedantic -Werror` | PASS, exit 0 |
| Focused new seek/rewind family | 8 / 8 PASS, 0.36 s |
| M5 signal-path/Glue/MicroDetune/oversampler/seek/rewind targeted selection | 45 / 45 PASS, 5.16 s |
| Existing `AudioEngineM5Transition` regression suite | 22 / 22 PASS, 0.65 s |
| Broader `AudioEngine` selection | 130 / 130 PASS, 2.96 s |
| Critical repetitions | 100 executions, 0 failures, 4.03 s |
| Historical M4 parity | PASS, exit 0, maxAbs 0 |
| CTest registration preservation | 750 baseline / 758 candidate / 0 missing / 8 added |
| Exact CI clang-format scope and command, clang-format 18.1.8 | PASS, exit 0 |
| `git diff --check` | PASS |
| Full local sanitizer build | not run, by instruction |
| Android build | not run, by instruction |
| Full CTest regression / exact-SHA CI | checkpoint C/Gate, not run |

CI-format command reproduced locally:

```bash
paths=(core-dsp)
if [[ -d app/src/main/cpp ]]; then paths+=(app/src/main/cpp); fi
find "${paths[@]}" -type f \( -name '*.h' -o -name '*.cpp' \) -print0 \
  | xargs -0 -r clang-format --dry-run --Werror
```

## 12. Changed files

- `app/src/main/cpp/AudioEngine.cpp` — accepted D1 correction plus the host-test-only publication
  hook; exact base diff 19 insertions / 6 deletions.
- `core-dsp/tests/AudioEngineRecordingTest.cpp` — 704 insertions / 0 deletions relative to the base;
  accepted D1/W02–W06 witnesses plus the new A12 and A16 witnesses and reusable fixture helpers.
- `docs/handoff/HANDOFF-T7.3B3-A.md` — this accepted A-R2.3 handoff with the architect verdict and
  acceptance evidence summary.

No Kotlin, JNI bridge, export, CI, Gradle or resource-budget files changed. The accepted checkpoint
was committed locally; no push was performed.

## 13. Remaining limitations and preserved risks

- D2, the sticky M4 fallback, remains pending checkpoint B and is deliberately not implemented here.
- A13/A14 are unchanged accepted transport/recording arbitration witnesses, except for the new
  seek-specific A12 witness. There is no separate direct concurrent Stop-versus-seek race test.
- A16 uses the existing explicit C++ allocation/free interposition. It is not a sanitizer result
  and does not claim to instrument direct C-library allocations.
- Historical M4 parity is a host PCM witness; it does not establish hardware or audible position
  correctness.
- Full checkpoint-A architecture remains limited to the seek transaction. This report does not claim
  full M5 acceptance, hardware correctness, audible correctness, full regression, sanitizer success
  or exact-SHA CI success.
- Preserved open risks: `M5-RT-CALLBACK-SERIALIZATION-01`,
  `M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`.
