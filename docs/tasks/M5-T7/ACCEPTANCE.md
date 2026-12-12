# Acceptance CI-01

Mandatory:
- Full Release CTest pass on exact SHA.
- ASan+UBSan with leak detection status recorded.
- TSan pass.
- 5-min storage witness pass.
- 30-min storage witness pass (test quota 32GiB).
- Aggregate memory accounting.
- Production quota admission recorded.
- verification-report.json artifact.

Evidence: CI artifacts, not local runs.

## T7.1 Acceptance Record

Status: `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

Accepted SHA: `bb647ea1ec0820b6859197cea93287a7af047697`.

Evidence (historical vs current-SHA):
- Smoke R7: CI #48726678342 (historical, SHA 9893438f94887fbcf90e5365f466adcd36609302), PASS.
- Storage 5 min R8: CI #48734619593 (historical, SHA f3facf55b37a1f9f28426c8f15b4f9754da5c491), PASS, 14400000 PCM frames.
- Storage 30 min R8: CI #48738155079 (historical, SHA dfaa33d0bbaefc82685c39b87c84847d69176b5b), PASS, 86400000 PCM frames.
- Final Linux CI: #48744234856 (current SHA), PASS.
- Final Fast Feedback CI: #48744234975 (current SHA), PASS.
- Final Extended CI: #48744234765 (current SHA), storage witness PASS; aggregate report FAIL.

Verified metrics:
- Dry/wet bitwise equality: verified.
- Actual bass transitions: 79 / 479.
- Actual wet-generation lifecycle: verified.
- Peak RSS: 14608 / 15712 KiB.
- Production disk quota: 1 GiB.
- Test-only long witness quota: 32 GiB.

Changes after accepted long witnesses limited to CI configuration and formatting (dsp-extended.yml; M5StorageWitness.cpp clang-format).

Unverified / not marked PASS:
- Aggregate report correction remains a T7.4 obligation; do not mark aggregate memory compliance PASS.
- Aggregate memory accounting (T7.2/T7.3).
- Production quota admission recording.
- verification-report.json artifact (pending Extended CI completion).

Open obligations:
- T7.2: SignalPath DSP state and PDC memory accounting.
- T7.3: worker, resident PCM, timeline/index and active/pending/retiring bundle memory accounting.
- T7.4: aggregate 224 MiB verification and final complete CI.
- T9: Android hardware performance and HIL.

## T7.2 local offline verification checkpoint

Status: `LOCAL_QA_CHECKPOINT_CI_UNVERIFIED`.

Base SHA: `73bf4c1a9f4d067974eee29b74714bf7fdae1a54`.

Local evidence (not a substitute for CI acceptance):
- Production fix commit: `5242093`, prepared PCM is routed to Bass and the
  caller Riff bus remains the Riff adaptive input.
- Historical QA commit: `974eafc`.
- Follow-up production fix: `1c9d799fb16b48036f3ddc375edf0bb10504ff1e`.
- Code/QA candidate: `fb706b4ce559ed4682f8ca1ce172db2fd88b0de0`
  (`test(m5): verify active signal path routing and physical latency (#T7.2-QA)`).
- Historical independent M4 baseline: 56/56 `SignalPathTest` and
  `LiveExportParityTest` tests passed from `build/m5-t5/baseline-release`.
- Targeted Release subset on the code/QA candidate: 27/27 passed with `-j1`,
  including 17 `M5SignalPathTest` cases, three harmonic-return RT cases, four
  Breath/Glue RT cases, and three Keys routing/tail RT cases. Focused harmonic
  and stopped-reset tests passed 2/2; the M4 `SignalPathTest` and
  `LiveExportParityTest` subset passed 56/56 in the same candidate build.
- Active tests cover prepared Bass routing, Riff isolation, atomic fallback
  and recovery, physical parallel/serial PDC at 44.1/48 kHz, and partition
  invariance for 1/64/128/256/511/512/1024/4096 frames against `2e-6`.
- RT suites: 10/10 passed, with zero processing allocations/frees where instrumented.
- The configured active `SignalPath::process()` host witness reports zero
  allocation/free calls over eight warmed 4096-frame blocks.
- ASan/UBSan local build was stopped after the harness timeout while compiling the final test
  object; no compiler diagnostic was emitted. CI evidence is required.
- TSan was not run locally; CI evidence is required.
- Integrated production M5 Live/Export numerical parity is `UNVERIFIED`; no
  production `configureM5()` publication call site exists yet and T7.3 owns
  publication/wiring. The separate local M4-off PCM comparison is below.
- Full CI, ASan/UBSan, TSan, aggregate memory, production quota admission,
  Android performance, and HIL remain `UNVERIFIED` in this offline session.
- Memory measurements are partial prepared-capacity accounting only; aggregate memory
  compliance remains unresolved and belongs to T7.4.

Historical T7.1 Final Extended CI status: storage witness PASS; aggregate
report FAIL. Aggregate report correction remains a T7.4 obligation.

### Offline follow-up

- RED → GREEN: with MicroDetune enabled, the ordinary reverb return arrived
  11/12 samples early at 44.1/48 kHz (`maxAbs = 0.00149155327` before the fix).
  The regression compares both channels against an independently assembled
  dry plus standalone `StereoReverb` return shifted by the expected offset,
  and repeats after reset. The fix aligns the live return before Glue.
- RED → GREEN: a stale KeysTail was read and leaked `0.125` into the output.
  Runtime now rejects an unready prepared configuration before calling its PCM
  providers. A ready tail is included once and replaces only the Keys send;
  stale and missing tails preserve both conventional sends through fallback.
- RED → GREEN: after both timelines validated, the active path differed from
  the standalone Resonator/Ghost sum by `2.913177e-6` at the first failing
  interleaved sample (14434). Ghost rejected the selector's commands because
  its revision was never initialized. With the renderer revision set during
  prepare, both active output channels match dry Vocal plus the two nonzero
  returns, summed once and delayed 12 samples at 48 kHz, within `2e-6`.
- Stopped reset/seek clears pending PDC and reads prepared PCM at the new
  sample with the expected 59-sample serial delay.
- Independent M4-off PCM comparison: the same 48 kHz driver was built against
  the historical `b260ea120e5cdf8fee57831a167b62c1b6b933d4` headers/library
  (`build/m5-t5/baseline-release`) and current Release library. The driver used
  overlapping Vocal/Keys/Other with pan, gain, mute and solo transitions, static
  carving, style intensity/A/B, ordinary and SmartReverb, limiting and tail drain.
  245,760 interleaved samples matched bit for bit (`maxAbs = RMS = 0`, no length
  difference or first mismatch). PCM SHA-256:
  `e3a0736956a35e17bac9aa8824e04ee2573e23551d5808373bc4301d7d90e061`.
  The local probe and PCM are under `/tmp/opencode/t72-baseline/`.
- Host prepared capacity at 48 kHz: `sizeof(SignalPath) = 218,776`,
  `sizeof(M5SignalPath) = 3,034,568`; instrumented ordinary `operator new`
  requested 4,638,160 bytes in 92 calls during `prepare()` (includes the
  M5 object and indirect M4 allocations), and 480 bytes in 10 calls during
  active `configureM5()` (five stereo 12-frame lines). Requested bytes exclude
  allocator metadata and borrowed PCM/control storage.
- Host benchmark, Ryzen 7 7840H Release, 48 kHz, three tracks, active MicroDetune,
  wet Glue, ordinary reverb and limiter; 50 warmup and 500 measured callbacks:

  | Frames | Median µs | p95 µs | Max µs |
  | ---: | ---: | ---: | ---: |
  | 128 | 35.63 | 40.38 | 92.60 |
  | 256 | 71.63 | 77.89 | 110.83 |
  | 512 | 142.67 | 160.60 | 205.06 |

`UNVERIFIED`: nonzero stopped-seek state reconstruction, production Live/Export
M5 parity, aggregate memory, Android/HIL and required CI on the new candidate.
Architect verdict: `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

## T7.2 Acceptance Record

Accepted code SHA: `6d63a14b8fb3056cf2516a71fc6afc18e78466c9`.

- Standard CI #48908152978: 5/5 PASS.
- Extended CI #48908152957: Release, ASan+UBSan, TSan and Storage Witness PASS;
  Aggregate report FAIL.
- Fast Feedback #48908153015: 3/3 PASS.
- T7.2-R1 ASan stack-buffer-overflow resolved.
- Stereo buffer contract documented.
- Non-Ready preflight occurs before PCM reads.
- Historical active M5 partition witness: `maxAbs=0`, `RMS=0`, non-finite=0.
- Physical PDC and routing evidence recorded by T7.2-QA.

Remaining UNVERIFIED criteria: complete production Live/Export parity, aggregate
memory compliance, production quota admission, nonzero stopped-seek state
reconstruction, Android/HIL acceptance, and T7.3/T7.4 criteria. Do not claim
complete production parity, aggregate memory compliance, or HIL acceptance.
The preceding T7.2 acceptance record predates T7.3a and is retained as
historical evidence; the current T7.3a submission record follows below.

## T7.3a submission record

Status: `T7_3A_SUBMITTED_FOR_CI`.

Base SHA: `6dc0175de7c0a8fe7f31276bd467d0e24b689bc3`.

The candidate implements the immutable render-bundle coordinator and its
preparation lifecycle. The contract includes monotonically advancing bundle
generations, current-identity validation for worker completion, latest-request
wins coalescing, bounded resident capacity, quota admission without partial
reservation, terminal cancellation/failure release, stopped-boundary
activation, acknowledged retirement, and copied active configuration.

The coordinator deliberately remains non-atomic and non-RT: M5Quota and the
coordinator are used only by control/worker code, while the callback consumes
published immutable data through the existing boundary contract. Active
configuration copies are valid only for the active identity; the caller keeps
borrowed PCM/provider storage alive until the next stopped-boundary replacement.

Local evidence (scope-limited by the CI-first policy):

- Incremental Release `core_dsp_tests` build passed with `-j2` and
  `-Wall -Wextra -Wpedantic -Werror`.
- Targeted `ctest --test-dir build -R '^M5RenderCoordinatorTest\\.'
  --output-on-failure -j1` passed 10/10.
- `git diff --check` passed and all new C++ files were clang-formatted.

Not claimed locally: full Release CTest, ASan+UBSan, TSan, Android, storage
witnesses, aggregate memory accounting, production quota admission, or
`verification-report.json`. Those are required from CI on the submitted SHA.

### Explicit T7.3 deferrals

No production `configureM5()` publication call site is claimed by T7.3a.
The `AudioEngine` stopped-boundary seam (`prepareTransportOutputLocked`,
transport start/stop, and `signalPath_`) remains T7.3 work. `OfflineMixdown`
also remains on its current `SignalPath` export path; T7.3 must connect export
readiness to the requested bundle or explicitly report a coherent fallback and
effective bundle identity. Existing T7.2 limitations, aggregate memory
obligations, nonzero stopped-seek reconstruction, and Android/HIL acceptance
remain unverified.
