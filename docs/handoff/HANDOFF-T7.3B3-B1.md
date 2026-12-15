# M5-T7.3b.3-B1 — Executable D2 RED/GREEN and Minimal Fallback Latch

## 1. Repository identity and scope

- Repository: `/home/obuhow/projects/android-daw`
- Branch: `feat/m5-spec021-signal-path-integration`
- Exact baseline/local HEAD: `4c11f5d8d818ea20ac728eff82111b9b574eda88`
- Parent and implementation/integration remote heads:
  `74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`
- Main: `8e4b0454335d7c4005952a02d694ab482914a09b`
- Baseline state: clean; local branch one accepted commit ahead of remote.
- Build tree: `build/m5-t7/release`, Release, C++20,
  `-Wall -Wextra -Wpedantic -Werror`, `-j2`.
- No commit, push, merge, rebase, branch switch or worktree operation was performed.

This checkpoint implements one D2 numerical witness and the minimum Policy C
fallback latch. It does not implement the complete checkpoint-B acceptance suite.

## 2. D2 reproduction and witness

New witness:

`M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History`

The public seam is `SignalPath::process`. The witness reuses the existing
`IndexedPcm`/`indexedPcm` fixture and adds a mutable `M5PcmStatus` to that fixture.
No resource simulator or test framework was added.

Configuration and sequence:

- 48 kHz, stereo, 64-frame blocks.
- Valid prepared Bass PCM and enabled Glue with declared latency 47 frames.
- Glue mix 0.65, nonzero position-dependent prepared Bass and distinguishable
  nonzero position-dependent live Bass.
- Ordinary stereo reverb enabled with a nonzero Bass send, so the complete M4
  dry/wet history is exercised.
- Three successful M5 blocks prime M5 DSP and delay history.
- At project frame 192, `IndexedPcm::status` changes from `Ready` to
  `Unavailable`; the ordinary prepared PCM read returns that status.
- At project frame 256, that same resource is explicitly restored to `Ready`.
- Project coordinates continue 64 frames per block throughout.

The independent complete-M4 reference is a separately prepared `SignalPath` with
no M5 configuration. It processes every identical live-input block in order from
project frame 0, with the same reverb settings and continuous M4 DSP history. It
is not reset or freshly constructed at the failure boundary.

The previous test
`M5SignalPathTest.FailedPreparedReadFallsBackAtomicallyAndRecovers` explicitly
expected automatic M5 recovery. Its exact registered name was retained to
preserve the baseline registration, but its final assertion now expects complete
M4 and `Unavailable`, as required by Policy C.

## 3. Executed RED

Production code was unchanged for RED.

Command:

```bash
ctest --test-dir build/m5-t7/release \
  -R '^M5SignalPathTest\.ResourceRecoveryDoesNotResumeLatchedM5History$' \
  --output-on-failure
```

Result: **FAIL**, CTest exit status **8**, 0/1 passed.

Observed original behavior:

| Project frames | Resource | Last block result | Declared | Effective | Reference peak | Candidate peak | maxAbs | Non-finite |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `[0,64)` | Ready | Ready / M5 | 47 | 47 | 0.272970 | 0.448526 | 0.710289 | 0 |
| `[64,128)` | Ready | Ready / M5 | 47 | 47 | 0.272970 | 0.417260 | 0.676550 | 0 |
| `[128,192)` | Ready | Ready / M5 | 47 | 47 | 0.272970 | 0.388154 | 0.647520 | 0 |
| `[192,256)` | Unavailable | Unavailable / complete M4 | 47 | 0 | 0.272970 | 0.272970 | 0 | 0 |
| `[256,320)` | Ready restored | **Ready / M5 resumed** | 47 | **47** | 0.272970 | 0.362819 | **0.603662** | 0 |
| `[320,384)` | Ready | **Ready / M5 continued** | 47 | **47** | 0.272970 | 0.324359 | **0.583892** | 0 |

The exact failure boundary is frame 192. The failed block is exact complete M4.
Resource restoration is explicit at frame 256. The original implementation then
incorrectly re-engages M5, producing the defective effective-latency sequence
`47 -> 0 -> 47` and a nonzero numerical mismatch against complete M4.

This witness proves unintended M5 re-engagement. It does **not** separately claim
that the resumed mismatch isolates stale-history effects from the expected M5/M4
topology difference.

## 4. Minimal production correction

Production diff:

- `core-dsp/include/dsp/SignalPath.h`: one callback-owned boolean,
  `m5FallbackLatched_`.
- `core-dsp/src/SignalPath.cpp`:
  - a successful `configureM5` clears the latch;
  - `process` attempts M5 only while the latch is clear;
  - the first non-Ready M5 processing result stores its existing reason/status and
    sets the latch before the complete M4 fallback is processed;
  - `setM5BlockEnabled` cannot overwrite the latched failure status.

Exact production numstat relative to the baseline: 7 insertions, 2 deletions.
`AudioEngine.cpp` was not changed because its existing activation call site invokes
`SignalPath::configureM5` only while both operation locks are held and after output
preparation at the stopped-boundary lifecycle. That is already the required
callback-quiesced reset boundary.

### Ownership and lifetime contract

- Owner: the callback-owned `SignalPath` instance.
- Set: synchronously in `SignalPath::process`, immediately after the first
  configured M5 processing attempt returns non-Ready and before any later block.
- Effect: subsequent blocks skip all M5 DSP/resource reads and execute complete M4.
- Ordinary `SignalPath::reset`, running seek, rewind and independent FX reset do
  not touch the latch.
- Runtime block gating does not set the latch and cannot clear an established one.
- `detachM5` does not clear it.
- Only a new **valid** successful `configureM5` clears it. That method is documented
  and used as a stopped-boundary operation; the AudioEngine caller has already
  quiesced the callback before activation.
- The requested/applied M5 configuration and its declared 47-frame topology remain
  distinct from the last-block `Unavailable` result and zero effective latency.

## 5. Executed GREEN and numerical result

Commands:

```bash
ctest --test-dir build/m5-t7/release \
  -R '^M5SignalPathTest\.ResourceRecoveryDoesNotResumeLatchedM5History$' \
  --output-on-failure

./build/m5-t7/release/core_dsp_tests \
  --gtest_filter=M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History
```

Result: **PASS**, exit status 0.

Requested and applied activation topology are Glue for the activation lifetime;
the last-block processing result determines whether effective processing is M5 or
complete M4. Every block has 64 frames / 128 interleaved samples.

| Project frames | Resource | Requested/applied activation | Processing result | Declared | Effective | Reference peak | Candidate peak | maxAbs | NaN/Inf |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `[0,64)` | Ready | Glue / Glue | M5 Ready | 47 | 47 | 0.272970 | 0.448526 | 0.710289 | 0 |
| `[64,128)` | Ready | Glue / Glue | M5 Ready | 47 | 47 | 0.272970 | 0.417260 | 0.676550 | 0 |
| `[128,192)` | Ready | Glue / Glue | M5 Ready | 47 | 47 | 0.272970 | 0.388154 | 0.647520 | 0 |
| `[192,256)` | Unavailable | Glue / Glue | complete M4, Unavailable | 47 | 0 | 0.272970 | 0.272970 | 0 | 0 |
| `[256,320)` | **Ready restored** | Glue / Glue | complete M4, latched Unavailable | 47 | 0 | 0.272970 | 0.272970 | 0 | 0 |
| `[320,384)` | Ready | Glue / Glue | complete M4, latched Unavailable | 47 | 0 | 0.272970 | 0.272970 | 0 | 0 |

Required comparison blocks `[192,256)`, `[256,320)` and `[320,384)` are all
non-vacuous (`referencePeak=0.272970`), finite, and exact against the continuous
complete-M4 reference (`maxAbs=0`, tolerance `2e-6`). The corrected effective
latency sequence is `47 -> 0 -> 0 -> 0`. These are status-derived effective
latencies, not claimed physical latency measurements.

## 6. RT source audit

The production callback change consists of bounded boolean reads/writes and one
branch. It adds no allocation/free, growing container, lock, condition variable,
blocking wait, I/O, system call, JNI, ownership transfer, reclamation, worker join,
PCM copy or unbounded work. The latch is not accessed atomically across threads:
it is callback-owned, and its only non-callback reset occurs after the existing
stopped-boundary callback-quiescence barrier. No lock ordering or resource budget
changed; no resource generation was added.

## 7. Build and targeted verification

Final results after formatting and the final rebuild:

| Check | Result |
| --- | --- |
| Incremental Release `core_dsp_tests`, `-j2`, strict warnings as errors | PASS, exit 0 |
| D2 witness | PASS, 1/1 |
| `M5SignalPathTest`, `SignalPathTest`, `SignalPathBusTest` | PASS, 61/61 |
| Eight accepted AudioEngine M5 seek/rewind witnesses | PASS, 8/8 |
| `clang-format --dry-run --Werror` on changed C++ files | PASS |
| `git diff --check` | PASS |
| Full regression | Not run, by instruction |
| Sanitizer builds | Not run, by instruction |
| Android build | Not run, by instruction |

Eight checkpoint-A witnesses:

1. `AudioEngineM5Seek.RunningSeekResetsDspAtConsumedTarget` — PASS
2. `AudioEngineM5Seek.LatestPublishedSeekWinsBeforeConsumption` — PASS
3. `AudioEngineM5Seek.IndependentFxResetSurvivesSeekBoundaries` — PASS
4. `AudioEngineM5Seek.StoppedSeekReadsPreparedPcmAtAbsoluteTarget` — PASS
5. `AudioEngineM5Seek.PartitionInvarianceAfterRunningSeek` — PASS
6. `AudioEngineM5Seek.PendingSeekIsConsumedDuringCloseWithoutReplay` — PASS
7. `AudioEngineM5Seek.SeekCallbackDoesNotAllocateOrFreeCppObjects` — PASS
8. `AudioEngineM5Rewind.RunningRewindResetsDspAtProjectZero` — PASS

CTest registrations: baseline 758, candidate 759. All 758 baseline names are
preserved; the only addition is
`M5SignalPathTest.ResourceRecoveryDoesNotResumeLatchedM5History`.

## 8. Changed files

- `core-dsp/include/dsp/SignalPath.h`
- `core-dsp/src/SignalPath.cpp`
- `core-dsp/tests/M5SignalPathTest.cpp`
- `docs/handoff/HANDOFF-T7.3B3-B1.md`

No Kotlin, JNI, export, CI, AudioEngine, cache-root, preparation-pump, prefetch,
resource-ownership or synchronization file changed.

## 9. Remaining B2/B3 work and limitations

- The complete checkpoint-B lifecycle/failure acceptance matrix is not implemented.
- No separate new witness was added for every latch-preserving reset, seek, rewind,
  block-gate and detach transition; this B1 witness covers the deterministic D2
  failure/restoration path, while source ownership establishes the minimal contract.
- No automatic M5 recovery, history migration, preroll, crossfade, M4 latency
  compensation or new seek-prefetch scheduling was added.
- The initial emergency transition from effective latency 47 to 0 remains the
  explicitly accepted limitation.
- The witness does not claim hardware, audible or physical latency measurement and
  does not isolate stale-history PCM effects separately from M5 re-engagement.
- Full regression, sanitizers, Android builds and exact-SHA CI remain for later
  checkpoint/gate verification.
