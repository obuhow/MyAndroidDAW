# M5-T7.3b.3-B2 — Fallback-Latch Lifecycle Witnesses

## 1. Repository identity and scope

- Repository: `/home/obuhow/projects/android-daw`
- Branch: `feat/m5-spec021-signal-path-integration`
- Exact local HEAD: `4c11f5d8d818ea20ac728eff82111b9b574eda88`
- Upstream: `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`
- Main: `8e4b0454335d7c4005952a02d694ab482914a09b`
- Build tree: `build/m5-t7/release`
- Build mode: incremental Release, C++20, `-Wall -Wextra -Wpedantic -Werror`, `-j2`
- Test mode: targeted CTest only, `-j1`

No commit, push, merge, reset, rebase, branch switch or worktree operation was
performed. No full regression, sanitizer build or Android build was run.

This checkpoint adds lifecycle witnesses W01–W06 on top of the accepted B1
fallback-latch correction. There are no B2 production changes. In particular,
there are no Kotlin, JNI, export, CI, preparation, cache, prefetch, ownership or
synchronization changes.

## 2. Reused B1 correction

B1 added one callback-owned `bool m5FallbackLatched_` to `SignalPath` and the
minimum policy-C behavior:

- the first configured M5 processing result other than `Ready` stores its exact
  status and latches complete M4 fallback;
- subsequent callback blocks skip M5 DSP and prepared-source reads;
- ordinary `SignalPath::reset`, running seek, rewind, FX reset, block gating and
  detachment do not clear the latch;
- only a valid successful `SignalPath::configureM5` clears it;
- invalid configuration cannot clear it;
- detached/disabled public state hides obsolete processing status and publishes
  zero M5 latency.

The accepted B1 RED was not rebuilt. Its recorded RED evidence remains exit 8,
automatic re-engagement `47 -> 0 -> 47`, and post-restoration M4 mismatches
`0.603662` and `0.583892`. Its accepted GREEN remains exit 0 with
`47 -> 0 -> 0 -> 0` and exact complete-M4 equality on all three fallback blocks.

## 3. Contract reconciliation

### 3.1 Failure classification

The applicable callback failures are `Missing`, `Stale`, `Invalid` and
`Unavailable`. Existing witness
`M5SignalPathTest.ProjectBassAndWetOwnershipCommitOnlyOnSuccessfulBlock` executes
all four statuses on independent activations and verifies atomic complete-M4
ownership. It passed in the related-suite run.

`Ready` is success. `Disabled` is not a callback failure: normal topology/block
gating prevents a disabled graph from entering the M5 processing branch.

### 3.2 Detached and disabled status

`SignalPath::detachM5` publishes `Disabled`, clears applied topology and makes
`m5LatencySamples()` return zero. The internal latch is deliberately not exposed
as active status while detached. Enabling the block gate cannot revive a detached
borrow or replace `Disabled`.

### 3.3 Activation ownership

The only production `SignalPath::configureM5` call is
`app/src/main/cpp/AudioEngine.cpp:1560`. It is reached through the existing
stopped-boundary selection path after output/callback quiescence. Host-test calls
are the remaining call sites.

Latch ownership therefore remains inside the callback-owned `SignalPath`:

- callback sets it after an M5 processing failure;
- callback reads it before attempting M5 on later blocks;
- stopped-boundary `configureM5` is the only production clear operation.

No atomic, mutex, allocation, I/O, system call, JNI call or ownership transfer was
added to the real-time callback.

## 4. W01–W06 witness matrix

| ID | Exact witness | Sequence | Required result | Executed result |
| --- | --- | --- | --- | --- |
| W01 | `M5SignalPathTest.OrdinaryResetPreservesLatchedCompleteM4Fallback` | Prime M5 → `Unavailable` → restore source → ordinary candidate/reference `reset()` | Reset must not clear latch or resume prepared reads | PASS |
| W02 | `AudioEngineM5Seek.FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind` | Active M5 → range failure → running seek into resident range → actual `requestFxReset()` callback consumption → running rewind | Seek, FX reset and rewind remain complete M4; no automatic recovery | PASS |
| W03 | `AudioEngineM5Seek.ValidStoppedActivationClearsFallbackAndStartsWithFreshHistory` | Establish latch → prove resident seek remains latched → stop/start valid activation → compare first two blocks with independent fresh M5 engine | Valid stopped-boundary activation alone clears latch; no old history leaks | PASS |
| W04 | `M5SignalPathTest.InvalidAndDetachedGraphsHideObsoleteFallbackStatusUntilValidActivation` | Establish `Unavailable` latch → invalid activation → detach/gate enable → disabled config → valid activation | Invalid cannot restore M5; detached state is `Disabled`/0; valid activation recovers fresh | PASS |
| W05 | `M5SignalPathTest.BlockGateCannotCreateOrClearResourceFailureLatch`; existing Glue/MicroDetune bypass witnesses | Healthy gate off/on → failure → source restore → gate off/on → process; separately exercise runtime stage bypass | Healthy gating/bypass does not create latch; toggles cannot clear established latch; bypass retains stage PDC | PASS |
| W06 | `M5SignalPathTest.PreparedRangeBoundariesAreAtomicAndLatchSuppressesFurtherReads` | Fresh activation per range boundary, then failure and return to resident interval on one activation | Exclusive-end rules are exact; failed activation remains latched and suppresses reads | PASS |

The combined B1/B2 CTest selection passed **7/7**.

## 5. Numerical evidence

All `maxAbs` comparisons below use a `2e-6` limit. `referencePeak` proves that
complete-M4 comparisons are non-vacuous. All compared output was finite.

### W01 — ordinary reset

Every block has 64 frames / 128 interleaved samples.

| Block | Resource/result | Declared | Effective | Reference peak | maxAbs | Prepared reads |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `[0,64)` | Ready/M5 | 47 | 47 | 0.222997 | M5 differs as expected | 1 |
| `[64,128)` | Unavailable/complete M4 | 47 | 0 | 0.222997 | 0 | 2 |
| `[128,192)` after source restore and reset | Latched Unavailable/complete M4 | 47 | 0 | 0.222997 | 0 | 2 |

### W02 — real AudioEngine seek, FX reset and rewind

Resident M5 range is `[10,266)`. The crossing block `[234,298)` fails range
preflight as `Missing`. Returning to resident PCM does not recover the activation.

| Block/event | Complete-M4 reference peak | maxAbs | Effective | Prepared reads |
| --- | ---: | ---: | ---: | ---: |
| Failure `[234,298)` | 1.000000 | 0 | 0 | 2 |
| Running seek `[100,164)` | 0.989121 | 0 | 0 | 2 |
| Independent FX reset `[164,228)` | 1.000000 | 0 | 0 | 2 |
| Running rewind `[0,64)` | 0.851014 | 0 | 0 | 2 |

Declared topology remains 47 throughout. The failed range preflight occurs before
the resident PCM read; all later blocks skip M5 because the latch is set.

### W03 — valid stopped-boundary activation

Before stop/start, the resident block at target 100 remains exact complete M4
(`referencePeak=0.989121`, `maxAbs=0`, two prepared reads total). After a valid
stopped-boundary stop/start, the first two M5 blocks exactly match a separately
constructed fresh M5 engine:

| Block | Declared | Effective | maxAbs | Candidate prepared reads |
| --- | ---: | ---: | ---: | ---: |
| `[100,164)` | 47 | 47 | 0 | 3 |
| `[164,228)` | 47 | 47 | 0 | 4 |

### W04 — invalid, detached and valid activation

| State/block | Status | Declared/effective | Reference peak | Candidate peak | maxAbs | Non-finite |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| Invalid activation, `[64,128)` | Invalid | 0/0 | 0.247487 | 0.247487 | 0 | 0 |
| Detached and gate re-enabled | Disabled | 0/0 | n/a | n/a | n/a | n/a |
| Valid activation, `[0,64)` | Ready | 47/47 | 0.344717 | 0.344717 | 0 | 0 |

The invalid graph does not read the obsolete borrow. Detachment remains disabled
even when the block gate is enabled. Valid activation then performs one new source
read and matches an independently prepared fresh path exactly.

### W05 — block gate and runtime bypass

Each gate block has 32 frames / 64 interleaved samples.

| Block | Status | Declared/effective | Reference peak | maxAbs | Prepared reads |
| --- | --- | --- | ---: | ---: | ---: |
| Healthy gate off `[0,32)` | Disabled | 47/0 | 0.219203 | 0 | 0 |
| Injected failure `[32,64)` | Unavailable | 47/0 | 0.219203 | 0 | 2 |
| Gate off/on after restore `[64,96)` | Latched Unavailable | 47/0 | 0.219203 | 0 | 2 |

The healthy off/on transition returns to `Ready` and 47 before failure, proving
that gate bypass did not create a latch. After failure, toggling cannot clear the
latch and no third read occurs.

Existing runtime stage witnesses also passed:

- `Glue.RuntimeMixDriveBiasAndBypassAgainstSmoothReference`
- `MicroDetune.AlignedBypassAndAcceptedPdc`

These retain the stage-declared PDC while bypassed and do not involve fallback
classification.

### W06 — prepared-range boundaries

Prepared interval is `[64,192)`. Every scenario starts with a fresh activation.

| Scenario/block | Result | Declared/effective | Reference peak | maxAbs | Prepared reads |
| --- | --- | --- | ---: | ---: | ---: |
| Contained `[64,96)` | Ready | 47/47 | 0.234808 | M5 differs as expected | 1 |
| Ends exactly at exclusive end `[160,192)` | Ready | 47/47 | 0.234808 | M5 differs as expected | 1 |
| Starts at exclusive end `[192,224)` | Missing | 47/0 | 0.234808 | 0 | 0 |
| Crosses exclusive end `[176,208)` | Missing | 47/0 | 0.234808 | 0 | 0 |
| Before start `[32,64)` | Missing | 47/0 | 0.234808 | 0 | 0 |

On the sticky sequence, a healthy resident block performs one read, crossing
`[176,208)` latches `Missing`, and returning to resident `[96,128)` remains exact
complete M4 (`maxAbs=0`) with the read count still one.

## 6. Related and compatibility verification

| Check | Result |
| --- | --- |
| Incremental strict Release build, `core_dsp_tests -j2` | PASS |
| B1 + B2 fallback lifecycle witnesses | PASS, 7/7 |
| `M5SignalPathTest`, `SignalPathTest`, `SignalPathBusTest` | PASS, 65/65 |
| Accepted checkpoint-A seek/rewind witnesses | PASS, 8/8 |
| `AudioEngineM5StoppedBoundary.*` | PASS, 20/20 |
| Glue/MicroDetune runtime bypass witnesses | PASS, 2/2 |
| B04/B05/B07/B08/B09 compatibility selection | PASS, 6/6 |
| `clang-format --dry-run --Werror` on changed C++ | PASS |
| `git diff --check` | PASS |
| Full regression | Not run, by instruction |
| ASan/UBSan/TSan | Not run, by instruction |
| Android build | Not run, by instruction |

Checkpoint-A exact witnesses:

1. `AudioEngineM5Seek.RunningSeekResetsDspAtConsumedTarget`
2. `AudioEngineM5Seek.LatestPublishedSeekWinsBeforeConsumption`
3. `AudioEngineM5Seek.IndependentFxResetSurvivesSeekBoundaries`
4. `AudioEngineM5Seek.StoppedSeekReadsPreparedPcmAtAbsoluteTarget`
5. `AudioEngineM5Seek.PartitionInvarianceAfterRunningSeek`
6. `AudioEngineM5Seek.PendingSeekIsConsumedDuringCloseWithoutReplay`
7. `AudioEngineM5Seek.SeekCallbackDoesNotAllocateOrFreeCppObjects`
8. `AudioEngineM5Rewind.RunningRewindResetsDspAtProjectZero`

## 7. B04/B05/B07/B08/B09 traceability

| ID | Exact executed witness | Relevance to B2 | Result |
| --- | --- | --- | --- |
| B04 | `AudioEngineM5Transition.FailedRefreshKeepsActiveAndItsLatency` | Preparation failure cannot overwrite the currently active identity or its latency | PASS |
| B05 | `AudioEngineM5Transition.ContinuousEditsRenderOnlyLatestAndRestartM4Once` | Controlled transition still restarts complete M4 exactly once and matches its oracle | PASS |
| B07 | `AudioEngineM5Lifecycle.ReplacementsBoundPendingAndActiveSnapshotRetention`; `AudioEngineM5Deferred.BackpressureRetainsOnlyLatestMetadataUntilPump` | Latch changes do not alter bounded pending/active snapshot retention or latest-intent ownership | PASS |
| B08 | `AudioEngineM5Lifecycle.LateReadyCannotReplaceNewReadyOrFailure`; `M5RenderCoordinatorTest.OldReadyFailureAndResourceLimitCannotOverwriteNewReady` | Late Ready cannot overwrite newer Ready/failure state or active ownership | PASS |
| B09 | `M5RenderCoordinatorTest.OldReadyFailureAndResourceLimitCannotOverwriteNewReady` | Late Failed/ResourceLimited cannot overwrite current Ready/Active state | PASS |

## 8. Registration preservation

The accepted pre-B1 baseline was 758 registrations. Accepted B1 added only
`M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History`, producing 759.
B2 adds exactly six registrations:

1. `AudioEngineM5Seek.FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind`
2. `AudioEngineM5Seek.ValidStoppedActivationClearsFallbackAndStartsWithFreshHistory`
3. `M5SignalPathTest.OrdinaryResetPreservesLatchedCompleteM4Fallback`
4. `M5SignalPathTest.InvalidAndDetachedGraphsHideObsoleteFallbackStatusUntilValidActivation`
5. `M5SignalPathTest.BlockGateCannotCreateOrClearResourceFailureLatch`
6. `M5SignalPathTest.PreparedRangeBoundariesAreAtomicAndLatchSuppressesFurtherReads`

Current CTest count is therefore **765**. The cumulative source diff contains the
one B1 registration plus these six B2 registrations and contains no removed
`TEST`/`TEST_F` declaration. Thus all 759 accepted current names are preserved;
there are no deletions or renames.

`build/m5-t5/baseline-release` currently exposes only 537 registrations and is an
older build tree, not the stated 758-name checkpoint baseline. It was not used to
claim exact checkpoint name equality. Registration accounting instead uses the
accepted B1 record, the current 765-name CTest list and the additive-only source
diff.

## 9. Changed files and explicit exclusions

Cumulative uncommitted B1/B2 source changes:

- `core-dsp/include/dsp/SignalPath.h` — one B1 callback-owned latch boolean.
- `core-dsp/src/SignalPath.cpp` — B1 set/check/valid-activation-clear behavior.
- `core-dsp/tests/M5SignalPathTest.cpp` — B1 and B2 witnesses; retained legacy
  registration name documents policy-C semantics.
- `core-dsp/tests/AudioEngineRecordingTest.cpp` — W02/W03 production-lifecycle
  host witnesses only.
- `docs/handoff/HANDOFF-T7.3B3-B1.md` — accepted B1 record, untracked.
- `docs/handoff/HANDOFF-T7.3B3-B2.md` — this record.

`app/src/main/cpp/AudioEngine.cpp` and `AudioEngine.h` are unchanged. No automatic
M5 recovery, M4 latency compensation, crossfade, history migration, preroll,
prefetch or new ownership mechanism was introduced. The accepted initial
effective-latency transition from 47 to 0 remains status-derived and is not a
physical-latency claim.

## 10. Conclusion

W01–W06 provide executable coverage for ordinary reset, running seek, independent
FX reset, rewind, stopped-boundary reactivation, invalid activation, detach,
disabled publication, block gating, runtime stage bypass and prepared-range edge
semantics. The B1 latch behavior remains callback-bounded, and no B2 production
change was needed.
