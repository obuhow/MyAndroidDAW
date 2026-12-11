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

Status: `T7_2_SUBMITTED_FOR_CI`.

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

## T7.2 checkpoint

Status: `IMPLEMENTED_VERIFICATION_PENDING`.

Base SHA: `73bf4c1a9f4d067974eee29b74714bf7fdae1a54`.

Local evidence (not a substitute for CI acceptance):
- Release CTest: 611/611 passed, including all three RT executables after discovery.
- `M5SignalPathTest`: five tests passed, covering disabled zero latency, all-or-nothing
  missing input, unsupported rate, 44.1/48 kHz serial PDC, and explicit stale/invalid/range
  statuses.
- RT witnesses: 9/9 passed with zero processing allocations/frees where instrumented.
- ASan/UBSan local build was stopped after the harness timeout while compiling the final test
  object; no compiler diagnostic was emitted. CI evidence is required.
- TSan was not run locally; CI evidence is required.
- Integrated production M5 Live/Export numerical parity, physical impulse offsets, and
  independent M4 maxAbs parity are `UNVERIFIED` because no production `configureM5()` call
  site exists yet; T7.3 owns publication/wiring.
- Memory measurements are partial prepared-capacity accounting only; aggregate memory
  compliance remains unresolved and belongs to T7.4.

Final Extended CI status: storage witness PASS; aggregate report FAIL. Aggregate report
correction remains a T7.4 obligation.
