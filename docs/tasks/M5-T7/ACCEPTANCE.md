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
- Final Extended CI: #48744234765 (current SHA), PENDING (storage witness in progress).

Verified metrics:
- Dry/wet bitwise equality: verified.
- Actual bass transitions: 79 / 479.
- Actual wet-generation lifecycle: verified.
- Peak RSS: 14608 / 15712 KiB.
- Production disk quota: 1 GiB.
- Test-only long witness quota: 32 GiB.

Changes after accepted long witnesses limited to CI configuration and formatting (dsp-extended.yml; M5StorageWitness.cpp clang-format).

Unverified / not marked PASS:
- Final 30-minute verification on current SHA: PENDING (do not restart).
- Aggregate memory accounting (T7.2/T7.3).
- Production quota admission recording.
- verification-report.json artifact (pending Extended CI completion).

Open obligations:
- T7.2: SignalPath DSP state and PDC memory accounting.
- T7.3: worker, resident PCM, timeline/index and active/pending/retiring bundle memory accounting.
- T7.4: aggregate 224 MiB verification and final complete CI.
- T9: Android hardware performance and HIL.

Final Extended CI status: PENDING (storage witness in progress; other Extended jobs PASS).