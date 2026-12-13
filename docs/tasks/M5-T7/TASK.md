# M5-T7 CI-01

Objective: Async agent development and extended DSP QA infrastructure.

Scope: CI workflows, QA scripts, version-controlled witness, deterministic PCM fixture, compact handoff, AGENTS policy.

Spec: docs/specs/021-m5-signal-path-integration.md

Authorized: .github/workflows, scripts/qa, core-dsp/CMakeLists.txt, witness source, docs/tasks, AGENTS.md, HANDOFF.md.

Status: `T7_3A_R3_VF1_SUBMITTED_FOR_CI`.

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
memory compliance, or HIL acceptance is claimed. The T7.2 acceptance and
original T7.3a submission records are historical.

## T7.3a R3-VF1 submission

Scope: repair the standalone preparation memory witness after the
[R3 audit](../../reports/M5-T7.3A-R3-INDEPENDENT-AUDIT.md) without changing
production behavior. Verification covers GCC 13 strict Release, simultaneous
accounting and allocation self-tests, and the local CTest manifest comparison.
See [acceptance evidence and remaining criteria](ACCEPTANCE.md#t73a-r3-vf1-submission-record).

## Original T7.3a submission

Status: `T7_3A_SUBMITTED_FOR_CI`.

T7.3a adds the bounded `M5RenderCoordinator` control/worker lifecycle for
immutable render bundles. It covers request identity and latest-request-wins
coalescing, per-bundle DAG completion, quota/capacity admission, cancellation
and failure release, stopped-boundary activation, callback-epoch retirement,
and copied active `M5SignalPathConfig` publication. The coordinator is
control/worker-thread only; the RT callback does not call it and no atomics are
introduced into the coordinator.

Checkpoint A (identity/DAG/state/ownership), checkpoint B
(coordinator/cancellation/publication/resource admission), and checkpoint C
(preparation and negative-control verification) are complete in the candidate.
The new coordinator tests are registered additively in `core-dsp/CMakeLists.txt`.

Local CI-first evidence is limited to the incremental Release target build
with `-Wall -Wextra -Wpedantic -Werror` and one targeted CTest invocation:
`M5RenderCoordinatorTest` passed 10/10 with `-j1`. Full Release, ASan+UBSan,
TSan, Android, storage witnesses, aggregate memory accounting, and the
verification artifact remain CI obligations; no local sanitizer or long
witness result is claimed.

Production wiring is deliberately deferred to T7.3: there is still no
application call site for `SignalPath::configureM5()`. In particular,
`AudioEngine` stopped-boundary preparation/start/stop wiring must be added by
T7.3 without replacing borrowed providers before their acknowledged epoch.
`OfflineMixdown` likewise remains on its existing export path; T7.3 must make
export wait for or construct the requested Ready bundle, or explicitly select
and report a coherent fallback, so Live and Offline cannot silently diverge.
