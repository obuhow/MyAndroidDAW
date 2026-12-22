# M5-T8.1d — Voice projection / observation checkpoint

**PARTIAL / NOT ACCEPTED.** Branch: `feat/m5-t81d-voice-register`.
Base: `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6`.
Candidate: the implementation commit containing this document; resolve its full
SHA from Git before verification. No main merge or release is authorized.
Historical T8.1c acceptance is not superseded by this checkpoint.

## Implemented boundary

- A stopped-prepared, sample-driven `VoiceProfileProjection` selects base,
  Chest, or Falsetto vocal dynamic EQ. Manual selection survives invalid/unvoiced
  features; missing selected profiles fall back to base, without substitution.
- An absent profile band group inherits base bands. `profileApplied` reports
  profile selection separately from `usingBaseBands` and estimator validity.
- All three EQ histories advance on each processed sample. No EQ topology is
  changed in the callback. Buffer capacity is included in `preparedBytes()`;
  this does **not** prove complete production resource-admission coverage.
- The seam resets pending classifier history on sample discontinuity. It does
  not count two sparse observations as 150 ms of continuous evidence. This is
  **not** cold-seek reconstruction from a prepared event sequence.
- A single-writer snapshot contains sample position, configuration revision,
  estimator result, pitch confidence, effective profile and band-source flags.
  Payload words and sequence are lock-free atomics, not a plain-data seqlock.
  Readers make at most three attempts, with no allocation or writer wait.
  `M5SignalPath` publishes once after a successful block and on stopped reset.
  Reset/prepare and callback publication must never be concurrent writers;
  readers must not outlive the path owner.

## Evidence scope

Targeted tests cover selection, fallback, disabled passthrough, independent EQ
response, reprepare removing calibration, exact continuous dwell, discontinuity,
unvoiced Manual, malformed features, inherited bands, concurrent snapshot
coherence, reset invalidation, and shared-graph partition invariance (128/257).
The graph witness exercises `M5SignalPath`, **not** the authored JNI transaction
or production `OfflineMixdown`. It must not be reported as end-to-end
Live/Export acceptance.

Local Release (`-Wall -Wextra -Wpedantic -Werror`) build succeeded. Targeted
CTest passed **60/60**, including **12/12** projection tests (0.74 s total).
Exact-SHA CI remains unverified. Historical tests from an earlier working tree
are not evidence for this candidate.

## Remaining gates — not deferred by this checkpoint

1. Selected-clip calibration and explicit Manual/Auto/section policy in authored
   Kotlin state, persistence and native transaction. Existing `active == null`
   must not implicitly mean Auto. Portable calibration policy remains an owner
   decision; do not invent statistics or derive calibration from clip IDs.
2. Ordered half-open section overrides and bounded prepared decision events,
   validity/revision spans, event-memory cap and cold-seek reconstruction.
3. Shared M4 ownership for vocal and Keys profile bands, intensity/bypass,
   aligned transitions, and no duplicate base/profile EQ or send processing.
   The current vocal-bus projection is an internal disabled-by-default seam.
4. Mirror production feature input, project/bundle identity in observations,
   lifecycle-safe native status transport, JNI decode and Compose meter.
5. Authored production Live and pinned Export witnesses, T8.1e, mandatory and
   extended CI on the exact candidate SHA, and independent architect / standards
   / spec gates. No acceptance ID is closed by these unit tests.
6. APK, Android JNI/SAF, capture/overdub, process-death, directory-fsync,
   power-loss and owner device HIL remain unverified until matching T9 evidence.

Mixed-clip routing and global `defaultRole` remain deferred. Existing acceptance
IDs and historical final-acceptance reports are unchanged.

## Task Metrics Report

| Field | Value |
|---|---|
| Project / Milestone | MyAndroidDAW / M5 |
| Task ID / Complexity | M5-T8.1d host projection checkpoint / L |
| Model / Provider | GPT-5.6 Sol / OpenAI |
| Base SHA | `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6` |
| Final SHA | Implementation commit containing this handoff; exact SHA required at verification |
| Task created | UNKNOWN |
| Execution started / finished | UNKNOWN; checkpoint timestamp available from Git |
| Acceptance finished | UNKNOWN — gates remain open |
| Estimated duration / Actual elapsed time | UNKNOWN / UNKNOWN |
| CI waiting time / Blocked time | No long CI wait in this checkpoint / UNKNOWN |
| Rework time / Human intervention time | UNKNOWN / UNKNOWN |
| Input / Output / Cached tokens | UNKNOWN / UNKNOWN / UNKNOWN |
| Compactions / Model switches | UNKNOWN / UNKNOWN |
| Provider errors / Actual cost | UNKNOWN / UNKNOWN |
| Tool errors | Earlier wrong test executable path; corrected. `gh auth status` reports no authenticated host. |
| Acceptance attempts / First pass acceptance | 0 / UNKNOWN |
| Defects found | Unsafe plain cross-thread observation API; sparse dwell evidence; retained prior calibration; untracked EQ buffer capacity; malformed feature handling; inactive EQ history |
| Defects fixed | Host seam changes address these boundaries; production integration remains open |
| Tests before | Earlier 3/3 projection tests are historical working-tree evidence only |
| Tests after | Strict Release build PASS; targeted CTest 60/60, including 12 projection tests, 0.74 s; full suite and sanitizers remain CI obligations |
| CI status | NOT VERIFIED on candidate SHA; mandatory push workflow is `.github/workflows/ci.yml`; extended workflow requires explicit dispatch for this branch |
| Independent review | NOT REQUESTED / NOT ACCEPTED |
| Final status | PARTIAL — internal DSP/observation checkpoint only |

### Analysis

- Main effort: separating a host graph seam from the missing authored production
  pipeline; no measured per-operation duration is available.
- Repeated work: incremental C++ compilation after expanding observation and
  graph tests. Local sanitizer and long witnesses remain CI obligations under
  RESOURCE-GUARD-02.
- Rejected hypothesis: existing saved voice profiles already reach native M5
  configuration. They do not; measured analysis currently replaces M4 bands,
  while session configuration does not transport profile policy/calibration.
- Workflow improvement: bind the next authored checkpoint to an immutable
  accepted-configuration and prepared-event identity before exposing a meter.
- Infrastructure: SSH remote lookup works; GitHub CLI authentication is absent.
  This does not imply CI or artifact verification succeeded.
