# T7.3a R3 — continuation handoff

Status: **Historical R3 handoff.** The
[independent audit](../../reports/M5-T7.3A-R3-INDEPENDENT-AUDIT.md) rejected
`f21a740db2a4779d0fdf810c402d8713bbd205d7`. The current submission is
[R3-VF1](ACCEPTANCE.md#t73a-r3-vf1-submission-record), a witness-only fix.
Local GREEN is captured; RED-to-GREEN remains UNVERIFIED because the seven new
tests use R3-only API, so a full non-test revert is a compile failure rather than
a behavioral RED. Nothing here is accepted: do not merge to
`feat/m5-adaptive-acoustics`, do not start T7.3b, do not weaken T7.3a criteria.

Quick start: read sections 2, 5, 8 and 11 for the submitted state.

## 1. Branch / checkpoints

| Item | Value |
| --- | --- |
| Branch | `feat/m5-spec021-signal-path-integration` |
| R3 base | `e3a2a05c5838f09283c2e8fa50dfd9f3ad3be7a0` |
| Previous R2 checkpoint | `af0348b` (`fix(m5): preserve bounded preparation and timeline addressing (#T7.3a-R2)`) |
| R2 submission record | `docs/tasks/M5-T7/ACCEPTANCE.md#t73a-r2-submission-record` |
| Required R3 commit message | `fix(m5): finalize preparation semantics and resource bounds (#T7.3a-R3) [verify-no-storage]` |
| Integration branch | `feat/m5-adaptive-acoustics` (do not touch) |

Remote `origin` is `git@mygithub:obuhow/MyAndroidDAW.git`; the branch is in sync
with origin at the base. Recount the base SHA before committing; do not rebase or
merge.

## 2. R3 change set (as handed off)

At handoff time, `git status -s` showed 9 modified files plus 1 untracked file and
`git diff --stat` reported 345 insertions and 58 deletions; the untracked header
added 41 lines. The R3 submission commit contains this set plus the preparation
memory witness and the bookkeeping documents.

| File | Change |
| --- | --- |
| `core-dsp/include/dsp/m5/M5RenderBundle.h` | `initialWindowFrames_` stored per resource; `initialWindowResident()` is now a computed method; `M5TimelineResource::frameAt()` helper. |
| `core-dsp/src/m5/M5RenderBundle.cpp` | Computed residency (finalized store, range cover, every initial page resident with the resident generation); timeline window service maps sample -> frame. |
| `core-dsp/include/dsp/m5/M5RenderPreparation.h` | `kSampleRate = 48000`, `kDefaultPrefetchFrames = 96000`, `kWorkerWorkspaceBytes = 4 MiB`, `Config::prefetchWindowFrames`. |
| `core-dsp/src/m5/M5RenderPreparation.cpp` | Missing-Vocal semantics; 48 kHz preflight; prefetch clamp and initial window; budget preflight uses the named constants; witness memory scopes. |
| `core-dsp/src/m5/M5RenderCoordinator.cpp` | `activateConfiguration` also rejects `config.sampleRate != identity.sampleRate`. |
| `core-dsp/include/dsp/m5/M5RenderWorker.h` | Comment only: Bass supplies omitted Keys, never Vocal. |
| `core-dsp/src/m5/M5FeatureExtractor.cpp` | `M5_PREPARATION_MEMORY(SpectralScratch)` scope only. |
| `core-dsp/src/m5/PitchShiftKernel.cpp` | `M5_PREPARATION_MEMORY(SpectralScratch)` scope only. |
| `core-dsp/tests/M5RenderPreparationTest.cpp` | 235 added lines: `expectPreparedVocal` helper, 4 Vocal tests, 44100 rejection, partition-independent prefetch, clamped prefetch/full-window Ready. |
| `core-dsp/src/m5/M5PreparationMemoryScope.h` (new) | Witness-only category scope; no-op unless `M5_PREPARATION_MEMORY_WITNESS` is defined. |

Do not rewrite the finished parts. Line numbers below are from this handoff.

## 3. Implemented semantics

- **48 kHz contract.** Preflight rejects `work.sampleRate != M5RenderPreparation::kSampleRate`
  (`M5RenderPreparation.cpp:52`), and `activateConfiguration` requires the
  signal-path config rate to equal the bundle identity rate
  (`M5RenderCoordinator.cpp:474-475`). 44100 Hz PCM is never reinterpreted as
  48000. Analysis stays 48 kHz only; the R2 44.1 kHz timeline-reader tests are
  unrelated and must not be removed.
- **Missing Vocal.** The lead span passed to the feature extractor is empty when
  `vocalPcm` is absent (`M5RenderPreparation.cpp:207`); the aggregate envelope
  still uses `vocalBlock` (zero when absent), so Breath sees a neutral envelope.
  Harmonic context uses `work.keysPcm ? keysBlock : bassBlock` for Keys and
  always `bassBlock` for Bass (`:212-213`). The Keys wet send falls back from
  Keys to `sourcePcm` (`:387`) — Bass never becomes the Ghost/Vocal lead.
  Release/hold behavior is unchanged.
- **Tests** (`M5RenderPreparationTest.cpp:242-257`): absent Vocal, silent Vocal,
  audible Vocal, Bass-only. They check control frames (`validFlags`, `freqHz`,
  `centsDeviation`, `vocalEnvelope`), Bass/Keys harmonic context, and prepared
  PCM (bitwise equal to source when not audible, materially different when
  audible). Do not weaken them.

## 4. Prefetch window

- `kDefaultPrefetchFrames = 2 * 48000 = 96000` frames = **2 s = 2000 ms** at
  48 kHz (`M5RenderPreparation.h:17`).
- Effective initial window =
  `min(covered frames, prefetchWindowFrames, PCM pool capacity if PCM/wet, timeline span limits if modulation/harmonic)`
  (`M5RenderPreparation.cpp:313-322`).
- PCM pool capacity: 64 slots x 4096 frames = **262144 frames (~5.46 s)**.
  Timeline span: 16 slots x 256 frames x 512 hop = **2,097,152 frames**, plus
  the analysis window.
- Ready requires the whole initial window resident: `M5RenderBundle::accept`
  checks `initialWindowResident()` (`M5RenderBundle.cpp:31-37, 54-61, 127-130`)
  and every resource is serviced before completion (`M5RenderPreparation.cpp:451-462`).
- Partition independence is tested with partitions 128/256/512/4096
  (`M5RenderPreparationTest.cpp:286-321`); clamping and full-window Ready at
  `:323-379`.
- No AudioEngine integration. `M5SignalPath` / `AudioEngine` remain untouched.

## 5. Preparation memory witness (written and passing)

Implemented as `core-dsp/tests/witnesses/M5PreparationMemoryWitness.cpp`. Local
Release run: `preparation_memory_witness=PASS`.

Implemented design:

- `M5PreparationMemoryScope.h` exposes
  `dsp::m5::preparation_memory::Category` (`SourcePcm`, `Analysis`,
  `MicroTuner`, `KeysTail`, `SpectralScratch`, `PcmPool`, `TimelinePool`,
  `Prefetch`, `Metadata`, `DspPdc`), a `thread_local Category category`, and an
  RAII `Scope`. `M5_PREPARATION_MEMORY(name)` is a no-op unless the witness
  build defines `M5_PREPARATION_MEMORY_WITNESS`.
- The witness executable interposes `operator new`/`operator delete`, credits
  live bytes to the current category, and records per-category total capacity
  and peak live bytes. RSS is measured separately with `getrusage`
  (`M5StorageWitness.cpp` is the pattern).
- Source PCM is a synthetic `M5PreparationPcmSource` accounted as `SourcePcm`
  and excluded from the incremental M5 categories, so source ownership is
  distinguishable from M5-owned allocations.
- Sources: a short run and a run longer than the resident window (the PCM pool
  holds ~5.46 s; use e.g. 15 s and 60 s at 48 kHz) to prove RAM capacities stay
  flat while the source duration grows.
- Required category coverage: incremental analysis, MicroTuner, KeysTail,
  FFT/resampler scratch, timeline/PCM page pools, prefetch, bundle metadata,
  DSP/PDC reservations, and active/pending/retiring/cancelled-but-running
  resources.
- `kWorkerWorkspaceBytes` (4 MiB) is asserted against `M5RenderBudget::kWorkerTemp`
  and compared with the measured peak; reserved vs measured bytes are reported
  side by side.
- Budget admission evidence: reserve/accept and reserve/reject at each limit
  (worker/temp 128 MiB, resident PCM 64 MiB, resident timelines 32 MiB,
  aggregate 224 MiB, disk 1 GiB) plus a proof that a rejected request admits
  nothing (R2 test F pattern). The coordinator exposes
  `reservedBytes()/workerTempBytes()/residentPcmBytes()/residentTimelineBytes()/diskCacheBytes()`.
- Cancelled-but-running: a render function with an atomic "started" flag and a
  latch; after `cancel()` the witness must observe nonzero reservations and the
  entry still resident, release the latch, pump `advance()` until the
  generation-specific stop barrier, and only then observe zero. This is
  deterministic without sleeps (`std::this_thread::yield`).
- Retiring/active: activate A, request B, activate B (A retiring with an
  outstanding callback read), verify A's reservations are held, acknowledge the
  read, then `reclaimRetired()`.

The annotated translation units (`M5RenderPreparation.cpp`,
`M5FeatureExtractor.cpp`, `PitchShiftKernel.cpp`) are compiled into an OBJECT
library with `M5_PREPARATION_MEMORY_WITNESS`. Its objects precede
`android_daw::core_dsp` on the link line, so the archive members with the same
symbols are never pulled. The final link succeeds with no duplicate symbols and
no linker workaround.

Integration (done):

- `m5_preparation_memory_witness` is registered in `core-dsp/CMakeLists.txt`
  after `m5_storage_witness`, inside `if(CORE_DSP_BUILD_TESTS)`; it is manual,
  not a CTest.
- `.github/workflows/storage-witness-fast.yml` builds and runs it after the
  existing storage witness. The existing witness run and the
  `storage-witness-fast-metrics` artifact upload are unchanged; the new log is
  written under the uploaded `run/logs` path. With `[verify-no-storage]` on the
  push, the `dsp-extended` storage-witness job is skipped and its aggregate
  report fails; that is why this witness belongs in the fast-feedback workflow.

## 6. Budgets and reserved-vs-measured accounting

`M5RenderBudget` (`M5RenderWorker.h:17-21`): worker/temp 128 MiB, resident PCM
64 MiB, resident timelines 32 MiB, aggregate 224 MiB, disk cache 1 GiB.
`kWorkerWorkspaceBytes` = 4 MiB (`M5RenderPreparation.h:18`). Preflight checks
the request budget, the preparation config budget, and the hard limits together
(`M5RenderPreparation.cpp:106-117`). Pool bytes:
`slots * (pageFrames * frameBytes + sizeof(M5PagePool::Slot) + sizeof(void *))`
(`M5RenderPreparation.cpp:40-43`); `M5PagePool` eagerly allocates every slot
payload.

## 7. Lifecycle audit (completed; no reproduced defect)

Re-read: `M5RenderWorker.cpp`, `M5RenderCoordinator.cpp/.h`,
`M5RenderCoordinatorTest.cpp`, `M5T7InfrastructureTest.cpp`. Findings:

- Typed stream completion; `M5RenderBundle::accept` requires a non-null,
  finalized resource with matching identity/range/rate/dependency.
- Dependency validation per stream (PCM source, modulation, harmonic, Keys wet
  identity).
- No metadata-only Ready: `acceptCompletion` rejects non-PCM/timeline resources
  when a real render function is set (`M5RenderCoordinator.cpp:356-358`).
- Generation-specific acknowledgement and late-completion rejection
  (`:336-338`, `:402-418`).
- Reservations are retained for a cancelled worker until its stopped barrier
  is consumed (`:170-200`, `:402-418`); `releaseEntry` refuses while a callback
  read is outstanding or the worker has not stopped (`:69-94`).
- Provider/source snapshot lifetime through retirement: entry `sourcePcm`,
  `vocalPcm`, `keysPcm` and `renderFunction` are reset only in
  `acknowledgeWorkerStopped`.
- Bounded queues: one pending slot (`M5RenderWorker.cpp:17`), 32 stopped
  entries, 8 coordinator entries; submit is refused when full.
- Safe shutdown: destructor joins the worker before releasing entries
  (`M5RenderCoordinator.cpp:33-45`); `stop()` drains pending into the stopped
  queue and joins.

No production change was justified. Only change the code if a defect is
reproduced.

## 8. CTest 634 vs 635

- Local base manifest: 642 tests (`ctest --show-only=json-v1`, dumped with
  `scripts/qa/run_ctest_manifest.sh`). No local manifest has 634 or 635 tests.
- Between the R2 checkpoint `af0348b` and the base `e3a2a05`, no file that
  registers tests changed:
  `git log --oneline af0348b..e3a2a05 -- core-dsp/CMakeLists.txt core-dsp/tests`
  is empty. A registration change cannot explain a one-test difference between
  runs at those SHAs; the likely cause is environment/discovery, not code.
- The exact cause is **UNVERIFIED**: the CI manifests are unavailable here.
  Settle it by downloading the `qa-out` manifest artifacts of the two CI runs
  (`dsp-extended` runs `bash scripts/qa/run_ctest_manifest.sh build qa-out`).
  Artifact download is auth-gated in this environment: no `gh`, REST 401, ZIP
  404.

## 9. Verification state

Local GREEN (Release, `-Wall -Wextra -Wpedantic -Werror`, `-j2`):

- Targeted CTest `-j1` for `M5RenderPreparationTest` and
  `M5RenderCoordinatorTest`: 21/21.
- Full CTest `-j1`: 649/649 (642 base + 7 new tests).
- `m5_preparation_memory_witness`: `preparation_memory_witness=PASS`.

RED-to-GREEN is **UNVERIFIED**. The seven new tests use R3-only API, so a full
non-test revert makes the test translation unit uncompilable rather than
producing a behavioral RED. Tests were not rewritten or weakened to manufacture
one. No local sanitizer builds: ASan/UBSan/TSan are CI obligations.

Base CI evidence (historical, not R3):

- `core-dsp Linux CI` 49032573531: success.
- `DSP Extended Verification` 49032573390: failed only at `Generate report`
  (aggregate witness artifacts missing); Release/ASan/TSan jobs passed.
- `Storage Witness Fast Feedback` 49032573391: success.
- R2 extended run 48996899188: success (historical).

## 10. Submission bookkeeping

At submission update `HANDOFF.md`, `docs/tasks/M5-T7/STATUS.json`
(`T7_3A_R3_SUBMITTED_FOR_CI`) and `docs/tasks/M5-T7/ACCEPTANCE.md`. Then
`clang-format` with `~/.local/bin/clang-format`, `git diff --check`, commit
exactly the required message, push non-force, and verify the remote SHA
(`git ls-remote origin refs/heads/feat/m5-spec021-signal-path-integration`).
Report the CI run URLs and do not wait for CI.

## 11. Remaining UNVERIFIED

- RED-to-GREEN for the R3 tests (API-coupled tests; see section 9).
- Exact cause of the historical 634/635 CI manifest difference.
- Exact-SHA CI on the R3 candidate, including Release, ASan+UBSan and TSan.
- Android build and HIL.
- Architect acceptance of R3.

## 12. Next move

1. Read the exact-SHA CI results for the R3 candidate.
2. Correct only failures that the exact SHA reproduces.
3. Do not merge to `feat/m5-adaptive-acoustics` and do not start T7.3b before
   architect acceptance.
