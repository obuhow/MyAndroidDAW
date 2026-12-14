# M5-T7.3b.2 — Architect Acceptance Summary

**Label:** This document is an explicitly labelled architect acceptance summary.
Evidence is taken from the task specification, repository history, checkpoint
handoffs A/B/C, local verification records, and the CI references cited in
section 9. No independent report is fabricated.

Status: `T7_3B_2_ACCEPTED_AND_INTEGRATED` (limited to T7.3b.2 only).
Do not claim full M5 acceptance.

## 1. Accepted SHAs

- Accepted implementation SHA (code + CI candidate):
  `9985d3e02b75bdc855f09249d54d62c5ea288b35`
  (`docs(m5): submit T7.3b.2 for verification [verify-no-storage]`).
- Checkpoint A: `9e3b3737675473b52a29c0e66b6b0b929fe0147b`
  (`feat(m5): implement controlled playback transitions (#T7.3b.2-A)`).
- Checkpoint B: `5f269b2193bcb36b0e0429cb9df10110008d3618`
  (`feat(m5): preserve compatible playback during render replacement (#T7.3b.2-B)`).
- Accepted candidate tree: `d1bf6262b172078f63f71024bbb3b0913e27bfc2`.
- Integration base: `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`.
- Expected main (unchanged): `8e4b0454335d7c4005952a02d694ab482914a09b`.
- Accepted T7.3b.1 base (preserved): `e2d30e3174e01b68c05f0f0c2a335212e30bf08a`.
- Acceptance documentation SHA: recorded in the final report of this gate
  (this commit; see section 12).

Direct ancestry verified: base → A → B → accepted CI candidate.

## 2. Independent audit verdict

Independent audit verdict: **ACCEPTED — T7.3b.2.**

- A01–A18: PASS.
- B01–B22: PASS.
- REV-A01–REV-A04: PASS.
- REV-B01–REV-B04: PASS.
- Independent I01–I16: PASS.
- No unresolved P0/P1 findings.
- Full independent Release regression: 750/750 PASS, 58.68 seconds, exit 0.
- All 714 accepted T7.3b.1 registrations preserved (750 current).

This acceptance is limited to T7.3b.2. It does not constitute full M5
acceptance.

## 3. Approved reduced architecture

- Controlled playback replacement on top of the accepted T7.3b.1
  stopped-boundary infrastructure.
- Checkpoint A: controlled stop/drain, incompatible mutation, and optional
  playback restart with complete M4; intent arbitration; provisional callback
  admission and rollback.
- Checkpoint B: compatible refresh admission, deferred activation,
  replacement-request lifecycle, latest-request-wins, bounded metadata-only
  deferred intent.
- No new DSP graph, no new resource-bearing generation, no RT resource
  ownership work.
- `AudioEngine::onAudioReady()` is byte-identical to the accepted base.
- No production, test, build or workflow changes in this acceptance gate
  (documentation only).

## 4. Scenario results

- A01–A18 (controlled transport transition): PASS (see
  `docs/handoff/HANDOFF-T7.3B2-A.md`).
- B01–B22 (replacement lifecycle and latest-request-wins): PASS (see
  `docs/handoff/HANDOFF-T7.3B2-B.md`).
- REV-A01–REV-A04 (reconciliation review items): PASS.
- REV-B01–REV-B04 (reconciliation review items): PASS.
- Independent I01–I16: PASS.
- Integrated 16-step lifecycle scenario: PASS (see
  `docs/handoff/HANDOFF-T7.3B2-C.md` section 4).

## 5. Numerical evidence (independently verified)

- Controlled restart (Gain): 224 finite samples total across four coordinate
  blocks (128 + 64 + 16 + 16), maxAbs = 0.
  - Position 10: 128 samples.
  - Position 26: 64 samples.
  - Position 42: 16 samples.
  - Position 50: 16 samples.
  - Total: 224 samples.
- Compatible refresh: 96 finite samples, maxAbs = 0, effective latency 47
  samples unchanged.
- Continuous editing: 128 finite samples, maxAbs = 0, exactly one
  M5-induced restart.
- Historical M4 parity: 245,760 finite samples, maxAbs = 0.
- Negative control: maxAbs = 0.0331457.
- Acceptance threshold: maxAbs <= 2e-6.

Checkpoint C's 128-sample headline result was a subset of the complete
224-sample witness set; no conflict.

Historical reference provenance and fixture hashes (preserved from the
independent audit):

- Archived direct-DSP probe reproduced `/tmp/opencode/t72-baseline/old.pcm`
  byte-for-byte.
- Historical engine SHA: `b260ea120e5cdf8fee57831a167b62c1b6b933d4`.
- Fixture: `/tmp/opencode/m5-d-witness/fixture.wav`.
- Live capture SHA-256: `873b70753af2d32ee8c2bae22516619178eeb96cbea44b0d1a55d9d25caf2f01`
  (245,760 finite interleaved samples, peak 0.909931123).

Audible continuity and PDC correctness are NOT claimed.

## 6. Resource accounting

Production coordinator capacity: two admitted entries.

- Coordinator generic hard capacity: eight entries.
- Active, Preparing, Ready and Retiring entries share the production two-entry
  limit.
- One metadata-only deferred intent.
- Deferred value size: 4304 bytes.
- Optional owner size: 4312 bytes.
- Value cap: 4608 bytes.
- Inline path: 4096 bytes.
- Zero deferred PCM pins, entries or reservations.
- Conservative allowance for one additional transient capture.

Preserved existing resource limits:

- Worker temporary: 128 MiB.
- Resident derived PCM: 64 MiB.
- Resident timeline/indexes: 32 MiB.
- Aggregate incremental target: 224 MiB.
- Derived cache: 1 GiB.

Admitted entry count is logical accounting, not distinct PCM allocation count.
Measured allocator consumption, RSS and T7.4 compliance remain pending.

## 7. Exact-SHA CI evidence

Required run: https://github.com/obuhow/MyAndroidDAW/actions/runs/49249091307

Exact head SHA: `9985d3e02b75bdc855f09249d54d62c5ea288b35`

All five jobs executed and passed:

- clang-format: 151514328293.
- core-dsp Release: 151514328111.
- core-dsp ASan + UBSan: 151514327861.
- core-dsp TSan: 151514328423.
- Android debug APK: 151514328168.

Android Kotlin unit-test step passed.

Artifacts:

- app-debug-apk: 16731714163.
- kotlin-junit-xml: 16732861560.

Artifact sizes, digests, URLs and expiration timestamps are preserved from the
verified reports. Metadata verification is distinguished from content
verification: raw CI logs, actual CI CTest counts, Kotlin test counts,
sanitizer transcripts and APK contents remain unverified due to authentication
limitations.

## 8. Extended verification infrastructure

`QA-INFRA-ASAN-EVIDENCE-01` preserved and updated in
`docs/handoff/QA-INFRA-ASAN-EVIDENCE-01.md`.

Extended run: `49249091279`.

Observed:

- Required sanitizer sub-jobs succeeded.
- Strict Release + manifest succeeded.
- Storage Witness job succeeded.
- Aggregate report failed at Generate report.
- Missing witness-metrics artifact reported in job annotations.
- Five-minute and thirty-minute storage witnesses skipped by the selected
  profile.
- Report-generation script requires leak-configuration evidence and witness
  evidence.
- Raw logs inaccessible.

The exact missing `detect_leaks=1` evidence was not independently observed in
this run.

Deferred infrastructure task extended to cover:

1. Reliable evidence of actual sanitizer process configuration.
2. Profile-aware mandatory artifact validation.
3. Distinguishing intentionally skipped witnesses from missing required
   evidence.
4. Positive and negative tests for the evidence collector.
5. Preservation of genuine sanitizer and required-witness failure detection.

Infrastructure correction remains required before final M5 release. No
workflows or scripts modified in this gate.

## 9. Open risks (preserved)

- `M5-RT-CALLBACK-SERIALIZATION-01`.
- `M5-TRANSPORT-PROVISIONAL-AUDIO-01`.
- `QA-INFRA-ASAN-EVIDENCE-01`.

Explicitly recorded:

- Host RT verification does not establish Android device callback serialization.
- Provisional M4 PCM may be rendered before restart commits.
- Rollback prevents obsolete committed playback but does not prove absence of
  audible output.
- Software project position is not hardware/audible position.
- Seek/PDC remains T7.3b.3.
- Production pump scheduling remains T7.3c.
- Measured memory remains T7.4.
- Complete Live/Export parity remains pending.
- Android runtime and HIL remain pending.

Full M5 is NOT accepted.

## 10. Verification boundaries (preserved, not upgraded)

- CI job conclusions verified for the accepted SHA.
- CI-reported Release, ASan/UBSan, TSan and Kotlin test counts are NOT
  VERIFIED.
- Raw sanitizer logs and artifact contents are NOT VERIFIED.
- Actual APK ABI contents are NOT VERIFIED.
- Android runtime and HIL are NOT VERIFIED.
- Measured aggregate memory compliance is NOT VERIFIED.
- Host RT evidence does not establish device RT acceptance.
- Audible continuity and PDC correctness are NOT claimed.

## 11. P2/P3 findings

- No P0 or P1 findings reported.
- Minor findings remain tracked as deferred work under section 9 and are not
  silently dismissed.

## 12. Integration authorization

Normal fast-forward integration of `feat/m5-adaptive-acoustics` to the
acceptance documentation commit is authorized. No merge commit, rebase or
force-push. Main is not merged; no tags or releases are created.

Next task: T7.3b.3 — Seek/PDC architecture investigation. No implementation
of the next task in this gate.

## 13. Architect acceptance decision

ACCEPTED — T7.3b.2 (limited scope). Integration authorized as a fast-forward
of `feat/m5-adaptive-acoustics` to the acceptance documentation commit, with
no merge commit, rebase, or force-push. Main is not merged; no tags or releases
are created.