# M5-T7 / Spec 021 handoff

Status: `T7_1_INTEGRATED_WITH_LIMITATIONS`.

Branch: `feat/m5-spec021-signal-path-integration`
Base SHA: `e3b3b1e7403c73753e4da68c520d8bd7e888bc2f`
Checkpoint SHA: `d88766d1d42e4be0a6089dab36d4f1895f917c7f`
Accepted SHA: `bb647ea1ec0820b6859197cea93287a7af047697`

T7.1 status: `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

T7.1 checkpoint preserved. Do not start T7.2 until integrated base confirmed (done).

Integration branch: `feat/m5-adaptive-acoustics`
Integration before SHA: `e3b3b1e7403c73753e4da68c520d8bd7e888bc2f`
Integration after SHA: `bb647ea1ec0820b6859197cea93287a7af047697` (fast-forward)

CI-01 adds async verification workflow `dsp-extended.yml`, scripts under `scripts/qa/`,
version-controlled witness `core-dsp/tests/witnesses/M5StorageWitness.cpp`, task state
under `docs/tasks/M5-T7/`.

Evidence:
- Smoke R7: CI #48726678342 (historical, SHA 9893438f94887fbcf90e5365f466adcd36609302).
- Storage 5 min R8: CI #48734619593 (historical, SHA f3facf55b37a1f9f28426c8f15b4f9754da5c491), 14400000 PCM frames.
- Storage 30 min R8: CI #48738155079 (historical, SHA dfaa33d0bbaefc82685c39b87c84847d69176b5b), 86400000 PCM frames.
- Final Linux CI: #48744234856 (PASS, SHA bb647ea1ec0820b6859197cea93287a7af047697).
- Final Extended CI: #48744234765 (PENDING - storage witness in progress, SHA bb647ea1ec0820b6859197cea93287a7af047697).
- Final Fast Feedback CI: #48744234975 (PASS, SHA bb647ea1ec0820b6859197cea93287a7af047697).

Dry/wet bitwise equality verified. Actual bass transitions: 79 / 479.
Actual wet-generation lifecycle verified. Peak RSS: 14608 / 15712 KiB.
Production disk quota: 1 GiB. Test-only long witness quota: 32 GiB.

Open obligations:
- T7.2: SignalPath DSP state and PDC memory accounting.
- T7.3: worker, resident PCM, timeline/index and active/pending/retiring bundle memory accounting.
- T7.4: aggregate 224 MiB verification and final complete CI.
- T9: Android hardware performance and HIL.

Next action: T7.2 on `feat/m5-spec021-signal-path-integration` at accepted SHA `bb647ea1ec0820b6859197cea93287a7af047697`.

Task state: `docs/tasks/M5-T7/STATUS.json`.