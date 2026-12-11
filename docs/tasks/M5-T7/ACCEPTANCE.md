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

Status: `T7_2_LOCAL_OFFLINE_VERIFICATION_COMPLETE_CI_UNVERIFIED`.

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

Status: `LOCAL_OFFLINE_VERIFICATION_COMPLETE_CI_UNVERIFIED`.

Base SHA: `73bf4c1a9f4d067974eee29b74714bf7fdae1a54`.

Local evidence (not a substitute for CI acceptance):
- Production fix commit: `5242093`, prepared PCM is routed to Bass and the
  caller Riff bus remains the Riff adaptive input.
- Historical independent M4 baseline: 56/56 `SignalPathTest` and
  `LiveExportParityTest` tests passed from `build/m5-t5/baseline-release`.
- Current targeted Release subset: 21/21 passed with `-j1`, including 11
  `M5SignalPathTest` cases, three harmonic-return RT cases, five Breath/Glue
  RT cases, and three Keys routing/tail RT cases.
- Active tests cover prepared Bass routing, Riff isolation, atomic fallback
  and recovery, physical parallel/serial PDC at 44.1/48 kHz, and partition
  invariance for 1/64/128/256/511/512/1024/4096 frames against `2e-6`.
- RT witnesses: 9/9 passed with zero processing allocations/frees where instrumented.
- The configured active `SignalPath::process()` host witness reports zero
  allocation/free calls over eight warmed 4096-frame blocks.
- ASan/UBSan local build was stopped after the harness timeout while compiling the final test
  object; no compiler diagnostic was emitted. CI evidence is required.
- TSan was not run locally; CI evidence is required.
- Integrated production M5 Live/Export numerical parity and independent M4
  maxAbs parity are `UNVERIFIED`; no production `configureM5()` publication
  call site exists yet and T7.3 owns publication/wiring.
- Full CI, ASan/UBSan, TSan, aggregate memory, production quota admission,
  Android performance, and HIL remain `UNVERIFIED` in this offline session.
- Memory measurements are partial prepared-capacity accounting only; aggregate memory
  compliance remains unresolved and belongs to T7.4.

Final Extended CI status: storage witness PASS; aggregate report FAIL. Aggregate report
correction remains a T7.4 obligation.
