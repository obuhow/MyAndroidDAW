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

## T7.3a R2 submission record

Status: `T7_3A_R2_SUBMITTED_FOR_VERIFICATION`; architect acceptance pending.
The candidate is the checkpoint commit containing this record, based on
R1-B `fb3bdf68b042536949c03485768313baf05dd603`.

- R1-B pinned whole-range source vectors, populated full-range resident
  pools, and rendered the Keys tail into whole-range PCM and pitch scratch.
  R2 uses absolute-coordinate block reads and fixed renderer workspaces.
  Preparation-owned RAM is independent of project duration; finalized disk
  payloads grow with the covered range.
- `M5RenderPreparation.cpp` feeds block reads to the incremental analysis
  builders. `renderDry` uses `VoiceMasterMicroTuner::renderContinuous`
  with a PCM append sink, or copies blocks directly when modulation is absent.
  The wet path uses `KeysTailRenderer::renderContinuous` with block reads
  and a block read-modify-write sink on the Keys wet PCM store.
- Each dry/wet resource owns 64 PCM slots of at most 4096 stereo Float32 frames
  (2 MiB of payload per pool). Each modulation/harmonic resource owns 16
  slots of at most 256 analysis frames. Preparation reserves a fixed 4 MiB
  worker workspace and prechecks the disk reservation before creating stores.
- Typed completions publish only after the required stores are finalized and
  compatible and every initial window has been serviced. The bundle owns the
  stores, providers, pools, and prefetch queues; the last resource owner
  removes the shared cache directory. Non-RT `servicePlaybackWindow` keeps
  overlapping pages, retires pages outside the window after reads release them,
  and fills missing pages in place. Reads use resident pages only.
- Admission checks 128 MiB worker/temp, 64 MiB resident PCM, 32 MiB resident
  timelines, 224 MiB aggregate, and 1 GiB disk across pending, active, retiring,
  and cancelled-but-running entries. The coordinator retains reservations
  until the generation-specific worker stop and any outstanding callback-read
  acknowledgement. Shutdown joins the worker before entries are destroyed.
  The worker has one pending slot and a 32-entry stopped queue.
- `windowSize()` remains the analysis length; `firstFrameSample()` gives the
  absolute causal timestamp. Paged and resident modulation/harmonic tests at
  48 and 44.1 kHz cover before the first frame, exact first frame, hop and page
  transitions, end of range, and resident revision mismatch. Full preparation
  remains at 48 kHz.

Local evidence: incremental Release `core_dsp_tests` with `-j2` and
`-Wall -Wextra -Wpedantic -Werror`; targeted CTest `-j1`, 59/59 passed across
coordinator, preparation, infrastructure, bounded analysis and signal path.
The 49,157-frame worker-to-`M5SignalPath` witness services windows as playback
advances, including the last partial block.

Push triggers `core-dsp Linux CI`, `DSP Extended Verification`, and
`Storage Witness Fast Feedback`. The markerless branch push runs formatting
and fast-feedback smoke. Standard Release/sanitizer/Android and Extended
verification jobs gated on the push require dispatch for R2. Full Release,
ASan+UBSan, TSan, long storage witnesses, aggregate measured memory evidence,
and Android/HIL are not established on this SHA. R1-B Android job
`150468644890` exited 1 at `Build debug APK`; compiler output is unavailable.
AudioEngine wiring remains T7.3b. Do not merge or start T7.3b before architect
acceptance.

## T7.3a R3 submission record (historical)

Status: **REJECTED** in the [independent audit](../../reports/M5-T7.3A-R3-INDEPENDENT-AUDIT.md).

Base SHA: `e3a2a05c5838f09283c2e8fa50dfd9f3ad3be7a0`.

The audited candidate is `f21a740db2a4779d0fdf810c402d8713bbd205d7`,
`fix(m5): finalize preparation semantics and resource bounds (#T7.3a-R3) [verify-no-storage]`.

- Sample-rate contract: preparation accepts only 48 kHz and
  `M5RenderCoordinator::activateConfiguration` requires the configuration rate
  to equal the active bundle identity rate. 44.1 kHz PCM is never reinterpreted
  as 48 kHz.
- Missing Vocal: the lead span is empty when Vocal is absent, Breath/pitch stay
  neutral, Bass never becomes the Ghost/Vocal lead, and Keys/Bass harmonic
  context is preserved. Release/hold behavior is unchanged.
- Initial window: `kDefaultPrefetchFrames = 96000` frames = 2 s = 2,000 ms at
  48 kHz, independent of DSP partition and clamped by source coverage, PCM pool
  capacity (64 x 4096 frames, about 5.46 s) and timeline span. Ready requires the
  complete initial window to be resident and finalized.
- Preparation memory witness (standalone, not CTest) is registered in
  `core-dsp/CMakeLists.txt` and runs in `Storage Witness Fast Feedback`. It
  compiles the annotated translation units as an OBJECT library with
  `M5_PREPARATION_MEMORY_WITNESS` ahead of `core_dsp`; the final link has no
  duplicate symbols and uses no linker workaround.
- Witness measurements at 48 kHz: source PCM grows from 768,064 bytes (2 s) to
  23,040,064 bytes (60 s), while the M5 peak is 5,486,004 / 5,486,016 /
  5,486,016 bytes and the resident reservation is 4,134,144 bytes at 2 / 15 /
  60 s. Full preparation (four streams) measured a 8,903,609-byte M5 peak and a
  10,429,184-byte reservation; the non-pool peak was 2,668,633 bytes, within
  the declared 4 MiB worker workspace. `maxrss` is reported separately by
  `getrusage`.
- Admission evidence covers exact acceptance and one-byte-over rejection for
  128 MiB worker/temp, 64 MiB resident PCM, 32 MiB resident timelines, 224 MiB
  aggregate and 1 GiB disk, with counters and quota unchanged after every
  rejection. An aggregate-exact request admits all categories together; a
  concurrent over-budget request is rejected without partial admission.
- Lifecycle evidence: pending reservations are additive; a retiring bundle
  keeps its reservation until the generation-specific callback-read
  acknowledgement, then `reclaimRetired()` releases it. A cancelled-but-running
  render keeps its reservation and resident entry after `cancel()`, and releases
  both only after the atomic latch is opened and `advance()` consumes the
  generation-specific stop barrier (no sleeps).

Local evidence: Release build with `-Wall -Wextra -Wpedantic -Werror` and `-j2`;
targeted CTest `-j1` 21/21; full CTest `-j1` 649/649; witness
`preparation_memory_witness=PASS`.

RED-to-GREEN is UNVERIFIED. The seven new tests use R3-only API, so temporarily
reverting all non-test changes makes the test translation unit uncompilable
rather than producing a behavioral RED. Tests were not rewritten or weakened to
manufacture a RED.

Not claimed on this SHA: exact-SHA CI, ASan+UBSan, TSan, Android/HIL, exact cause
of the historical 634/635 CTest manifest difference, and architect acceptance.
Do not merge to `feat/m5-adaptive-acoustics` or start T7.3b before acceptance.

## T7.3a R3-VF1 submission record

Status: `T7_3A_R3_VF1_SUBMITTED_FOR_CI`; local verdict:
`PASS_WITH_DOCUMENTED_LIMITATIONS`. The candidate is the commit containing
this record, based on `d7f7c5138f03e3bf03f5254ef05aaa1f67aa641a`.

- Strict C++20 Release (`-Wall -Wextra -Wpedantic -Werror`): the standalone
  witness builds and passes on local GCC 11.4 and GCC 13.3 (Ubuntu 24.04).
  Targeted CTest: 21/21 locally. Formatting passes.
- A side registry removes the pre-pointer read that failed on GCC 13. An
  allocation's payload request, witness metadata and alignment slack are
  charged to its category at allocation and debited at deallocation. The
  global peaks sample simultaneous live allocations. The witness reports
  unscoped C++ allocations separately and Linux process peak RSS via
  `getrusage`. Owned bytes are the sizes requested from `malloc` by the
  instrumented allocations, including their side records; allocator-private
  overhead and direct C allocations are outside that accounting.
- The witness checks sequential and concurrent peaks, aligned/nested/repeated
  allocation and allocation failure, detects leaks and untracked allocations,
  and rejects double frees and corrupt category/size metadata. Budget checks
  pass at the declared limits (128/64/32/224 MiB memory, 1 GiB disk) and reject
  over-budget requests without partial reservations. Retiring and
  cancelled-running reservations release only after acknowledgement. This
  exercises coordinator admission with a witness quota; production application
  quota wiring remains unverified. The 32 GiB storage test quota is separate.
- CTest raw JSON SHA-256: 642-test recovered local base
  `1fe47eb9ea0847ca721e8b29c862782f11992de5260612854d81c61209cd0819`;
  649-test VF1
  `1fdb871682ac4a212ba79f30c7a3a422634085a1f76601de29cc45da7fd89f9e`.
  Comparing names gives +7 / −0 and zero duplicate registrations. The
  sorted LF-terminated name lists hash to
  `e08ffa801fe90742dc61d9777f4e6df2771b1b8837d037e423570e5986504799` (base)
  and `d2c8dc10943dfeaa880d99ff9d69aeac220bc197efd95f5122bb2466a0046817` (VF1).
  The original historical 634/635/642/649 manifests remain **UNVERIFIED**.
- Historical `8,903,662 B` vs `8,903,622 B`: **UNVERIFIED**. The recovered
  raw log's category peaks sum to `8,903,622 B`; no source supports the other
  figure or ties the 40 B difference to a specific allocation.

The feature-branch push triggers
[Linux CI](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml?query=branch%3Afeat%2Fm5-spec021-signal-path-integration),
[DSP Extended Verification](https://github.com/obuhow/MyAndroidDAW/actions/workflows/dsp-extended.yml?query=branch%3Afeat%2Fm5-spec021-signal-path-integration)
and [Storage Witness Fast Feedback](https://github.com/obuhow/MyAndroidDAW/actions/workflows/storage-witness-fast.yml?query=branch%3Afeat%2Fm5-spec021-signal-path-integration).
`[verify-no-storage]` selects the storage smoke
profile; Release, sanitizer and witness CI results and architect acceptance
remain pending. Do not advance integration or start T7.3b before acceptance.
Detailed local evidence: `build/m5-t7.3a-r3-vf1/report.md`.

## T7.3a acceptance record

Status: `T7_3A_INTEGRATED_WITH_DOCUMENTED_LIMITATIONS`.

Accepted code SHA: `0f7638dea2bb29e933547f0e94000b4b5a7f2005`.

Integration branch: `feat/m5-adaptive-acoustics`.
Integration base SHA: `6dc0175de7c0a8fe7f31276bd467d0e24b689bc3`.

CI evidence on the accepted code SHA:
- Linux CI `49071775140`: 5/5 PASS.
- DSP Extended Verification `49071775135`: 5/6 PASS.
- Storage Witness Fast Feedback `49071775154`: 3/3 PASS.
- Release CTest: 649/649 PASS.
- Release manifest artifact: `16657949704`.
- Preparation memory witness: PASS.

CI memory evidence:
- M5 simultaneous payload peak: 6247954 bytes.
- M5 simultaneous owned peak: 6280514 bytes.
- Category peak sum: 8903783 bytes.
- Non-pool owned peak: 1377684 bytes.
- Worker workspace reservation: 4194304 bytes.
- Total reservation: 10429184 bytes.
- Scaling 2/15/60 seconds: 4146109/4146117/4146117 bytes.

Deferred limitations (not converted to PASS):
- Aggregate job fails because the `witness-metrics` artifact is missing. Fix in T7.4.
- Historical 634/635 manifest discrepancy remains UNVERIFIED.
- Historical 40-byte discrepancy remains UNVERIFIED.
- Production sample-rate compatibility belongs to T7.3b.
- Production quota integration belongs to T7.3b.
- Full Ghost/Breath production output semantics remain unverified.
- Complete aggregate memory compliance belongs to T7.4.
- Android runtime/HIL belongs to later acceptance.

No main merge, release tag, or T7.3b work is authorized by this acceptance.
T7.3b.1 is authorized separately below; T7.3b.2, T7.3b.3, T7.3c and any merge
remain unauthorized.

## T7.3b.1 authorization record

Status: `T7_3B_R1_READY_FOR_IMPLEMENTATION`.

Base SHA: `d573091c9d8a61a5937c8ba88eebe838981c1a5a`
(`docs(m5): accept bounded preparation infrastructure (#T7.3a)`).
Accepted T7.3a code: `0f7638dea2bb29e933547f0e94000b4b5a7f2005`.

Authorized scope: integrate the accepted M5 preparation infrastructure into the
native `AudioEngine` lifecycle only — an immutable request snapshot built off the
audio thread, a compatible `Ready` bundle, and activation solely at a proven
stopped boundary with callback quiescence demonstrated.

Explicitly not authorized by this record:
- T7.3b.2 / T7.3b.3: running playback replacement, seek, PDC.
- T7.3c: Kotlin/JNI cache-root wiring.
- Any merge into `feat/m5-adaptive-acoustics`, `main`, or a release tag.
- New branches, clones or worktrees.

Continuation documents:
- [handoff](HANDOFF-T7.3B-R1.md)
- [prompt](PROMPT-T7.3B-R1.md)
- [checklist](CHECKLIST-T7.3B-R1.md)

Mandatory scenario set: 13 scenarios. A 14th scenario is referenced by number in
the originating task but has no recorded description anywhere in the repository,
the handoffs, or spec 021; the task owner excluded it from the mandatory set. If
the architect later supplies it, it becomes its own checkpoint and does not block
T7.3b.1.

Sample-rate trace (closed): `AudioEngine::decodeClip`, `startTransportLocked`,
`prepareTransportOutputLocked` and `M5RenderPreparation::preflight` are all
48 kHz-only, so an incompatible M5 request is rejected explicitly, M4 stays
effective, and PCM is never reinterpreted.

Acceptance is pending: implementation, local targeted Release evidence on the
exact candidate SHA, exact-SHA CI, and architect acceptance. Expected status after
delivery is `T7_3B_1_SUBMITTED_FOR_CI`.

## T7.3b.1 integration gate record

Status: `T7_3B_1_SUBMITTED_FOR_CI` (not fully accepted; independent audit pending).

Original accepted code SHA: `dff9658bd154804db50ef9dfb6f03e6e823d9219`.

Formatting correction SHA: `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`
(`style(m5): fix namespace closing formatting (#T7.3b.1)`), direct child of the
original accepted code SHA. Diff is formatting-only:
namespace-closing comments in `app/src/main/cpp/AudioEngine.cpp` and
`core-dsp/tests/AudioEngineRecordingTest.cpp`.

Local verification on the formatting-corrected candidate:
- Full-repository clang-format (`core-dsp`, `app/src/main/cpp`): PASS.
- `git diff --check`: PASS.
- Incremental Release build with `-Wall -Wextra -Wpedantic -Werror`, `-j2`: PASS.
- CTest registration count: 714.
- Full Release CTest, `-j1`: 714/714 PASS.

Preserved numerical evidence:
- M4 parity: 245,760 finite samples, peak 0.909931123, `maxAbs = 0`
  (required `<= 2e-6`).
- Stopped-boundary live M5 PCM: full CTest pass, including
  `NonzeroPcmDiffersFromM4AndReportsEffectiveLatency`.
- Bass replacement: expected 0.176776692, M4 0.176776692, M5 0.176776692,
  delta 0.
- Callback lifetime / RT allocation cases: included in the 714/714 CTest pass.

Source audit:
- Lock order `m5OperationMutex_` → `streamOperationMutex_` → `controlMutex_` →
  worker mutex observed at the M5 preparation/activation sites.
- No new functionality, DSP routing, ownership, synchronization, or acceptance
  tolerance changes were made by this gate.
- Host instrumentation does not establish sanitizer or device RT acceptance.

Open obligations:
- Exact-SHA GitHub Actions on the publication candidate.
- T7.3b.2 / T7.3b.3 (running playback replacement, seek, PDC).
- T7.3c (Kotlin/JNI cache-root wiring).
- Aggregate memory compliance (T7.4).
- Android runtime / HIL acceptance.
- Independent architect acceptance of T7.3b.1.

No main merge, release tag, or T7.3b.2/T7.3b.3/T7.3c work is authorized by
this record.

## T7.3b.1 acceptance record

Status: `ACCEPTED_AND_INTEGRATED_WITH_DOCUMENTED_LIMITATIONS` (limited to
T7.3b.1). Architect decision: ACCEPTED — T7.3b.1.

Accepted implementation SHA: `dff9658bd154804db50ef9dfb6f03e6e823d9219`.
Formatting correction SHA: `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`.
Exact-SHA CI candidate: `e8a59fe48e3f4c568c4d5cce8040892004cccd4a`.
Acceptance documentation SHA: recorded in the final report of this gate.

Independent audit verdict: ACCEPTED — T7.3b.1.

- 13/13 mandatory stopped-boundary scenarios: PASS.
- Independent full Release CTest: 714/714 PASS (63.95 s).
- Required exact-SHA CI jobs: 5/5 PASS.
- Independent historical M4 parity: 245,760 finite samples, maxAbs = 0.
- Bass routing RED and GREEN independently reproduced.
- Host callback instrumentation: zero measured C++ allocations/frees.
- Source-level concurrency and ownership audit: PASS.
- No P0 or P1 findings reported.
- Resource admission bounds verified analytically.

Verification boundaries preserved (NOT VERIFIED, not upgraded):
- CI job conclusions verified for the accepted SHA; CI-reported Release,
  ASan/UBSan, TSan and Kotlin test counts are NOT VERIFIED.
- Raw sanitizer logs and artifact contents are NOT VERIFIED (authentication
  restrictions).
- Actual APK ABI contents are NOT VERIFIED.
- Android runtime and HIL are NOT VERIFIED.
- Measured aggregate memory compliance is NOT VERIFIED.
- Host RT evidence does not establish device RT acceptance.

CI references:
- Core-dsp Linux CI: https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351891
- Extended Verification: https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351823
- Storage Witness: https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351913
- APK artifact: https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351891/artifacts/16714473763
- Kotlin JUnit artifact: https://github.com/obuhow/MyAndroidDAW/actions/runs/49207351891/artifacts/16715166787

Deferred (open):
- T7.3b.2, T7.3b.3, T7.3c, full M5 Live/Export parity, T7.4, Android
  runtime/HIL, QA-INFRA-ASAN-EVIDENCE-01.

No main merge, release tag, or T7.3b.2/T7.3b.3/T7.3c work is authorized by
this record. Full M5 acceptance is not claimed.

## T7.3b.2 publication record (checkpoint C accepted)

- Implementation branch: `feat/m5-spec021-signal-path-integration`
- Accepted T7.3b.1 base: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`
- Checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b`
- Checkpoint B: `5f269b2193bcb36b0e0429cb9df10110008d3618`
- Checkpoint C local verification: accepted; handoff `docs/handoff/HANDOFF-T7.3B2-C.md`.
- A01–A18, B01–B22, REV-A01–REV-A04, REV-B01–REV-B04: PASS.
- Local Release CTest: 750/750 PASS; all 714 T7.3b.1 baseline names preserved.
- Numerical parity: restart 128 samples maxAbs=0; refresh 96 samples maxAbs=0; continuous editing 128 samples maxAbs=0; historical M4 245760 samples maxAbs=0.
- Status: submitted for exact-SHA CI; independent acceptance audit pending.
- Integration and main remain unchanged.
- Open risks preserved: `M5-RT-CALLBACK-SERIALIZATION-01`, `M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`.

## T7.3b.2 acceptance record

Status: `ACCEPTED_AND_INTEGRATED` (limited to T7.3b.2).

Accepted implementation SHA: `9985d3e02b75bdc855f09249d54d62c5ea288b35`.
Checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b`.
Checkpoint B: `5f269b2193bcb36b0e0429cb9df10110008d3618`.
Acceptance documentation: `docs/handoff/ACCEPTANCE-T7.3B2.md`.
CI run: https://github.com/obuhow/MyAndroidDAW/actions/runs/49249091307 (5/5 PASS).

- A01–A18: PASS.
- B01–B22: PASS.
- REV-A01–REV-A04: PASS.
- REV-B01–REV-B04: PASS.
- Independent I01–I16: PASS.
- No unresolved P0/P1 findings.
- Full independent Release regression: 750/750 PASS, 58.68 s, exit 0.
- All 714 accepted T7.3b.1 registrations preserved.
- Exact full CI clang-format PASS.
- `onAudioReady()` byte-identical to accepted base.
- Independent numerical witnesses recorded in the acceptance document.
- Exact-SHA CI results and artifact metadata recorded.

Open risks preserved: `M5-RT-CALLBACK-SERIALIZATION-01`,
`M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`.
Full M5 not accepted. Next task: T7.3b.3 — Seek/PDC architecture investigation.

## T7.3b.3 — Seek and Policy C fallback candidate

- Accepted checkpoint A: `4c11f5d8d818ea20ac728eff82111b9b574eda88`.
- Internally accepted checkpoint B: `ed171be25f1ae0fe8c7073f697abaa10d5b7c384`.
- [A handoff](../../handoff/HANDOFF-T7.3B3-A.md) records the architect's
  checkpoint decision, A01–A16 matrix, and the accepted negative variants.
- [B1](../../handoff/HANDOFF-T7.3B3-B1.md) records RED/GREEN;
  [B2](../../handoff/HANDOFF-T7.3B3-B2.md) records lifecycle and compatibility;
  [B3](../../handoff/HANDOFF-T7.3B3-B3.md) records B01–B12, the integrated
  reconciliation, PDC, RT instrumentation, and genuine historical PCM parity.

The original candidate `5a4864502761853bb6f3a84add267477d3edd101` passed its
766-test Release run and internal gates. The independent audit rejected it on
I04/I16: a malformed coordinate incorrectly established an M5 resource-failure
latch, contradicting B02. It also found a W06 numerical evidence defect.
[R1](../../handoff/HANDOFF-T7.3B3-R1.md) supersedes the original classification
and W06 evidence and records the targeted reconciliation and regression results.
The R1 candidate requires exact-SHA CI and focused independent re-audit.
[R2](../../handoff/HANDOFF-T7.3B3-R2.md) addresses the focused re-audit
findings: the harmonic exclusive end is clamped to the remaining int64 project
interval (with a regression witness at the representable endpoint), the
rejected-coordinate fixture now observes Tap, style and project position
against an uninterrupted reference, and the R1 Stale restoration metric is
corrected to the measured `1.49012e-8`. Local strict Release: 770/770. The R2
candidate `cbd58d755265bebda7dbdac33c224c523c77bd47` is independently accepted
and integrated. [Acceptance](../../handoff/ACCEPTANCE-T7.3B3.md) records the
I01–I16, A01–A16 and B01–B12 reconciliation, exact-candidate mandatory CI run
`49486074752` (5/5 PASS), artifact metadata and verification boundaries. There
are no unresolved T7.3b.3 P0/P1 findings. The initial emergency
effective-latency transition from L to zero is
an accepted limitation; automatic recovery is suppressed until valid stopped
activation. Physical PDC witnesses are host PCM evidence; aggregate resource
measurements stay in T7.4. Full M5 acceptance remains open.

Open risks: `M5-RT-CALLBACK-SERIALIZATION-01`,
`M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`.
