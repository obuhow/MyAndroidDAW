# M5-T7 CI-01

Objective: Async agent development and extended DSP QA infrastructure.

Scope: CI workflows, QA scripts, version-controlled witness, deterministic PCM fixture, compact handoff, AGENTS policy.

Spec: docs/specs/021-m5-signal-path-integration.md

Authorized: .github/workflows, scripts/qa, core-dsp/CMakeLists.txt, witness source, docs/tasks, AGENTS.md, HANDOFF.md.

Status: `T7_2_INTEGRATED_WITH_LIMITATIONS`.

Accepted SHA: `bb647ea1ec0820b6859197cea93287a7af047697`
Integrated into: `feat/m5-adaptive-acoustics` (fast-forward).

## T7.2 acceptance

Accepted code SHA: `6d63a14b8fb3056cf2516a71fc6afc18e78466c9`.

T7.2 is accepted as `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`. Standard CI
#48908152978: 5/5 PASS. Extended CI #48908152957: Release, ASan+UBSan, TSan
and Storage Witness PASS; Aggregate report FAIL. Fast Feedback #48908153015:
3/3 PASS.

T7.2-R1 resolved the ASan stack-buffer-overflow. The stereo buffer contract is
documented, Non-Ready preflight occurs before PCM reads, historical active M5
partition evidence is `maxAbs=0`, `RMS=0`, non-finite=0, and physical PDC and
routing evidence is recorded by T7.2-QA.

Production Live/Export parity, aggregate memory compliance, production quota
admission, nonzero stopped-seek reconstruction, Android/HIL acceptance, and
T7.3/T7.4 criteria remain UNVERIFIED. No complete production parity, aggregate
memory compliance, or HIL acceptance is claimed. T7.3a has not started.
