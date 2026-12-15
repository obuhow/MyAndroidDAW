# M5-T7.3b.3-R2 — Harmonic endpoint interval and graph state contracts

## Baseline

The source branch `feat/m5-spec021-signal-path-integration` was based on the R1
checkpoint `04a6378d7295c755a493bb0ffaa6c408d83ca62e`
(`fix(m5): distinguish invalid coordinates from resource failures (#T7.3b.3-R1)`).
The integration target `origin/feat/m5-adaptive-acoustics` stayed at
`74eadf3a57faac1a33b6cdacee98f0bc88d8f49c`. The pre-edit Release manifest in
`build/m5-t7/release` listed 769 registrations.

## Focused re-audit findings addressed

- A. The harmonic context exclusive end was computed as `sample + 512`.
  `hasValidBlockCoordinates` admits block starts up to
  `INT64_MAX - frames`, so a start in the last hop could overflow the signed
  64-bit interval. `GhostHarmonySelector::updateContext` does not guard caller
  overflow: the wrapped negative end made `sample >= validUntil` true and
  withdrew an otherwise accepted context. `KeysTailControl::kMaxProjectSample`
  (`INT32_MAX`) is only a prepared-tail bound, not the project domain.
- B. `InvalidCoordinateDoesNotLatchResourceFallback` checked only silence,
  read count, status and latency across a rejected coordinate. Tap
  observations and the smoothed style amount were not observed, so the
  "graph state untouched" contract was only partially evidenced.
- C. `HANDOFF-T7.3B3-R1.md` documented the Stale restoration `maxAbs` as
  `7.45e-9`. Recomputing the per-status worst over every restored row in
  `/tmp/opencode/t733-r1/targeted.log` gives `1.49012e-8` for Stale (all four
  statuses reach `1.49012e-8`); the value is still inside the `2e-6`
  tolerance.

## Changes

### A. Endpoint harmonic interval

`M5SignalPath::process` now limits the effective harmonic hop to the interval
that remains after the current sample:

```cpp
const auto remaining = std::numeric_limits<std::int64_t>::max() - sample;
const auto hop = std::min<std::int64_t>(512, remaining);
selector_.updateContext(harmonic, sample, sample + hop);
```

This keeps the exclusive-end semantics, the existing frame validation, the
selector's `kMaxHop` check, resource classification and Policy C unchanged. It
is integer arithmetic and a branch only: no allocation, lock, I/O, syscall or
JNI enters the callback.

The new witness
`M5SignalPathTest.HarmonicValidityClampsAtRepresentableProjectEndpoint` runs
harmonic processing with real control providers up to the representable
endpoint (`origin = INT64_MAX - 511`), with the last accepted vocal hop ending
exactly at `INT64_MAX`. Its independent reference is the same relative sequence
at ordinary coordinates (`origin = 10240`). It asserts:

- the endpoint block is `Ready` with M5 applied and no fallback;
- the harmonic and modulation providers are actually read;
- the ghost output contributes to the endpoint block (bypass comparison);
- the next block, which starts at the exhausted cursor `INT64_MAX`, is rejected
  before any lookup (correct project advancement);
- PCM is finite, the reference peaks above `1e-3`, and endpoint/reference
  `maxAbs` stays within `2e-6`.

With the clamp removed the witness fails at `maxAbs = 0.00337619`; with the
clamp present it passes.

### B. Tap and style preservation

`InvalidCoordinateDoesNotLatchResourceFallback` now also carries:

- a Tap buffer (`setTapBuffer`) on a track with `sourceTrackIndex`, asserting
  the tap samples and `tappedFrames()` survive every rejected call;
- a Keys track with a preset cut and a SmartReverb send, so the smoothed style
  amount is both audible in the return and observable through
  `styleAmount()`; the candidate must match the uninterrupted reference;
- `IndexedPcm::lastSample`, so the prepared-read coordinate is checked;
- a second call after the malformed `-1` without resetting the coordinate: a
  consumed interval would have advanced it to `frames-1` and the call would be
  accepted; it must still be rejected;
- two further accepted blocks with intensity `0.25` and `0.0`, compared with
  the reference (`maxAbs <= 2e-6`).

The original assertions, test name and the independent uninterrupted reference
are preserved.

### C. Documentation metric

`HANDOFF-T7.3B3-R1.md` now records the measured Stale worst restoration
`maxAbs` as `1.49012e-8` instead of `7.45e-9`. The other cells were already the
rounded worst values (`1.49e-8`); the table was checked against the targeted
log.

## Verification

- Incremental Release build in `build/m5-t7/release` (`-j2`, strict
  `-Wall -Wextra -Wpedantic -Werror`): clean.
- Full `ctest --test-dir build/m5-t7/release -j1`: 770/770 passed in 80.03 s,
  zero skipped or disabled. All 769 baseline registrations are preserved; the
  only addition is the new endpoint witness.
- New and strengthened tests repeated 25× (`--gtest_repeat=25`): 50/50 OK.
- `clang-format --dry-run --Werror` (18.1.8) on both changed C++ files: pass;
  `git diff --check`: clean.
- Sanitizer evidence (ASan/UBSan, TSan) is produced by the established CI
  workflows; no local sanitizer build was run (RESOURCE-GUARD-02).

## Constraints

- No CI workflow file changed.
- The integration branch was not updated.
- No merge to `main`, no release tag.
- RT invariant preserved: the callback change is arithmetic and control flow
  only.

## Classification

All three findings are addressed. The focused independent re-audit accepted
candidate `cbd58d755265bebda7dbdac33c224c523c77bd47`; the exact-SHA mandatory CI
run passed 5/5, and the independent Release regression passed 770/770 with all
769 R1 registrations preserved. The acceptance and verification boundaries are
recorded in [ACCEPTANCE-T7.3B3.md](ACCEPTANCE-T7.3B3.md).
