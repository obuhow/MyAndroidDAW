# M5-T7 / Spec 021 handoff

Status: `T7_3A_INTEGRATED_WITH_DOCUMENTED_LIMITATIONS`; `T7.3b.1` authorized
(`T7_3B_R1_READY_FOR_IMPLEMENTATION`).

Branch: `feat/m5-spec021-signal-path-integration`
Base SHA: `6dc0175de7c0a8fe7f31276bd467d0e24b689bc3`
Checkpoint SHA: `6dc0175de7c0a8fe7f31276bd467d0e24b689bc3`
Historical accepted/integration SHA: `bb647ea1ec0820b6859197cea93287a7af047697`

Accepted code SHA: `6d63a14b8fb3056cf2516a71fc6afc18e78466c9`.

T7.1 status: `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

T7.1 checkpoint preserved. Do not start T7.2 until integrated base confirmed (done).

Integration branch: `feat/m5-adaptive-acoustics`
Integration before SHA: `73bf4c1a9f4d067974eee29b74714bf7fdae1a54`
Integration after SHA: pending documentation commit (fast-forward)

## T7.3b.1 continuation (current)

- Base/HEAD: `d573091c9d8a61a5937c8ba88eebe838981c1a5a`
  (`docs(m5): accept bounded preparation infrastructure (#T7.3a)`); accepted
  T7.3a code `0f7638dea2bb29e933547f0e94000b4b5a7f2005`.
- Authorized scope is **only** T7.3b.1: wire the accepted preparation
  infrastructure into the native `AudioEngine` lifecycle — immutable request
  snapshot built off-RT, compatible `Ready` bundle, activation only at a proven
  stopped boundary.
- Not authorized: T7.3b.2 / T7.3b.3 (running playback replacement, seek, PDC),
  T7.3c (Kotlin/JNI cache root), any merge, and new branches/worktrees/clones.
- Continuation documents:
  [handoff](docs/tasks/M5-T7/HANDOFF-T7.3B-R1.md),
  [prompt](docs/tasks/M5-T7/PROMPT-T7.3B-R1.md),
  [checklist](docs/tasks/M5-T7/CHECKLIST-T7.3B-R1.md).
- 13 mandatory scenarios are recorded; the 14th exists only as a number with no
  description anywhere and is excluded by the task owner.
- Historical "do not start T7.3b" lines below were accurate when written and are
  superseded by this section for T7.3b.1 only.

## T7.3b.1 integration gate (current)

- Status: `T7_3B_1_SUBMITTED_FOR_CI` (not fully accepted; independent audit pending).
- Original accepted code SHA: `dff9658bd154804db50ef9dfb6f03e6e823d9219`.
- Formatting correction SHA: `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`
  (`style(m5): fix namespace closing formatting (#T7.3b.1)`), direct child of the
  original accepted code SHA.
- Full-repository clang-format: PASS.
- Incremental Release `-Werror`, `-j2`: PASS.
- CTest registrations: 714.
- Full Release CTest, `-j1`: 714/714 PASS.
- Numerical evidence preserved: M4 parity 245,760 finite samples, peak
  0.909931123, `maxAbs = 0`; Bass replacement expected/M4/M5 =
  0.176776692, delta 0.
- Source audit: lock order `m5OperationMutex_` → `streamOperationMutex_` →
  `controlMutex_` → worker mutex observed; no new functionality added.
- Integration handoff: `docs/handoff/HANDOFF-T7.3B1-INTEGRATION.md`.
- Publication: normal non-force push of `feat/m5-spec021-signal-path-integration`
  and exact-SHA CI verification remain to be completed in this gate.
- Not claimed: full acceptance, T7 completion, M5 completion, measured aggregate
  memory compliance.

## T7.3a R3-VF1 checkpoint (accepted base)

- Base: `d7f7c5138f03e3bf03f5254ef05aaa1f67aa641a`, which records the
  [independent rejection of R3](docs/reports/M5-T7.3A-R3-INDEPENDENT-AUDIT.md).
- VF1 fixes the standalone preparation witness's GCC 13 Release failure and
  reports simultaneous payload and owned-byte peaks separately from the sum
  of category peaks. The local Release manifest contains 649 tests (+7 / −0
  against the recovered 642-test baseline).
- See the [VF1 acceptance record](docs/tasks/M5-T7/ACCEPTANCE.md#t73a-r3-vf1-submission-record)
  for evidence and limitations. Exact-SHA CI and architect acceptance are
  pending. Do not merge or start T7.3b.

## T7.3a R3 checkpoint (historical)

- Base: `e3a2a05c5838f09283c2e8fa50dfd9f3ad3be7a0`.
- Candidate: `f21a740db2a4779d0fdf810c402d8713bbd205d7`,
  `fix(m5): finalize preparation semantics and resource bounds (#T7.3a-R3) [verify-no-storage]`.
- 48 kHz is the preparation contract: 44.1 kHz PCM is rejected, and
  `activateConfiguration` requires the signal-path rate to match the bundle identity.
- Missing Vocal keeps an empty lead with neutral Breath/pitch; Bass never becomes the
  Ghost/Vocal lead, while Keys/Bass harmonic context is preserved.
- The initial playback window is independent of DSP partition: 96,000 frames
  (2 s / 2,000 ms at 48 kHz), clamped by source coverage, PCM pool capacity and
  timeline span.
- The standalone preparation memory witness passes. It measures category peaks,
  proves flat M5 capacities at 2/15/60 s while source PCM ownership grows, checks
  every budget boundary without partial admission, and verifies deterministic
  cancelled-but-running release after the generation-specific stop barrier.
- Local evidence: Release `-Werror` with `-j2`; targeted CTest 21/21; full CTest
  649/649; witness `preparation_memory_witness=PASS`. RED-to-GREEN is UNVERIFIED:
  the new tests depend on R3-only API, so a full non-test revert is a compile
  failure rather than a behavioral RED, and tests were not rewritten to force one.
- Exact-SHA CI, sanitizers, Android/HIL and architect acceptance remain pending.
  Do not merge or start T7.3b.

## T7.3a R2 checkpoint (historical)

- Base: R1-B, `fb3bdf68b042536949c03485768313baf05dd603`.
- Candidate: `fix(m5): preserve bounded preparation and timeline addressing (#T7.3a-R2)`
  (the commit containing this section).
- Production preparation reads source PCM in blocks, writes dry and wet PCM
  to finalized stores, and publishes only the initial playback window.
  Later windows use the bounded non-RT `servicePlaybackWindow` API.
- Evidence, quotas, and exact-SHA CI requirements:
  [`docs/tasks/M5-T7/ACCEPTANCE.md`](docs/tasks/M5-T7/ACCEPTANCE.md#t73a-r2-submission-record).
- Android CI job `150468644890` remains an open R1-B blocker.
- Architect acceptance is pending. Do not merge or start T7.3b.

## T7.3a R1 checkpoint (historical)

- R1-A (`888bca2402f03631b2a2c7d676e82e2c639f810f`) is an ancestor of
  the submitted R1-B candidate.
- R1-B adds background render preparation and an end-to-end witness through the
  worker, resident resources, stopped-boundary activation, and `M5SignalPath`.
- Local Release `-Werror`: 13/13 coordinator and preparation tests and 36/36
  infrastructure, bounded analysis, and signal path regression tests passed.
- Verification handoff: `docs/tasks/M5-T7/HANDOFF-T7.3A-R1B.md`.
- R1-B candidate commit:
  `feat(m5): complete owning render bundle and background preparation (#T7.3a-R1) [FULL-CI]`.
- Do not merge to the integration branch and do not start T7.3b before architect
  acceptance.

CI-01 adds async verification workflow `dsp-extended.yml`, scripts under `scripts/qa/`,
version-controlled witness `core-dsp/tests/witnesses/M5StorageWitness.cpp`, task state
under `docs/tasks/M5-T7/`.

Evidence:
- Smoke R7: CI #48726678342 (historical, SHA 9893438f94887fbcf90e5365f466adcd36609302).
- Storage 5 min R8: CI #48734619593 (historical, SHA f3facf55b37a1f9f28426c8f15b4f9754da5c491), 14400000 PCM frames.
- Storage 30 min R8: CI #48738155079 (historical, SHA dfaa33d0bbaefc82685c39b87c84847d69176b5b), 86400000 PCM frames.
- Final Linux CI: #48744234856 (PASS, SHA bb647ea1ec0820b6859197cea93287a7af047697).
- Final Extended CI: #48744234765 (storage witness PASS; aggregate report FAIL, SHA bb647ea1ec0820b6859197cea93287a7af047697).
- Final Fast Feedback CI: #48744234975 (PASS, SHA bb647ea1ec0820b6859197cea93287a7af047697).

## T7.2 acceptance record

- Standard CI #48908152978: 5/5 PASS.
- Extended CI #48908152957: Release, ASan+UBSan, TSan and Storage Witness PASS;
  Aggregate report FAIL.
- Fast Feedback #48908153015: 3/3 PASS.
- T7.2-R1 ASan stack-buffer-overflow resolved.
- Stereo buffer contract documented.
- Non-Ready preflight performed before PCM reads.
- Historical active M5 partition witness: `maxAbs=0`, `RMS=0`, non-finite=0.
- Physical PDC and routing evidence recorded by T7.2-QA.

T7.2 is accepted as `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

## Initial T7.3a submission (historical)

Candidate status: `T7_3A_SUBMITTED_FOR_CI`.

The submitted T7.3a candidate adds `M5RenderCoordinator` under `core-dsp/` and
registers its lifecycle tests without removing any existing CTest registration.
It coordinates immutable bundle identities, per-stream readiness, bounded
resource admission, latest-request-wins cancellation/coalescing, stopped-boundary
activation, callback-read acknowledgement, retirement, and copied active
configuration. Late completions are rejected unless their identity is still
current. The coordinator remains control/worker-thread only; the callback does
not invoke it.

Checkpoint A (identity/DAG/state/ownership), B
(coordinator/cancellation/publication/resource admission), and C
(preparation/negative controls/targeted verification) are complete.

Local verification was intentionally CI-first: the incremental Release build
passed with two jobs, and the single targeted `M5RenderCoordinatorTest` CTest
run passed 10/10 with one job. No local sanitizer or long storage witness was
run. CI must provide Release, ASan+UBSan, TSan, Android, storage-witness,
aggregate-accounting, and verification-artifact evidence.

### Deferred T7.3 wiring and export contract

T7.3a does not claim a production `SignalPath::configureM5()` call site.
`AudioEngine` stopped-boundary preparation/start/stop wiring remains T7.3 work;
borrowed PCM and providers must stay owned through the acknowledged retirement
epoch. `OfflineMixdown` remains on its current export implementation for this
candidate. T7.3 must make export wait for or construct the requested Ready
bundle, or explicitly choose and report a coherent fallback and effective
bundle identity, preserving Live/Offline configuration parity.

Do not merge to `feat/m5-adaptive-acoustics` before architect acceptance. Do
not start T7.3b. Existing T7.2 limitations, aggregate memory accounting,
production quota evidence, nonzero stopped-seek reconstruction, and Android/HIL
acceptance remain unverified.

Dry/wet bitwise equality verified. Actual bass transitions: 79 / 479.
Actual wet-generation lifecycle verified. Peak RSS: 14608 / 15712 KiB.
Production disk quota: 1 GiB. Test-only long witness quota: 32 GiB.

Open obligations:
- T7.2: production Live/Export M5 parity, nonzero stopped-seek reconstruction,
  production quota admission, and complete memory accounting remain unverified.
- T7.3: worker, resident PCM, timeline/index and active/pending/retiring bundle memory accounting.
- T7.4: aggregate 224 MiB verification and final complete CI.
- T9: Android hardware performance and HIL.

## T7.2 implementation and local verification checkpoint

Status: `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

Base SHA: `73bf4c1a9f4d067974eee29b74714bf7fdae1a54`.

Local verification commits:
- `5242093` — prepared MicroTuner PCM is routed to the aligned Bass role;
  caller-provided Riff remains the only input to the Riff adaptive chain.
- `974eafc` (historical) — active SignalPath routing, fallback/recovery, physical PDC,
  partition invariance, and active-path RT allocation evidence.
- `1c9d799fb16b48036f3ddc375edf0bb10504ff1e` — align the ordinary/SmartReverb
  return before Glue, reject non-Ready prepared topology before PCM reads, and
  initialize the Ghost renderer's modulation revision.
- `fb706b4ce559ed4682f8ca1ce172db2fd88b0de0` — active-path QA follow-up,
  including the inclusive-timestamp fixture and Resonator/Ghost PDC witness.

Offline constraint: GitHub/CI was unavailable. No CI result is claimed and no
merge or integration advancement is authorized by this handoff.

Changed files:
- `app/src/main/cpp/AudioEngine.cpp`
- `core-dsp/CMakeLists.txt`
- `core-dsp/include/dsp/SignalPath.h`
- `core-dsp/include/dsp/m5/M5SignalPath.h`
- `core-dsp/src/OfflineMixdown.cpp`
- `core-dsp/src/SignalPath.cpp`
- `core-dsp/src/m5/M5SignalPath.cpp`
- `core-dsp/tests/M5SignalPathTest.cpp`
- `core-dsp/tests/M5BreathGlueRtSafetyTest.cpp`

Ownership and activation contract:
- `SignalPath` owns `M5SignalPath` through `std::unique_ptr`; construction and destruction
  occur on the control/transport thread during `prepare()` or stopped-boundary teardown.
- `configureM5()` has no production call site yet; it is a stopped-boundary API reserved for
  the T7.3 publication/wiring layer. No concurrent configuration safety is claimed.
- Prepared PCM and control providers are borrowed immutable sources. Their backing storage,
  context, identity, and revisions must remain valid until a stopped-boundary detach.
- Live/Offline consumers only update the absolute project sample before processing.

Fallback contract:
- Any M5 preflight or callback failure (`Missing`, `Stale`, `Invalid`, `Unavailable`) returns
  before M5 output is mixed. The unified M4 buses and sends remain authoritative.
- M5 state may have validated controls/PCM before a later callback failure, but no partial M5
  output escapes; the current block falls through to M4. A seamless latency transition is not
  claimed. T7.3 must activate prepared topology at a stopped/controlled boundary.
- Ready KeysTail owns the Keys send exclusion; failed or unavailable KeysTail preserves the
  complete M4 Keys send path.

PDC evidence:
- Declared serial latency: 44.1 kHz = 58 samples; 48 kHz = 59 samples.
- Disabled M5 topology reports 0 samples.
- `M5SignalPathTest` additionally verifies physical impulse onset through the
  active `SignalPath::process()` entry point: parallel MicroDetune at 44.1/48
  kHz, Glue post-sum delay, and serial MicroDetune+Glue at 58/59 samples.
- In the follow-up, modulated MicroDetune and wet Glue produced 8,192
  interleaved samples per partition (`1/64/128/256/511/512/1024/4096`), with
  `maxAbs = RMS = 0`, no length mismatch and no non-finite values against
  the one-frame schedule.
- The active 48 kHz harmonic fixture matches the independently assembled
  dry Vocal, Resonator and Ghost sum delayed by 12 samples within `2e-6`.
- The stopped reset/seek test verifies delay clearing and reading prepared PCM
  at the new sample; nonzero stopped-seek state reconstruction is `UNVERIFIED`.
- Production Live/Export M5 parity remains `UNVERIFIED`; `configureM5()` still
  has no application publication call site and T7.3 owns that wiring.

Memory evidence (local prepared-capacity inspection, not aggregate acceptance):
- `sizeof(M5SignalPath)`: 3,034,568 bytes; heap-owned through `SignalPath::m5Path_`.
- Five stereo delay lines now each hold 12 samples per channel at 48 kHz
  with MicroDetune enabled (`480` bytes total). The previously unused Riff
  delay slot now aligns the ordinary/SmartReverb return before Glue.
- `sizeof(SignalPath)`: 218,776 bytes excluding heap-owned M5 and vector backing storage.
- Per-track state: 13,296 bytes × 16 slots = 212,736 bytes inline; track scratch capacity is
  16 × 8,192 floats = 524,288 bytes when prepared.
- Seven new 2×4096 stereo float buses/scratch vectors (`keysBass`, `keysRiff`, `other`, `send`,
  `keysSend`, `m5Wet`, `vocalKey`) account for 229,376 bytes of float payload. Existing
  `vocalBus`/`keysBus` add 65,536 bytes. Exact allocator overhead and indirect M4 object
  allocations remain `UNVERIFIED`; aggregate 224 MiB compliance remains T7.4.

Numerical/RT evidence:
- Historical independent M4 baseline: `ctest -R 'SignalPathTest|LiveExportParityTest'`
  passed 56/56 from `build/m5-t5/baseline-release`.
- Targeted Release evidence on the code/QA candidate: 27/27 passed for
  `M5SignalPathTest`, `M5HarmonicReturnsRtSafety`, `M5BreathGlueRtSafety`,
  and `M5KeysRoutingTailRtSafety`.
- `M5SignalPathTest`: 17/17 passed, including active Bass/Riff routing,
  failed prepared-read fallback and recovery, physical PDC, and partition
  invariance. The focused harmonic and stopped-reset cases passed 2/2.
- `SignalPathTest` and `LiveExportParityTest` passed 56/56 in the candidate's
  Release build, covering the existing M4 path.
- The active configured `SignalPath::process()` path was measured at the
  maximum 4096-frame block for eight warmed blocks: zero observed allocation
  and free calls under the existing host linker interposition witness.
- RT suites: 10/10 passed, including calibrated counters and zero observed
  allocations/frees in the instrumented processing cases.
- See the follow-up measurements and remaining gaps in `docs/tasks/M5-T7/ACCEPTANCE.md`.

## Remaining verification

Production Live/Export M5 parity, aggregate memory, Android/HIL and nonzero
stopped-seek state reconstruction remain `UNVERIFIED`.

Do not claim complete production Live/Export parity, aggregate memory compliance
or HIL acceptance. The preceding T7.2 section is historical; the current task
state and T7.3a submission are recorded above.

Task state: `docs/tasks/M5-T7/STATUS.json`.


## T7.3a acceptance and integration record

Status: `T7_3A_INTEGRATED_WITH_DOCUMENTED_LIMITATIONS`.

Accepted code SHA: `0f7638dea2bb29e933547f0e94000b4b5a7f2005`.
Integration base SHA: `6dc0175de7c0a8fe7f31276bd467d0e24b689bc3`.
Integration final SHA: acceptance documentation commit on `feat/m5-spec021-signal-path-integration`,
fast-forwarded into `feat/m5-adaptive-acoustics`.

CI evidence:
- Linux `49071775140`: 5/5 PASS.
- Extended `49071775135`: 5/6 PASS.
- Fast Feedback `49071775154`: 3/3 PASS.
- Release: 649/649 PASS.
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

Deferred limitations are recorded in `docs/tasks/M5-T7/ACCEPTANCE.md`.

## T7.3b.1 acceptance and integration (current)

- Status: `T7_3B_1_ACCEPTED_AND_INTEGRATED` (limited to T7.3b.1 only).
- Architect decision: ACCEPTED — T7.3b.1.
- Accepted implementation SHA: `dff9658bd154804db50ef9dfb6f03e6e823d9219`.
- Formatting correction SHA: `77eabf5c51970d757e15dc3aeb242b83b12b3cf2`.
- Exact-SHA CI candidate: `e8a59fe48e3f4c568c4d5cce8040892004cccd4a`.
- Acceptance documentation: `docs/handoff/ACCEPTANCE-T7.3B1.md`.
- Acceptance documentation SHA: recorded in the final report of this gate.
- Integration branch: `feat/m5-adaptive-acoustics`, fast-forwarded to the
  acceptance documentation commit (no merge commit, rebase, or force-push).
- Main: unchanged at `8e4b0454335d7c4005952a02d694ab482914a09b`.
- Independent audit: 13/13 scenarios PASS; 714/714 CTest PASS (63.95 s);
  5/5 exact-SHA CI jobs PASS; M4 parity 245,760 finite samples, maxAbs = 0.
- Verification boundaries preserved: CI-reported counts, raw sanitizer logs,
  APK ABI, Android runtime/HIL, measured aggregate memory, and device RT
  acceptance are NOT verified and are not upgraded.
- Deferred: QA-INFRA-ASAN-EVIDENCE-01 (see
  `docs/handoff/QA-INFRA-ASAN-EVIDENCE-01.md`); T7.3b.2, T7.3b.3, T7.3c,
  full M5 Live/Export parity, T7.4, Android runtime/HIL.
- No main merge, release tag, or further T7.3b.x work authorized.

## T7.3b.2 publication and exact-SHA CI gate (current)

- Implementation branch: `feat/m5-spec021-signal-path-integration`
- Accepted T7.3b.1 base: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`
- Checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b`
- Checkpoint B: `5f269b2193bcb36b0e0429cb9df10110008d3618`
- Checkpoint C local verification accepted; handoff: `docs/handoff/HANDOFF-T7.3B2-C.md`
- Local Release CTest: 750/750 PASS; all 714 T7.3b.1 baseline names preserved.
- Exact-SHA CI submitted with marker `[verify-no-storage]`; independent acceptance audit pending.
- Integration and main remain unchanged.

## T7.3b.2 integration gate (current)

- Status: `T7_3B_2_ACCEPTED_AND_INTEGRATED` (limited to T7.3b.2).
- Accepted implementation SHA: `9985d3e02b75bdc855f09249d54d62c5ea288b35`.
- Checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b`.
- Checkpoint B: `5f269b2193bcb36b0e0429cb9df10110008d3618`.
- Acceptance documentation: `docs/handoff/ACCEPTANCE-T7.3B2.md`.
- CI: https://github.com/obuhow/MyAndroidDAW/actions/runs/49249091307 (5/5 PASS).
- Integration authorized as fast-forward to the acceptance documentation commit.
- Next task: T7.3b.3 — Seek/PDC architecture investigation (not started).
- Open risks preserved: `M5-RT-CALLBACK-SERIALIZATION-01`,
  `M5-TRANSPORT-PROVISIONAL-AUDIO-01`, `QA-INFRA-ASAN-EVIDENCE-01`.
