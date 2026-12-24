# M5-T8.1d — Voice projection / observation checkpoint

**M5 software RC checkpoint — SOFTWARE QUALIFIED; owner HIL pending.** Branch:
`feat/m5-final-rc-candidate`. This handoff preserves the historical T8.1d
records below; current status is tracked in the M5 execution ledger and RC
qualification report.
Base: `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6`.
Initial candidate: `511b4b740caf2cca7380fa9575bcd53280af6e00`.
Section-policy candidate: `613a39fd63b9d26a21dc401503638323f761d156`.
Authored-band transport candidate: `cb2e6d491d8c925ef5ede63222a8b617ca9807a6`.
Explicit-mode candidate: `19cdc396bd0ffdeb2d1b9ccdde4b683b5e113f24`.
Project-section transport candidate: `7bbb1a044e2b90fc619cb41fcbf47557b33a5e1e`.
Manual-unspecified policy candidate: `5b5625757542f8fc726e123539f676988ddf5f28`.
Authored conversion candidate: `bf9ed1c4cc0f2f24defa1356688577611e9b3d40`.
Context-owned capture candidate: `fbe2fcf90c1aa03341f6fc8f8a7bfd0e9d906160`.
Coherent M4/voice capture candidate: `b26ec61b38ade083fa8812cd7cf20ded7fc8b96b`.
Calibration admission hardening candidate: `38dfc9678f83acdbe104e6cf605006b53cc0bd66`.
Estimator Auto validity candidate: `7fb8bcc5200eec7389ca11d488728b546979460a`.
No main merge or release is authorized.
Historical T8.1c acceptance is not superseded by this checkpoint.

## Активный checkpoint M5-FINAL-COMPLETION

Ветка и remote: `23aa5a1bc2c02d103fc59330edf2722b7a1b72c9`, tree
`b52eecef4113e217b53f308c158383dca480288c`; интеграция: `3fe6388`.
Текущий статус и полный Task Metrics Report — в
[журнале M5](../tasks/M5-EXECUTION.md#m5-final-completion--активная-очередь).
Сводка и матрица гейтов — в [RC qualification report](../reports/M5-RC-QUALIFICATION.md).

- F02: после замечания к компонентному witness появился production
  Live/pinned Export тест с разрывом вокала, переходом профиля и повтором.
  Он выявил зависимость выхода EQ от границы блока. Исправление подаёт
  нули в профильный insert в пустом Live-блоке и сохраняет хвост фильтра.
  Focused host 41/41, 0 битовых расхождений, XML под exact SHA. Scoped source
   GO от обоих обзоров на `11fb371`. Дополнительный тест Chest→base выявил
   494 битовых расхождения в разрыве; `0288455` исправил их, 6 144 значения
   совпали побитно. Focused host 78/78, allocation probe для тихих
   профильных блоков 0/0. Production fixture дополнен A/B Vocal-send delta
   относительно zero-extended no-send baseline и complete-M4 fallback на
   Vocal-gap timeline; focused local Release subset прошёл 12/12. На текущем
   checkpoint F02 source scope закрыт; exact-SHA Full Extended подтвердил общий
   software gate, а физический HIL остаётся отдельным F10.
- F03: calibrated/neutral Auto, dwell, authored секции, stop/seek и Live/Export
  подтверждены на хосте. На APK `0288455` подтверждены обе Android-калибровки,
  effective Auto в Live и побитный Export после холодного запуска.
- F04: независимый source GO на `11fb371`; AVD PASS на APK `0288455` — P08
  EQ/send/zero, Active после холодного запуска, custom Export, явный M4
  при Missing, побитные WAV для Undo/Redo, SAF import/export с отменой,
  отклонением malformed JSON и отказом провайдера на чтении.
  APK artifact `17733201916`.
- Для `0288455` [Mandatory 51500727379](https://github.com/obuhow/MyAndroidDAW/actions/runs/51500727379)
  PASS 5/5 (881/881 нативных тестов, Kotlin 271/271), APK `17733201916`.
  [Full Extended 51500729496](https://github.com/obuhow/MyAndroidDAW/actions/runs/51500729496)
  PASS 6/6: Release и оба sanitizer jobs по 881/881, numerical 17/17,
  leak detection, storage 5/30 минут и preparation memory PASS.
   Этот run остаётся историческим evidence для предыдущего кандидата.
   F06 recipe/calibration disposition принят владельцем.
   Evidence: `~/projects/ci-evidence/m5-final/<полный SHA>/`.
   Текущий RC `23aa5a1` получил terminal Full Extended PASS; integration, main
   и release не продвинуты.
  F06 disposition: четыре v5 factory recipes реализованы отдельными IDs
  (`chest_felt`, `falsetto_air`, `ghost_duet`, `bellows_room`) на утверждённых
  M4 bases; project-local Auto calibration не входит в portable preset.
  Targeted Kotlin suite для recipe registry/round-trip прошёл 47/47 локально;
  это не заменяет exact-SHA CI или независимую приёмку.

Continuation artifacts:

- `docs/tasks/M5-T8.1D/ORIGINAL-PROMPT.md` — verbatim archived owner
  delegation `M5-AUTONOMOUS-COMPLETION`.
- `docs/tasks/M5-T8.1D/PROMPT-T8.1D-CONTINUATION.md` — resumable prompt for a
  new session; distinguishes the original delegation from the later owner
  continuation instruction and does not claim acceptance.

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
For the initial candidate only, GitHub API confirms mandatory
[run 50937420193, attempt 1](https://github.com/obuhow/MyAndroidDAW/actions/runs/50937420193):
5/5 successful jobs (format, Release, ASan/UBSan, TSan, Android debug APK/Kotlin),
all on `511b4b740caf2cca7380fa9575bcd53280af6e00`. Numerical-evidence steps
restricted to the T7.4 branch were skipped; extended verification was not run.
Artifact metadata was retrieved, but ZIP contents were not downloaded/validated:

| Artifact | ID | API digest (SHA-256) |
|---|---|---|
| core-dsp-asan-ubsan-stopped-boundary | 17498380018 | `1f2e0917c993ad5dfc6c07a885a81165cf132ea5eb8981ce6d8c56bed94722a4` |
| core-dsp-asan-ubsan-evidence | 17497029610 | `41367453c7b541e1fb22603782e3ef109b0b52cbc25d2ebc0b93820f77a635c2` |
| kotlin-junit-xml | 17496782804 | `249b9f6519db27649495ab7d4156d4894215a769db35a5e4032a9e2292149f78` |
| app-debug-apk | 17495803708 | `8477e81262f62f89627983dcb3ff948f6b37b0ee0bf4ac569c600bfc215b6fc0` |

These outcomes do not transfer to a successor SHA and do not establish device
behavior, raw-artifact validation or independent acceptance.

## Section-policy checkpoint

- Internal prepared policy supports up to 128 ordered, nonoverlapping half-open
  sample intervals. This is an implementation admission cap, not a new product
  limit or the Auto event-memory cap. Excess count, negative/empty ranges,
  overlap/out-of-order intervals and invalid identities reject before mutation.
- Section profile overrides explicit session Manual/Auto. An unavailable section
  profile uses base bands, never the session's alternative Manual profile.
- Fixed storage and bounded binary lookup support direct/reverse sample lookup
  without RT allocation. Storage is included in the owning object's `sizeof`
  and hence in its existing `preparedBytes()`; production admission still needs
  a full resource witness. No section storage is dynamically allocated.
- Mode changes reset classifier history. Returning from a Manual section to Auto
  starts new continuous evidence; this is not cold-seek reconstruction of an
  offline Auto trace. EQ output switching remains unaligned/unramped and must
  not be enabled as a completed production transition implementation.
- Tests cover boundaries, adjacent intervals, gaps, backwards seek, reprepare,
  missing selected profile, Auto dwell after a section, validation/admission and
  independent EQ output across section boundaries with block sizes 128/257.
- Local successor checks: incremental strict Release PASS; targeted CTest
  **64/64**, including **16/16** projection tests, 0.74 s.
  Exact-SHA CI [run 50941812076](https://github.com/obuhow/MyAndroidDAW/actions/runs/50941812076)
  completed successfully: all 5 jobs report success on
  `613a39fd63b9d26a21dc401503638323f761d156` (Release, ASan/UBSan,
  TSan, format, Android debug APK/Kotlin). Archive contents were not validated;
  extended CI and independent gates remain open.

## Authored-band transport checkpoint

- M5 configuration wire v8 transports Chest/Falsetto portable vocal and Keys
  bands through Kotlin session configuration and JNI into fixed native storage.
  Profile identity, not list order, determines the slot. Existing preset/project
  persistence remains the source of authored data; no schema migration is added.
- Presence is separate from empty/inherited bands. Legacy `active == null` is
  encoded as unspecified (0), never Auto. Names, clip IDs, formants and flags
  remain authored metadata; none is interpreted as calibration statistics.
- Native admission checks mask/selection, bounded shapes, finite band values,
  established M4 ranges and exact boolean fields before mutation. Keys profile
  bands use the existing portable `sidechain_dynamic` validation contract.
  Unused storage is normalized for semantic NoOp. Profile changes participate
  in the existing settings revision and six-word transaction acknowledgement.
- Validate-only, rejection, stale requests and clear/no-op behavior have new
  host tests; Kotlin tests cover identity ordering, empty groups, unspecified
  selection, admission limits, disabled-M5 transport and preset round-trip.
- This is storage/transport, **not audible integration**: profile bands are not
  copied to `M5SignalPathConfig`, Live or pinned Export. Explicit Manual/Auto,
  calibration, sections, production resource admission and status remain open.
- Local format and diff checks PASS; static JNI declaration type/order comparison
  PASS (67 arguments). This does not establish runtime JNI correctness.
  New native/Kotlin tests are NOT RUN locally:
  RESOURCE-GUARD-02 blocked compilation (two pre-existing compiler processes
  around 2.6 GiB RSS each, about 2.9 GiB available RAM and almost full swap).
  Those processes were not interrupted. Strict Release, sanitizers and Android/
  Kotlin checks are mandatory exact-successor-SHA CI obligations.

For authored-band candidate `cb2e6d491d8c925ef5ede63222a8b617ca9807a6`,
[run 50945668383](https://github.com/obuhow/MyAndroidDAW/actions/runs/50945668383)
reports all 5 jobs successful on that exact SHA: Release, ASan/UBSan, TSan,
format and Android debug APK/Kotlin. Artifact contents have not been inspected;
this is not device/HIL or independent acceptance evidence.

## Explicit-mode intent checkpoint

- `PresetVoiceProfiles.mode` explicitly stores `manual` or `auto` through the
  shared preset/project codec, Kotlin session projection and JNI wire v9.
  Missing mode defaults to Manual; null `active` never means Auto. Auto intent
  does not discard a separately authored Manual selection.
- Codec now permits unspecified selection with stored profiles, matching the
  existing nullable model and native representation. Unknown mode/selection is
  rejected. No statistics, calibration schema, clip lookup or inferred features
  are introduced. No factory asset is rewritten.
- Native validates the mode before mutation, stores intent atomically with
  bands and includes mode changes in settings revision/NoOp. The renderer is
  still unconnected: accepting Auto intent is NOT activating Auto, making it
  available, or claiming an effective calibrated profile.
- Added native tests cover preview isolation, invalid enum, revision/stale,
  idempotence and Manual reset while disabled. Kotlin tests cover portable and
  project round-trip, unspecified selection, legacy omission and invalid modes.
- Project-only sections remain a separate next checkpoint: do not put absolute
  timeline intervals in a portable preset. Existing internal section lookup is
  unchanged. Explicit policy UI, activation gating/status and calibration are
  still missing.
- Local format/diff and JNI declaration type/order checks PASS (68 arguments).
  New native/Kotlin tests NOT RUN locally under RESOURCE-GUARD-02: two existing
  compiler processes each used approximately 3 GiB, available RAM was about
  1.5 GiB and swap was full. No process was interrupted; no heavy build started.
  Exact-successor-SHA mandatory CI and independent gates remain open.

For explicit-mode candidate `19cdc396bd0ffdeb2d1b9ccdde4b683b5e113f24`,
[run 50951069783](https://github.com/obuhow/MyAndroidDAW/actions/runs/50951069783)
reports 5/5 successful jobs on that exact SHA: Release, ASan/UBSan, TSan,
format and Android debug APK/Kotlin. Artifact ZIP contents remain uninspected;
this is not device/HIL or independent acceptance evidence.

## Project-section transport checkpoint

- `ProjectSnapshot.voiceSections` and root `voiceProfileSections` JSON carry
  ordered, nonoverlapping half-open `[startSample,endSample)` project intervals
  with explicit Chest/Falsetto identity. Positions are exact nonnegative int64
  samples at the existing 48 kHz project rate. Legacy omission means no sections.
  Null/wrong types, empty/reversed intervals, overlap, unknown identities and
  excess count are rejected without replacing the prior saved project.
- Sections are independent of `M5StyleSettings` and portable presets. Snapshot
  publication, history/open and the configuration request carry them; applying
  or deleting a preset preserves the project intervals. Missing profile data
  does not make a section ID invalid or authorize profile substitution.
- JNI wire v10 appends bounded int64 triples into fixed native storage. Native
  validates before mutation, normalizes unused capacity, and includes section
  changes in transactional revision/NoOp. Maximum 128 sections is an internal
  admission bound, not a product limit or Auto-event memory budget.
- M5 panel/status compares only the settings projection, excluding project-only
  intervals, to avoid a false unapplied-preset indication. This is not a new
  effective-profile status or activation claim.
- Added Kotlin tests cover exact int64 round-trip, legacy omission, malformed
  JSON, admission boundaries, atomic failed save, preset separation and gated
  section-only Undo/Redo. Native tests cover preview, malformed requests,
  stale/revision/NoOp, unused-capacity normalization, replacement clear and cap.
- Local format/diff and static JNI type/order checks PASS (69 arguments).
  New native/Kotlin tests NOT RUN locally: available RAM was approximately
  0.5 GiB and swap full (RESOURCE-GUARD-02). No heavy build started and no
  unrelated compiler process was interrupted. Mandatory exact-successor-SHA CI
  remains required; prior green runs do not transfer to this SHA.
- This checkpoint stores authored sections only. It does not bind them to the
  internal projection or production renderer, expose a section editor, activate
  Auto, generate calibration, or implement prepared decision events/cold seeks.

For project-section candidate `7bbb1a044e2b90fc619cb41fcbf47557b33a5e1e`,
[run 50955573494](https://github.com/obuhow/MyAndroidDAW/actions/runs/50955573494)
completed successfully on the exact SHA. All five mandatory jobs are green;
artifact contents, extended witnesses and device/HIL remain unverified.

## Manual-unspecified policy checkpoint

- `RegisterEstimator::Mode::ManualUnspecified` is an explicit fourth internal
  state. It is distinct from Auto and from either selected Manual profile. The
  estimator clears classifier state and returns neutral for this mode, even when
  valid features and calibrated profile records are present; null selection can
  therefore never accidentally activate Auto or retain an earlier Auto label.
- `VoiceProfileProjection` accepts this state and uses base bands when no section
  applies. Existing ordered sections still take precedence: an available profile
  is applied only inside its half-open interval, an unavailable profile uses base
  bands, and the projection returns to base after the interval or on seek. No
  profile substitution, calibration inference, or new UI behavior is introduced.
- Added focused core-dsp tests cover classifier-state clearing, calibrated-profile
  isolation, section boundaries, missing section profiles and invalid-mode
  prepare rollback. This remains a stopped/prepared internal projection seam;
  authored JNI storage is still not wired into production preparation or render.
- Local formatting/diff checks PASS. Targeted Release `core_dsp_tests -j1` build
  completed successfully from the existing build tree; focused CTest passed
  **26/26** RegisterEstimator and VoiceProfileProjection cases (0.28 s),
  including the new unspecified/manual and section cases. This is local evidence
  for the current worktree, not successor-SHA CI or device/HIL evidence.

For Manual-unspecified candidate `5b5625757542f8fc726e123539f676988ddf5f28`,
[run 50965214922](https://github.com/obuhow/MyAndroidDAW/actions/runs/50965214922)
and its jobs API confirm all five mandatory jobs successful on that exact SHA:
Release, ASan/UBSan, TSan, format and Android debug APK. Artifact contents,
extended witnesses and device/HIL remain unverified.

## Authored conversion checkpoint

- Extracted the existing fixed native authored record into
  `app/src/main/cpp/M5AuthoredVoiceProfiles.h`; the `AudioEngine` type alias
  preserves the request/storage contract and JNI wire v10 unchanged.
- A non-RT `stageProjection` decoder admits the same bounded mode/selection,
  ordered project sections and portable vocal/Keys bands as the transaction.
  It reuses M4 `stageStylePreset` validation and maps stable identities, not
  list order. Transaction admission now calls this decoder before mutation;
  unused storage normalization and revision/NoOp behavior are unchanged.
- Success replaces the caller-owned candidate with a disabled 48 kHz config,
  explicit ManualUnspecified/Chest/Falsetto/Auto intent, profile presence and
  bands, sections and the caller-supplied settings revision. Failure leaves the
  destination unchanged. Replacement clears prior calibration and stale slots.
  Empty authored groups stay empty for existing inheritance behavior.
- Calibration is never synthesized: no clip metadata, frame counts, statistics
  or calibration source revision is inferred. Auto remains intent only, not an
  availability claim. The candidate has no M4 base bands and applies no intensity,
  bypass, alignment or ownership policy. These remain preparation-owner duties.
- The transaction discards the disabled admission candidate. It is not copied
  into `m5RequestedConfig_`, a worker capture, Live or Export. The accepted
  settings revision remains owned by the existing transaction; no new concurrent
  getter, callback publication, status API or renderer activation is introduced.
- Focused host tests exercise exact band decoding, identity/section mapping,
  int64 endpoints, explicit modes, clearing stale calibration/storage, disabled
  defaults, full band capacity, no missing-profile substitution and failed-admission rollback.
  Existing transaction tests remain the revision/atomicity regression boundary.
- Local format/diff checks PASS. Incremental strict Release `core_dsp_tests -j1`
  build completed successfully; final focused CTest passed **33/33** cases (0.29 s):
  authored transaction regressions, four conversion tests, and all
  RegisterEstimator/VoiceProfileProjection cases. This is local worktree
  evidence only; exact-successor CI, sanitizers and Android remain required.

For authored conversion candidate `bf9ed1c4cc0f2f24defa1356688577611e9b3d40`,
[run 50968775603](https://github.com/obuhow/MyAndroidDAW/actions/runs/50968775603)
and its jobs API confirm all five mandatory jobs successful on that exact SHA:
Release, ASan/UBSan, TSan, format and Android debug APK. Archive contents,
extended witnesses and device/HIL remain unverified.

## Context-owned capture checkpoint

- Added non-RT `AudioEngine::captureM5VoiceProfiles(expectedContext)`. Under the
  existing control mutex it copies committed authored data into a caller-owned
  context and disabled projection candidate. No borrowed pointers, shared owner,
  worker queue, Ready/Active binding or callback publication are introduced.
- Admission requires coherent resources, an open/non-shutdown lifecycle and exact
  project ID/key, session generation, source revision, settings revision and
  engine epoch (both stored context and live engine). Preview/rejected/NoOp
  transactions do not invalidate a matching context; accepted edits do.
- This capture uses the full authored settings revision. PCM preparation uses
  the separately reusable `m5PreparationSettingsRevision_`; attaching authored
  profiles to an existing PCM bundle by its revision would be incorrect. This
  checkpoint deliberately leaves those independent identities separate.
- A returned value is a snapshot, not a freshness token or activation authority.
  Later edits/replacement/close do not mutate it; any future consumer must
  revalidate before publication. At this checkpoint it contained no M4 base style;
  the successor below adds raw M4 inputs, not calibration, intensity/bypass
  processing policy or Auto availability. No production call site uses it.
- Host tests cover exact-context fields, preview/Invalid/NoOp isolation, accepted
  edit staleness, independent old/cleared captures, resource updates/incoherence,
  replacement, shutdown and close independently. Disabled rendering and absent
  Export remain explicit assertions, not production Live/Export evidence.
- Strict Release `core_dsp_tests -j1` build passed. Final focused CTest passed
  **37/37** cases (0.35 s), including the capture lifecycle cases and all
  RegisterEstimator/VoiceProfileProjection tests. The first 35/36 attempt
  exposed a test-only assumption that incoherent resource completion restores
  context; the test was corrected to the existing lifecycle contract. This is
  local worktree evidence only; exact-successor CI, sanitizers and Android
  remain required.

For context-owned capture candidate `fbe2fcf90c1aa03341f6fc8f8a7bfd0e9d906160`,
[run 50975431131](https://github.com/obuhow/MyAndroidDAW/actions/runs/50975431131)
and its jobs API confirm all five mandatory jobs successful on that exact SHA:
Release, ASan/UBSan, TSan, format and Android debug APK. Archive contents,
extended witnesses and device/HIL remain unverified.

## Coherent M4/voice capture checkpoint

- Extended the existing value-owned capture with `baseStyle`, copied from the
  committed `StyleSnapshotData` under the same control mutex as context and
  authored profiles. It preserves raw vocal/Keys bands, enable flags, reverb,
  intensity and bypass from one committed state, without a second getter/read.
- This supplies M4 inputs only: the disabled candidate's base bands stay empty.
  No intensity scaling, profile/base blending, duplicate EQ, send routing,
  factory recipe, calibration or activation policy is introduced. A future
  preparation owner must still resolve supported shared M4 topology and
  revalidate the captured context before publication.
- Expanded capture tests verify an atomic M4+voice transaction, preview/rejection
  isolation, disabled flags and retained old value after a later accepted edit.
  A separate host witness checks that voice-only edits advance authored context
  and invalidate old capture requests while preserving Ready PCM identity,
  generation and stores, plus the old pinned Export configuration identity.
  Profile processing remains disabled in both old/new Export configs; this is
  ownership/revision evidence, not a profile audio Live/Export witness.
- Strict incremental Release `core_dsp_tests -j1` build passed with
  `-Wall -Wextra -Wpedantic -Werror`; final focused CTest passed **39/39** cases
  (1.07 s). Format and `git diff --check` passed. The first 38/39 run exposed an
  invalid test fixture (`unmaskMode=0` at the wire boundary); changing that input
  to valid mode 2 preserves the assertion that disabled committed mode is 0.
  Exact-successor mandatory CI remains required; prior green does not transfer
  to this SHA. Local sanitizer/Android/device/HIL checks were not run.

For coherent M4/voice capture candidate `b26ec61b38ade083fa8812cd7cf20ded7fc8b96b`,
[run 50979013299](https://github.com/obuhow/MyAndroidDAW/actions/runs/50979013299)
and its jobs API confirm all five mandatory jobs successful on that exact SHA:
Release, ASan/UBSan, TSan, format and Android debug APK. Archive contents,
extended witnesses and device/HIL remain unverified.

## Calibration admission hardening checkpoint

- Hardened the existing non-RT `VoiceProfileCalibrator` entry points. Raw frames
  require T1's 48 kHz rate, nonnegative strictly increasing timestamps and a
  single revision, including ineligible frames. This establishes safe duration
  subtraction before eligibility/statistics processing. Zero revision remains
  supported for unversioned raw-frame callers; accepted revision is copied into
  `VoiceProfile::sourceRevision`, not inferred from any clip ID.
- Invalid timelines are rejected explicitly rather than treated as empty data.
  PCM admission checks the sample rate before narrowing to the extractor's
  integer configuration and rejects null PCM with a nonzero count before access.
- Eligibility thresholds, >=100 eligible frames, >=1 s endpoint span, feature
  transforms and median/MAD scale floors are unchanged. Tests cover unsupported,
  fractional and nonfinite sample rates, duplicate/reversed/negative timestamps,
  ineligible malformed frames, mixed revisions, valid/invalid timelines, retained
  provenance and timestamps near the signed limit (including an overflow pair).
- Before the fix, the focused three-test reproduction failed 3/3 in 0 ms:
  malformed order and mixed revisions were accepted and provenance was lost.
  Final strict Release `core_dsp_tests -j1` build passed with
  `-Wall -Wextra -Wpedantic -Werror`; focused CTest passed **52/52** (1.06 s),
  including the eligible signed-overflow pair added after the first green run.
  Format and `git diff --check` passed. Local sanitizer/Android/device/HIL checks
  were not run; exact-successor mandatory CI remains required.
- This is input correctness for an existing host calibration seam, not selected
  clip UI/capture, calibration persistence/portability policy or Auto activation.
  No worker, renderer, Live/Export, JNI or Compose consumer is newly connected.

For calibration admission candidate `38dfc9678f83acdbe104e6cf605006b53cc0bd66`,
[run 50986831466](https://github.com/obuhow/MyAndroidDAW/actions/runs/50986831466)
and its jobs API confirm all five mandatory jobs successful on that exact SHA:
Release, ASan/UBSan, TSan, format and Android debug APK. Archive contents,
extended witnesses and device/HIL remain unverified.

## Estimator Auto validity checkpoint

- Fixed `RegisterEstimator` raw-feature admission for Auto. Previously invalid
  F0/centroid/flatness/HNR left a zero-initialized feature vector and forwarded
  the original flags; that vector could match calibrated means and produce a
  valid classification. The raw and frame entry points now return neutral and
  clear pending/stable labels before classifying malformed Auto features.
- Revision tracking remains owned by the frame overload; the invalid observation
  does not reset the revision identity. Manual policy, score formulas, thresholds
  and dwell duration are unchanged. No production Auto activation, prepared
  event trace, cold-seek reconstruction or new consumer is introduced.
- Two regression tests failed before the fix (2/2 red, 0 ms): nonfinite/out-of-
  range raw values matched a zero-mean calibration; invalid centroid preserved
  dwell and switched at the old deadline. Fixtures cover raw and frame overloads
  and verify the restarted exact dwell deadline with unchanged revision.
- Final strict Release `core_dsp_tests -j1` build passed with
  `-Wall -Wextra -Wpedantic -Werror`; focused CTest passed **54/54** (1.08 s).
  Format and `git diff --check` passed. Mandatory exact-SHA
  [run 50992087843](https://github.com/obuhow/MyAndroidDAW/actions/runs/50992087843)
  passed 5/5 jobs on `7fb8bcc5200eec7389ca11d488728b546979460a`; ZIP contents
  were not downloaded/validated. Local sanitizers/Android/device/HIL are not
  claimed.

## Калибровка регистра по выбранному клипу — native checkpoint

- Кандидат `c43de02def7327747ce7ad48f6c4a783f51cfa2f`: Mandatory
  [51007409341](https://github.com/obuhow/MyAndroidDAW/actions/runs/51007409341)
  прошёл 5/5 задач на точном SHA. Артефакты не проверены. База интеграции
  `3fe6388` сверена с remote.
- Non-RT `AudioEngine::calibrateM5VoiceClip` связывает выбранный Vocal-клип по
  индексу дорожки и ID с точным контекстом проекта. Анализирует лишь текущий
  trim/length до фейдера; stereo сводится в mono. Spec 017 §3 и DESIGN §2E:
  пороги и формулы переиспользованы, ревизия помечает измеренные кадры.
  Тишина, отсутствие клипа и устаревший контекст возвращают отказ.
- Захват переиспользует учёт владения PCM подготовки, резервирует рабочую
  память в общем ledger и отпускает control mutex до анализа. Перед возвратом
  контекст сверяется снова. Измерение не публикует настройку; будущий
  транзакционный потребитель должен проверить актуальность перед публикацией.
- Регрессия до реализации: 1/1 red. Строгий incremental Release и целевой CTest:
  57/57 PASS (1,37 с). Свидетель различает 220/440 Гц на двух trims одного PCM;
  отдельный тест удаляет клип, пока анализ держит PCM, и подтверждает отказ и
  освобождение резерва. `clang-format` и `git diff --check` прошли.
- Результат содержит статистику регистра. VoiceAnalyzer/профильные полосы
  и применение в Live/Export остаются открыты.

## Измерение регистра — Studio/JNI checkpoint

- `StudioSession.measureM5VoiceRegister` принимает выбранный клип, регистр и
  зафиксированную при выборе версию конфигурации. JNI связывает запрос с
  проектом, поколением сессии, эпохой движка и ревизиями источника и настроек.
  Native анализирует ранее загруженный PCM, а не новый WAV по пути из UI.
- Анализ выполняется на `Dispatchers.IO` вне `engineLock`. JNI registry
  удерживает движок на время вызова; смена источника отклоняется в native,
  закрытие или смена версии отсеиваются и в Studio. Kotlin проверяет размер
  и допустимость восьми `Double` в последовательности Spec 017.
- Локально: strict C++20 syntax-check для `JniBridge.cpp` с host JNI/Oboe
  headers; сигнатура JVM сверена; 2/2 теста Kotlin-декодера и 2/2 целевых
  CTest выбранного клипа прошли. Android-сборка и запуск на устройстве этим
  не проверены. Точный SHA и новый Mandatory run — в `docs/tasks/M5-EXECUTION.md`
  на ветке `docs/m5-execution-record`.
- Измерение не меняет принятую конфигурацию. Следующий шаг: подключить выбор
  клипа в UI и сохранить привязанную к проекту калибровку через общую
  транзакцию с повторной проверкой версии и источника, затем проверять
  доступность Auto. Статистика не добавлена к переносимому пресету.

## Калибровка в Studio и хранение в проекте

- Панель M5 показывает выбранный Vocal-клип и отдельно измеряет грудной
  регистр и фальцет. Анализ идёт вне блокировки редактора. Перед записью
  Studio под общей блокировкой проекта сверяет выбранный клип, состояние
  транспорта и полную версию, переданную JNI. При отказе прежнее измерение
  сохраняется.
- Измерения входят в снимок проекта и Undo/Redo. `project.json` хранит
  версионированный `m5VoiceCalibration`: по одной записи на регистр, с
  дорожкой, клипом, путём и исходным диапазоном PCM. При сохранении и
  открытии запись без соответствующего Vocal-клипа или с изменённым
  trim/length отбрасывается. Старый проект открывается без измерений;
  недопустимая запись не портит вторую. Статистика отсутствует в пресете.
- Studio показывает статус измерения, Auto остаётся недоступен. Перед
  будущим допуском Auto нужна проверка фактического PCM после открытия
  (путь и trim не обнаруживают внешнюю замену файла по тому же пути), а
  также привязка измерения к актуальной ревизии в native transaction.
  Профильные полосы и production Live/Export этим checkpoint не включены.
- Точная идентичность кандидата и прогон Mandatory —
  `docs/tasks/M5-EXECUTION.md` на ветке `docs/m5-execution-record`.

## Проверка PCM сохранённого измерения

- Успешное измерение сохраняет отпечаток исходного interleaved PCM выбранного
  диапазона (до mono-микса), с частотой и числом каналов. Значение вычисляется
  вне control mutex над уже удерживаемым PCM и публикуется только после
  повторной проверки native project context. Отпечаток предназначен для
  обнаружения замены медиа, а не для аутентификации проекта.
- При открытии проекта и других транзакционных перезагрузках дорожек Studio
  сравнивает отпечаток с immutable PCM из тех же prepared clip handles,
  которые передаются в native timeline commit. При несовпадении запись
  исключается из опубликованного снимка. Старая запись без отпечатка
  читается, но для подтверждения требуется повторное измерение. Повреждение
  второго регистра не затрагивает первый.
- Host-регрессия различает замену interleaved PCM с тем же downmix и той же
  геометрией и принимает изменение только за границами trim. В JVM
  проверяется точное прохождение 64 бит через вход JNI-декодера и JSON.
  Запуск на устройстве не подтверждён.
## Допуск калибровки в native-транзакции

- Studio передаёт отдельно от полос пресета отпечаток, измеренные medians/MAD,
  число eligible frames и охват между первым и последним eligible frame.
  Прежние записи без этих двух полей читаются и требуют повторного измерения.
- Native проверяет статистику, роль Vocal, ID и диапазон клипа и отпечаток PCM.
  При открытии/Undo/Redo используется тот же prepared payload, который примет
  транзакция. Для нового измерения Studio требует допуск выбранного регистра,
  прежде чем публиковать запись в историю и сохранять её.
- Замена PCM, trim, удаление клипа или снятие роли Vocal отзывают допуск;
  перенос клипа по времени сохраняет его при неизменном диапазоне PCM.
  При пересборке дорожки Studio повторяет допуск по фактически загруженному PCM.
  Приём прошедших проверку регистров независим, изменения пресета сохраняют их.
- Допущенная статистика доступна в native capture вместе с текущей ревизией
  источника и существующей политикой Manual/Auto/sections.

## Подготовленная шкала решений Auto (core-dsp)

- `VoiceProfileDecisionTimeline` строится вне аудиопотока по причинным кадрам
  `ModulationTimeline` от начала проекта и авторской политике. Границы кадров
  и секций делят шкалу на полуоткрытые интервалы; если dwell завершается внутри интервала,
  решение меняется на точном сэмпле. На границе интервала решение требует
  действительного подтверждения новым кадром или секцией.
- Ревизия кадров должна совпадать с ожидаемой; замер другой ревизии
  источника недоступен для Auto. В Manual и секциях остаются авторские
  полосы, в том числе в паузах вокала.
- Строитель принимает бюджет событий в байтах. При превышении лимита шкала
  целиком отклоняется. Чтение по абсолютному сэмплу не выделяет память и
  восстанавливает решение после произвольного перехода без повторного dwell.
- Host-тест моделирует первый запрос после seek на сэмпл 9248 (2048 + 7200),
  на котором потоковая обработка уже выбрала Chest. Отдельный тест сравнивает
  решения с непрерывной посэмпловой обработкой на блоках 128 и 257. Mandatory
  [51093350594](https://github.com/obuhow/MyAndroidDAW/actions/runs/51093350594)
  прошёл 5/5 на `c88f0027d997abcebaac00c9fbe06561dc9cc4b3`.

## Подготовка шкалы из страничного modulation store

- Для запроса с неизменяемой `voicePolicy` worker читает причинные кадры через
  `PagedModulationProvider`; в RAM остаются его фиксированный кэш страниц
  и итоговые события. Недоступный кадр, несовпадение абсолютной позиции или
  ревизии и отмена отклоняют всю шкалу. Невокальный кадр обрабатывается как
  валидное наблюдение без признаков регистра.
- До работы размер событий резервируется в `residentTimeline` и aggregate:
  максимум одна граница наблюдения и одна смена по dwell на интервал между
  границами кадров и секций. Worker выделяет массив фактического размера.
  Шкала принадлежит ресурсу Modulation и сверяется с полным `M5RenderIdentity`
  при приёме в bundle; готовый modulation stream не публикуется без запрошенной шкалы.
- Строгий Release (`-Wall -Wextra -Wpedantic -Werror`): 136/136 целевых
  CTest (6,27 с). Тесты подтверждают Auto dwell на абсолютной позиции при
  ненулевом начале диапазона, отказ при неверной позиции кадра, отмене и
  дефиците бюджета в один байт. Хостовый тест также читает секцию после
  снятия активного bundle через удерживаемый ресурс: ledger освобождает
  память только после освобождения последней ссылки.
- Mandatory [51102058138](https://github.com/obuhow/MyAndroidDAW/actions/runs/51102058138)
  прошёл 5/5 на `5a361d4cb02272910c4e88fbc6c369700e4a102f`.

## Авторская политика в запросе AudioEngine

- При захвате PCM под control mutex `AudioEngine` передаёт worker неизменяемую
  копию профилей, режима, секций и допущенной калибровки. Политика получает
  `settingsRevision` своего render identity; калибровка доступна только пока
  её binding указывает на текущий Vocal PCM с тем же trim/length.
- Принятое изменение профилей или калибровки отзывает текущий и отложенный
  запросы. Следующая подготовка получает новый identity; пригодные PCM и
  feature stores переиспользуются по существующим зависимостям. Изменения
  одних только downstream style controls не требуют пересоздавать шкалу.
- `enabled` у копии для worker разрешает построение шкалы. Production Auto
  выключен. Подготовленная immutable шкала теперь принадлежит modulation
  resource bundle; Live и pinned Export получают один и тот же borrowed pointer
  при явной authored Manual policy. Pure Auto остаётся worker-only.
- Регрессия до правки: после смены профиля прежний bundle оставался Ready
  и доступным новым Export-запросам. Строгий Release после правки: 272/272
  целевых CTest (17,68 с). Проверены новое поколение bundle с повторным
  использованием четырёх хранилищ, допуск калибровки в worker и отсутствие
  старого замера после замены PCM.
- Новый shared-consumer checkpoint: core-dsp Release target собран с текущим
  кодом; пересборка полного `core_dsp_tests` дважды завершилась лимитом времени
  при компиляции тестовых TU, поэтому нового локального CTest результата нет.
  `clang-format` и `git diff --check` прошли. Exact-SHA Mandatory обязателен;
  до его завершения consumer и graph witnesses считаются неприёмочными.

### Shared-consumer exact-SHA CI follow-up

- Candidate `94d537f40694c465714dc586fb38fa18334f424a`, tree
  `5ce3e684d1c8f13cc3caa7a9e23ff57afac7d108`; Mandatory run
  [51122038681](https://github.com/obuhow/MyAndroidDAW/actions/runs/51122038681)
  is terminal `failure` on this exact SHA. Android debug APK and clang-format
  passed. Release, ASan/UBSan and TSan each built successfully and failed in
  their CTest step (exit code 8); no native evidence artifact was produced by
  Release. ASan uploaded `core-dsp-asan-ubsan-evidence` (artifact 17575164053),
  but unauthenticated GitHub API/browser downloads returned 403/401 and job logs
  were unavailable, so the failed test names and diagnostics are unknown.
- Local existing Release build ran the full CTest suite: **860/860 passed**
  (69.34 s). `AudioEngineM5ProductionParity.*` passed **25/25 in each of three
  consecutive runs**; the specifically identified
  `VoicePolicyReplacesBundleAndReusesUnchangedBackings` also passed 20/20
  repetitions. This does not replace exact-SHA sanitizer CI evidence.
- No source change is justified by the available failure data. Worktree remains
  clean at the candidate SHA. Shared-consumer validation is unresolved; obtain
  native job logs or rerun on an authenticated runner, identify each failing
  CTest case, then change only a reproduced defect. Do not claim Mandatory pass
  or acceptance from local Release results.

### Shared-consumer exact-SHA CI follow-up — candidate `bc7ebe2`

- Candidate `bc7ebe260c1def7e1fc9e6f14e97be7cf83b1972`, tree
  `72804a7a7a100533ba152ef057a4b4071246cdf0`; Mandatory run
  [51126181897](https://github.com/obuhow/MyAndroidDAW/actions/runs/51126181897)
  reached terminal `failure` (15m22s) on the exact SHA. `clang-format` and
  Android debug APK succeeded. Release, ASan/UBSan and TSan each built
  successfully, then failed in their Test/CTest step with exit code 8. The
  stopped-boundary sanitizer repetition steps were skipped after the ASan/UBSan
  test failure.
- The run page exposes only generic failed-step annotations, not failing CTest
  names or diagnostics. Public REST calls are currently rate-limited (HTTP 403,
  remaining 0); unauthenticated job pages require sign-in to view logs. The
  ASan/UBSan evidence artifact exists (103 KB, SHA-256
  `8daab307e0a52b6abf6f661bb9bb39473eadbf254f048ec96e32c72b94a4b6a6`), but
  its contents are not accessible in this session. The exact failure remains
  undiagnosed, so no source correction is justified.
- Existing local Release evidence remains **860/860 PASS**, production-parity
  **25/25 in three repetitions**, and the previously problematic reuse case
  **20/20**. These results do not override the three exact-SHA CI failures.
- Mandatory is not green. Production stopped-seek and authored Live/pinned
  Export witnesses are not advanced by this failed run. Auto remains disabled;
  obtain authenticated native diagnostics or reproduce the failing tests before
  changing code. Full Extended, T8.1e/P08, independent review and T9/HIL remain
  open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `d12d155`

- Candidate `d12d15520a180eb4c1c9b1a75238438c5c476aa9`, tree
  `b0e1ef5f8556c274de660231ade56b4576de3a92`; Mandatory run
  [51130196071](https://github.com/obuhow/MyAndroidDAW/actions/runs/51130196071)
  completed with `failure` on this exact SHA. `clang-format` and Android debug
  APK passed. Release, ASan/UBSan and TSan builds passed; each failed in the
  Test step with exit code 8. ASan/UBSan evidence was uploaded (103 KB, SHA-256
  `22fadad76f63e4626c2e6f21dd322190c010721da8884df9779861a4f3178267`); its
  stopped-boundary repetition steps were skipped after Test failed.
- The unauthenticated run page exposes only generic Test-step annotations; job
  logs require sign-in and REST remains rate-limited. Exact failing test names
  and diagnostics are unavailable. This documentation-only candidate contains
  no source change, so the repeated native failure provides no basis for a code
  correction. Mandatory remains failed, and no product gate advanced. Auto
  remains disabled; Full Extended, production stopped-seek, authored Live and
  pinned Export witnesses, T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `2c6ee13`

- Candidate `2c6ee1330b6319c1368dfbf12cdc4381f07234a2`, tree
  `57ece5bd32d98d231d97b4d282bf9318ce2994ad`; Mandatory run
  [51133464317](https://github.com/obuhow/MyAndroidDAW/actions/runs/51133464317)
  completed with `failure` on the exact SHA (15m29s). `clang-format` and
  Android debug APK/Kotlin tests passed. Release, ASan/UBSan and TSan builds
  passed; each failed in Test with exit code 8. ASan/UBSan uploaded evidence
  (103 KB, SHA-256
  `dc983d623588d3b2e98654a0d7e9b012dffb412515e070e4b83431c131b5c9de`);
  stopped-boundary repeat steps were skipped after Test failed.
- Public annotations remain generic; logs require authentication, so the failed
  test names and diagnostics are still unavailable. This SHA changed only this
  handoff, not source. Do not guess a fix from the repeated generic failures.
  Mandatory remains failed and no product gate advanced. Auto remains disabled;
  authenticated diagnostics/reproduction, Full Extended, production stopped
  seek, authored Live/pinned Export, T8.1e/P08, independent review and T9/HIL
  remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `1722835`

- Candidate `172283505d43f0c9dc60022637f89d01faf231e9`, tree
  `6efc64e0aa65db0ee1da0f8e798056a0db2a26ae`; Mandatory run
  [51137383397](https://github.com/obuhow/MyAndroidDAW/actions/runs/51137383397)
  completed `failure` on the exact SHA (12m56s). `clang-format` and Android
  debug APK/Kotlin tests passed. Release, ASan/UBSan and TSan builds passed,
  then all three failed in Test with exit code 8. ASan/UBSan evidence was
  uploaded (103 KB, SHA-256
  `2f36f20c22c9c15de6d769569c918773b97d6fc8f4d42794b3c88d18d88ab148`);
  stopped-boundary repetition steps were skipped.
- Public annotations still contain only generic exit-code failures, while job
  logs require authentication. The candidate contains no source changes; no
  speculative fix is warranted. Mandatory remains failed; Auto is disabled and
  Full Extended, production stopped-seek, authored Live/pinned Export,
  T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `cf79d21`

- Candidate `cf79d21a5b7c84b0e8628e3fcfb86d61472b2155`, tree
  `da9a1141ec79f8e037663ef7035d031de7206062`; Mandatory run
  [51140781595](https://github.com/obuhow/MyAndroidDAW/actions/runs/51140781595)
  completed `failure` on the exact SHA (12m29s). `clang-format` and Android
  debug APK/Kotlin tests passed. Release, ASan/UBSan and TSan builds passed,
  then all three failed in Test with exit code 8. ASan/UBSan evidence was
  uploaded (102 KB, SHA-256
  `474923104a016225aea4e8901d511334cd88a05c80add08e494ee7b038ecde5b`);
  stopped-boundary repetition steps were skipped.
- Public annotations still expose only generic exit-code failures and job logs
  require authentication, so failing test names and diagnostics remain
  unavailable. This candidate contains no source changes; no speculative fix
  is warranted. Mandatory remains failed; Auto is disabled and Full Extended,
  production stopped-seek, authored Live/pinned Export, T8.1e/P08, independent
  review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `41e0c66`

- Candidate `41e0c66b2d47fd6f66e4b029de0fd3570270e7ce`, tree
  `50d2c6fbee83e41444e37d90b0b7b41476a5c69e`; Mandatory run
  [51145165977](https://github.com/obuhow/MyAndroidDAW/actions/runs/51145165977)
  completed `failure` on the exact SHA (9m23s). `clang-format` and Android
  debug APK/Kotlin tests passed. Release built successfully, then its Test
  failed with exit code 8. TSan built successfully, then its Test failed with
  exit code 8. ASan/UBSan was cancelled during Build; its Test, evidence and
  stopped-boundary repetition steps were skipped. The run produced only the
  APK and Kotlin artifacts (no ASan/UBSan evidence).
- Public annotations remain generic (`exit code 8` and ASan/UBSan operation
  cancelled), while job logs require authentication. The candidate contains no
  source changes, so no speculative fix is warranted. Mandatory remains
  failed; Auto is disabled and Full Extended, production stopped-seek,
  authored Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain
  open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `0055331`

- Candidate `0055331559ce64b8ae3887ff0f2bc6170f0155ff`, tree
  `61c6cb0b3be8c5258efd7566ebdfe7ca68053759`; Mandatory run
  [51147775624](https://github.com/obuhow/MyAndroidDAW/actions/runs/51147775624)
  completed `failure` on the exact SHA (16m00s). The Actions API confirmed all
  five jobs terminal: `clang-format` and Android debug APK/Kotlin tests passed;
  Release and TSan built, then Test failed with exit code 8. ASan/UBSan built,
  then Test failed with exit code 8; its evidence upload passed and stopped-
  boundary repetition was skipped. The evidence artifact is 105,238 bytes,
  digest `sha256:44f7412728dc664de60cea56e992618da3d061bb30601dd67183a590231e42d2`.
- Public check annotations expose only the generic exit code; the Actions logs
  API returned 403, so failing test names and diagnostics remain unavailable.
  This documentation-only candidate contains no source change, so no source
  fix is justified. Mandatory remains failed; Auto is disabled and Full
  Extended, production stopped-seek, authored Live/pinned Export, T8.1e/P08,
  independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `5760cb2`

- Candidate `5760cb27453e012703723fd9fa6e99633650aafe`, tree
  `b3533b9aa9737935024a3d92d094c8fab8f6c266`; Mandatory run
  [51154094938](https://github.com/obuhow/MyAndroidDAW/actions/runs/51154094938)
  completed `failure` on the exact SHA (15m33s). All five jobs are terminal:
  `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan
  built, then Test failed with exit code 8. ASan/UBSan built, then Test failed
  with exit code 8; its evidence upload passed and stopped-boundary repetition
  was skipped. The evidence artifact is 105,289 bytes, digest
  `sha256:1d263760b66c35cccd22c68553646b3e74d6396395e74777218c3e9f4272fe7e`.
- Public check annotations expose only generic exit-code failures; the Actions
  logs API returned 403, so failing test names and diagnostics remain
  unavailable. This documentation-only candidate contains no source changes,
  so no source fix is justified. Mandatory remains failed; Auto is disabled
  and Full Extended, production stopped-seek, authored Live/pinned Export,
  T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `a5239a6`

- Candidate `a5239a674a402c36bce74b75f0b8efc267e6fb73`, tree
  `2f2cb793e120687c290393fb0d4412f33a19138a`; Mandatory run
  [51158727553](https://github.com/obuhow/MyAndroidDAW/actions/runs/51158727553)
  completed `failure` on the exact SHA. All five jobs are terminal: `clang-format`
  and Android debug APK/Kotlin tests passed; Release and TSan built, then Test
  failed with exit code 8. ASan/UBSan failed after 45m59s while still in Build;
  its public annotation says the hosted runner lost communication with the
  server. Test, sanitizer evidence and stopped-boundary repetition were skipped.
  The only artifacts are `app-debug-apk` (12,015,237 bytes, digest
  `sha256:0f83fb7e004e118592a3993b6e422b6415fb03cf6735fb5cecbf95f6fa07acc1`)
  and `kotlin-junit-xml` (20,803 bytes, digest
  `sha256:45043cb754c3dc1b74a37cbb7cbdf613c6623d338a83e0fd3afbb59b1518f407`);
  no ASan/UBSan evidence artifact was produced.
- Public annotations expose only the generic Release/TSan exit code and the
  ASan/UBSan hosted-runner communication loss; the Actions logs API remains
  unavailable without authentication, so failing CTest names and diagnostics
  are not known. This documentation-only candidate contains no source changes,
  so no source fix is justified. Mandatory remains failed; Auto is disabled and
  Full Extended, production stopped-seek, authored Live/pinned Export,
  T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `c49a88a`

- Candidate `c49a88a7191a98e332310d07359e5314a8e253ae`, tree
  `8908f3e271c4b138fcef7b59fc012103092e17ce`; Mandatory run
  [51168931644](https://github.com/obuhow/MyAndroidDAW/actions/runs/51168931644)
  completed `failure` on the exact SHA. All five jobs are terminal:
  `clang-format` and Android debug APK/Kotlin tests passed; Release built then
  Test failed with exit code 8; TSan built then Test failed after 13m23s; ASan/
  UBSan failed during Configure with exit code 1. ASan Build and Test, sanitizer
  evidence, and stopped-boundary repetition were skipped; the upload step found
  none of `build/tested-sha.txt`, `build/asan-ubsan-ctest.log`, or CTest's last
  test logs. The only artifacts are `app-debug-apk` (12,015,232 bytes, digest
  `sha256:a0f7a14ae19605ab1cdccae1dba3c0fa59197f7659723783c2d41c2703cf49e0`)
  and `kotlin-junit-xml` (20,709 bytes, digest
  `sha256:ee1d9206e9ae89080b8fa4e0f230ccfb3031e03be5a108d64fbb4afab2050f4a`).
- Public annotations show only Release exit code 8, ASan/UBSan exit code 1 and
  the missing evidence paths. TSan has no public failure annotation. The Actions
  logs endpoint returned 403 and the UI requires sign-in to view logs, leaving
  failing CTest names and the TSan diagnostic unavailable. This documentation-
  only candidate contains no source changes, so no source fix is justified.
  Mandatory remains failed; Auto is disabled and Full Extended, production
  stopped-seek, authored Live/pinned Export, T8.1e/P08, independent review and
  T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `c93e45d`

- Candidate `c93e45d70983d045a3a1dfced68da8fc42b39ac5`, tree
  `3a8385c3c72210895f8ff957b4ce0a374e40c741`; Mandatory run
  [51172511002](https://github.com/obuhow/MyAndroidDAW/actions/runs/51172511002)
  completed `failure`. GitHub Actions UI identifies the run as #379 on commit
  `c93e45d`, matching this local exact HEAD; the unauthenticated Actions API
  returned 403, so its full `head_sha` could not be independently fetched.
  `clang-format` and Android debug APK/Kotlin tests passed. Release, TSan and
  ASan/UBSan built then Test failed with exit code 8; their evidence follow-up
  steps did not provide passing verification. Artifacts shown by the UI are
  `app-debug-apk` (digest
  `sha256:2f24bc8c8e33e1504f453db8c133f00ccc58b6d87bf703281757b41293699534`),
  `core-dsp-asan-ubsan-evidence` (102 KB, digest
  `sha256:663e8b6a9abf26ed03b671ff3862b3f9450a516c86f24fabd63d06fb19cdce16`)
  and `kotlin-junit-xml` (digest
  `sha256:aabfb77e9a979a313da8ea000d86c39da80cfada5c2c92794cf602e86f982124`).
- The UI exposes only generic exit code 8 annotations; job logs require sign-in
  and the Actions API returned 403, so failing CTest names are unavailable.
  This is a documentation-only checkpoint with no source change, and no source
  fix is justified from generic failures. Mandatory remains failed; Auto is
  disabled and Full Extended, production stopped-seek, authored Live/pinned
  Export, T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `833acb1`

- Candidate `833acb18625d519b5e7f774bc2517bd556080c58`, tree
  `c8653de2c2d0bf80d4c9217abbb4a92e251cfe84`; Mandatory run
  [51175328905](https://github.com/obuhow/MyAndroidDAW/actions/runs/51175328905)
  completed `failure` on the exact SHA, confirmed by the Actions API `head_sha`.
  All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests
  passed; Release, TSan and ASan/UBSan built, then Test failed with exit code 8.
  The ASan/UBSan evidence artifact was uploaded (104,969 bytes, API digest
  `sha256:df405d6d5c0bbfb538a8cd367def2bf778002b2756091796358a3be9a20bc0df`);
  stopped-boundary repetition was skipped. Other artifacts are `app-debug-apk`
  (12,015,236 bytes, digest
  `sha256:3b57f12ae8ff693b7a66d4d6a610c2650e28b76e43a7afc1bd50f1b2e513bc6d`)
  and `kotlin-junit-xml` (20,728 bytes, digest
  `sha256:b9274d1685924610185b52149558e3af568abf7b5402ee4eb7090f46faa6fef2`).
- Public annotations expose only generic exit code 8 for Release, TSan and
  ASan/UBSan. The Actions logs endpoint returned 403 and artifact download
  returned 401, so failing CTest names and diagnostics remain unavailable. This
  docs-only candidate contains no source changes; no source fix is justified
  from generic failures. Mandatory remains failed; Auto is disabled and Full
  Extended, production stopped-seek, authored Live/pinned Export, T8.1e/P08,
  independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `81648e2`

- Candidate `81648e2559c7d1794fd3b73b6c1ded7a83e2afaa`, tree
  `e21ddb6dfffcf4ae77865b03d168dacdc3abfe59`; Mandatory run
  [51179600709](https://github.com/obuhow/MyAndroidDAW/actions/runs/51179600709)
  completed `failure` on the exact SHA, confirmed by the Actions API
  `head_sha`. All five jobs are terminal: `clang-format` and Android debug
  APK/Kotlin tests passed; Release and TSan built, then Test failed with exit
  code 8; ASan/UBSan built, then Test failed with exit code 8. ASan/UBSan
  evidence was uploaded (105,068 bytes, API digest
  `sha256:f667322853b0c9f64cab4673cc06474415d5bc08fdab0f1711ce23aec11c96af`);
  stopped-boundary repetition was skipped. Other artifacts are `app-debug-apk`
  (12,015,244 bytes, digest
  `sha256:a44640855b6309a69bb0c2fd40fa08c5e883d583d27db47113e5bb03f69a95a4`)
  and `kotlin-junit-xml` (20,718 bytes, digest
  `sha256:103d6eec402a9a2623c4634071fe81d41e32f97cceccfafd72088e51a21088c1`).
- Public annotations expose only generic exit code 8 for Release, TSan and
  ASan/UBSan. The Actions logs endpoint returned 403, so failing CTest names
  and diagnostics remain unavailable. This docs-only candidate contains no
  source changes; no source fix is justified from generic failures. Mandatory
  remains failed; Auto is disabled and Full Extended, production stopped-seek,
  authored Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain
  open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `b02d319`

- Candidate `b02d319a30ec5718566d8e2c4b354eace1b4c2af`, tree
  `9462c801e63a09a67161e3328af1bc604bdcda81`; Mandatory run
  [51182715910](https://github.com/obuhow/MyAndroidDAW/actions/runs/51182715910)
  completed `failure` on the exact SHA, confirmed by the Actions API
  `head_sha`. All five jobs are terminal: `clang-format` and Android debug
  APK/Kotlin tests passed; Release and TSan built, then Test failed with exit
  code 8; ASan/UBSan built, then Test failed with exit code 8. The ASan/UBSan
  evidence upload step succeeded, but artifact metadata was unavailable because
  the Actions artifacts endpoint returned 403; stopped-boundary repetition was
  skipped.
- Job annotations and logs could not be retrieved because the relevant
  endpoints returned 403, so failing CTest names, diagnostics and artifact
  digests remain unavailable. This docs-only candidate contains no source
  changes; no source fix is justified from generic failures. Mandatory remains
  failed; Auto is disabled and Full Extended, production stopped-seek, authored
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `a64aab8`

- Candidate `a64aab8e093001957c34f18f2f2fa414cb9498cd`, tree
  `b75b6ef60781909d0013cdee6eae04bf4c0c7601`; Mandatory run
  [51185622316](https://github.com/obuhow/MyAndroidDAW/actions/runs/51185622316)
  is terminal `failure` in the Actions UI. The run page identifies pushed
  commit `a64aab8` on `feat/m5-t81d-voice-register`, matching local HEAD. The
  unauthenticated Actions API returned 403 rate limit for run, jobs and
  artifacts endpoints, so a full `head_sha` confirmation was unavailable.
  All five UI jobs are terminal: `clang-format` and Android debug APK/Kotlin
  tests passed; Release, TSan and ASan/UBSan built, then Test failed with exit
  code 8. Artifacts shown by UI: APK (11.5 MB, digest
  `sha256:495934a11865dc5f99b08d9e133125875a4e221f76e11047d7376ec7a22c8b4f`),
  ASan/UBSan evidence (103 KB, digest
  `sha256:e2e686aaa6368bfeab197c4b72e782b949b45dc85d769a2983f6f4e61cd1a4c3`),
  and Kotlin XML (20.2 KB, digest
  `sha256:5ab424fb0501df2d3b0c90731c7ce59f0522ffc2814b4ab8c776e031d19f1240`).
- UI annotations expose generic exit code 8 but no failing CTest names; job
  logs require sign-in, and artifact metadata could not be independently
  retrieved through the rate-limited API. No source changes were in this
  candidate, so no source fix is justified. Mandatory remains failed; Auto is
  disabled and Full Extended, production stopped-seek, authored Live/pinned
  Export, T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `aa1b6e4`

- Candidate `aa1b6e442da629d4ce747120e5aebb8e3115ac49`, tree
  `8411366b56f88db10f3b1415116c73ce91476488`; Mandatory run
  [51189149289](https://github.com/obuhow/MyAndroidDAW/actions/runs/51189149289)
  completed `failure` on the exact SHA, confirmed by the Actions API
  `head_sha`. All five jobs are terminal: `clang-format` and Android debug
  APK/Kotlin tests passed; Release and TSan built, then Test failed with exit
  code 8; ASan/UBSan failed during Build with exit code 143, so its Test and
  evidence upload were skipped. The two uploaded artifacts are `app-debug-apk`
  (12,015,234 bytes, digest
  `sha256:174fae3c9aa0e359106a72469b1bc2800c060e551d8abf89d0ee59d3009a425c`)
  and `kotlin-junit-xml` (20,747 bytes, digest
  `sha256:82bc9eb8451b4d83ebc771567c31165cd796fc31d9baa75e2cdfe0db9f14ee6f`).
- Failed-job annotations expose only generic exit codes; the Actions logs
  endpoint returned 403, leaving failing CTest names and the cause of ASan/
  UBSan Build termination unavailable. This docs-only candidate contains no
  source changes, and no source fix is justified without diagnostics. Mandatory
  remains failed; Auto is disabled and Full Extended, production stopped-seek,
  authored Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain
  open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `f40a634`

- Candidate `f40a634c4b1bdcad6bba6350daa1ae80a05f8fe7`, tree
  `ea49230dae6a566fe49867d512cbe2c075856549`; Mandatory run
  [51191772898](https://github.com/obuhow/MyAndroidDAW/actions/runs/51191772898)
  completed `failure` on the exact SHA, confirmed by the Actions API
  `head_sha`. All five jobs are terminal: `clang-format` and Android debug
  APK/Kotlin tests passed; Release, TSan and ASan/UBSan built, then Test failed
  with exit code 8. ASan/UBSan evidence was uploaded (105,369 bytes, API digest
  `sha256:6abe0bcbcd577ef924f800cebb2a35bad98bda5882ee1ab272fbc30d67dfdf4e`).
  Other artifacts are `app-debug-apk` (12,015,232 bytes, digest
  `sha256:14c801ffaf64808c651dde5bbcc6fefe1eab9969916c66bc5ed2bb99ceffed7c`)
  and `kotlin-junit-xml` (20,749 bytes, digest
  `sha256:7e227d849efa2d2b25dc1e1a15c1f42e720921e6b5ca09c893c8201a8fe3e896`).
- Failed-job annotations expose only generic exit code 8; the Actions logs
  endpoint returned 403, leaving failing CTest names unavailable. This
  docs-only candidate contains no source changes; no source fix is justified
  without diagnostics. Mandatory remains failed; Auto is disabled and Full
  Extended, production stopped-seek, authored Live/pinned Export, T8.1e/P08,
  independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `6c144a9`

- Candidate `6c144a930468a69ada5a8fc93f400e217d22e7d5`, tree
  `b7aa4740b6ed185039f84561cfec8c072e256da5`; Mandatory run
  [51194967780](https://github.com/obuhow/MyAndroidDAW/actions/runs/51194967780).
  The Actions API confirmed this full `head_sha` while the run was queued and
  in progress; terminal API requests then hit the unauthenticated rate limit
  (403). The Actions UI shows terminal `failure` for the pushed `6c144a9` on
  `feat/m5-t81d-voice-register`. All five jobs are terminal: `clang-format`
  and Android debug APK/Kotlin tests passed; Release and TSan failed during
  Test with exit code 8; ASan/UBSan was canceled (“The operation was
  canceled”). Only APK (11.5 MB, digest
  `sha256:189ca71abde6f76a4564ffad1078ad81fe75e2cea5d803b6a4c10deda0f01603`)
  and Kotlin XML (20.2 KB, digest
  `sha256:61eb2da56086ee01b70592026b84c4be5de2948161108d61b5faa724620f3008`)
  artifacts are shown; no sanitizer evidence artifact is available.
- Release/TSan annotations provide only exit code 8; ASan/UBSan annotation
  reports cancellation. Logs and terminal Actions API responses were
  unavailable, leaving failing CTest names and the cancellation cause
  unknown. This docs-only candidate contains no source changes; no source fix
  is justified without diagnostics. Mandatory remains failed; Auto is disabled
  and Full Extended, production stopped-seek, authored Live/pinned Export,
  T8.1e/P08, independent review and T9/HIL remain open.

### Documentation checkpoint exact-SHA CI follow-up — candidate `0af6e8b`

- Candidate `0af6e8b856a413eea0d7cba37d8768d3344922ca`, tree
  `8165bbd96f8278e7c45dd7befc1aa76d2dee05c1`; Mandatory run
  [51196866278](https://github.com/obuhow/MyAndroidDAW/actions/runs/51196866278).
  The Actions API confirmed this full `head_sha` while the run was queued and
  in progress; terminal run/jobs/artifacts requests returned 403 rate limit.
  The Actions UI shows terminal `failure` for pushed `0af6e8b` on
  `feat/m5-t81d-voice-register`. All five jobs are terminal: `clang-format`
  and Android debug APK/Kotlin tests passed; Release, TSan and ASan/UBSan failed
  during Test with exit code 8. ASan/UBSan evidence was uploaded (about 102 KB,
  UI digest `sha256:33b4cb76eae74fa93879f917d4066f67835fa18ba05562132a33ee21d23b12c0`).
  Other UI artifacts are `app-debug-apk` (about 11.5 MB, digest
  `sha256:9eb8e71646e936899c1d6b2c13faa3eca883e5c55d08d46ffc43b4a9d80507b0`)
  and `kotlin-junit-xml` (about 20.2 KB, digest
  `sha256:6506c70f93f6009e61056af43d751256c29abc61c9bbfce76c3cd9609227fa33`).
- UI annotations expose only generic exit code 8; logs and terminal API
  responses were unavailable, leaving failing CTest names unknown. This
  docs-only candidate contains no source changes; no source fix is justified
  without diagnostics. Mandatory remains failed; Auto is disabled and Full
  Extended, production stopped-seek, authored Live/pinned Export, T8.1e/P08,
  independent review and T9/HIL remain open.

### CI failure diagnosis and fixture correction

- User-provided logs for run [51196866278](https://github.com/obuhow/MyAndroidDAW/actions/runs/51196866278)
  and `core-dsp-asan-ubsan-evidence` identify the tested SHA as
  `0af6e8b856a413eea0d7cba37d8768d3344922ca`, matching that run's API-confirmed
  `head_sha`. Release, TSan and ASan/UBSan each failed only CTest #103,
  `OfflineMixdownTest.VoiceProfileExportRequiresMatchingPreparedDecisionTimeline`;
  each had 861/862 tests pass.
- Both assertions in that fixture were being masked by the earlier valid-window
  check: its snapshot ended at sample 100, but the fixture WAV and export request
  span 400 frames. `OfflineMixdown.cpp` correctly returned `Invalid M5 export
  snapshot` before testing missing/mismatched voice decisions. Corrected only the
  test snapshot/identity end sample to 400; production behavior is unchanged.
- Focused local Release build of `core_dsp_tests` completed and the named CTest
  passed 1/1. `clang-format --dry-run --Werror` and `git diff --check` passed.
- Source candidate `6bc2b0a943b2e3ed9d2e2436c82613be9d8e33d8`, tree
  `f8400aa09f4766cee9dd3e5c9e3f9e107ca8ea31`; Mandatory run
  [51204214342](https://github.com/obuhow/MyAndroidDAW/actions/runs/51204214342)
  completed `success` on the exact full `head_sha`, confirmed by Actions API.
  All five jobs are terminal-success: Release, ASan/UBSan, TSan, `clang-format`
  and Android debug APK/Kotlin tests. This confirms the repaired CTest failure
  on this SHA. Full Extended remains unverified on this SHA; production
  stopped-seek, common sample-indexed Live/pinned Export, T8.1e/P08, independent
  review and T9/HIL remain open. Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `badb7a6`

- Documentation candidate `badb7a6885fdb7dfb6de4966da2ac9bda9268f19`, tree
  `65f399d97c0a43e1d2f43a0a84088a23994ccb3d`; Mandatory run
  [51206802479](https://github.com/obuhow/MyAndroidDAW/actions/runs/51206802479)
  completed `success` on the exact full `head_sha`, confirmed by Actions API.
  All five jobs are terminal-success: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests.
- This docs-only checkpoint changes no production behavior. Full Extended exact-
  SHA, production stopped-seek, common sample-indexed Live/pinned Export,
  T8.1e/P08, independent review and T9/HIL remain open; Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `e513112`

- Documentation candidate `e5131127e1c4f162bc980b9c9d7398fdc30c850b`, tree
  `796d793ec493f3a7bb08cd6e250caa4783d1f284`; Mandatory run
  [51208951635](https://github.com/obuhow/MyAndroidDAW/actions/runs/51208951635)
  was confirmed by Actions API with the exact full `head_sha`. The run's
  successful rerun (attempt 2) is terminal `success` in the Actions UI, with
  all five jobs green: Release, ASan/UBSan, TSan, `clang-format` and Android
  debug APK/Kotlin tests. ASan/UBSan Test, evidence upload and stopped-boundary
  repetition all passed; artifacts are `core-dsp-asan-ubsan-evidence`
  (`sha256:5dc6759052bad88a476872aa13a4f523bf535faea826fbc6cb4fda457159128a`)
  and `core-dsp-asan-ubsan-stopped-boundary`
  (`sha256:43374eca0bea211f4110ce350de15e1bccd8cece6c152005c3ab286d1fe67931`).
  The final REST status query was temporarily rate-limited after terminal UI
  confirmation; no source behavior changed.
 - Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `b14aa25`

- Documentation candidate `b14aa2535e0c7202331b3e61452eef93264079c3`, tree
  `1024e6bdb7a1b14bf59263ea5aec2b464e3bce07`; Mandatory run
  [51218427741](https://github.com/obuhow/MyAndroidDAW/actions/runs/51218427741)
  was located on the exact pushed SHA. The terminal Actions UI reports
  `success`, with all five jobs green: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests. ASan/UBSan completed Test,
  evidence upload and stopped-boundary repetition successfully. The final REST
  status query was temporarily rate-limited after terminal UI confirmation; no
  source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `41bcfbc`

- Documentation candidate `41bcfbc19d7f18b17d0499a26d72091241d085db`, tree
  `7bc996efac7ab0fa27e5015234912f3b404ed0a3`; Mandatory run
  [51221131457](https://github.com/obuhow/MyAndroidDAW/actions/runs/51221131457)
  was located on the exact pushed SHA. The terminal Actions UI reports
  `success`, with all five jobs green: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests. ASan/UBSan completed Test,
  evidence upload and stopped-boundary repetition successfully. The final REST
  status query was temporarily rate-limited after terminal UI confirmation; no
  source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `7e07c3e`

- Documentation candidate `7e07c3e3bd479e2f436df478ace7c6f407c9cd4c`, tree
  `1daa52dbf51ca6165eed4c332ae148b8eeeaa962`; Mandatory run
  [51223531698](https://github.com/obuhow/MyAndroidDAW/actions/runs/51223531698)
  completed terminal `success` in the Actions API with the exact full
  `head_sha`. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`
  and Android debug APK/Kotlin tests. No source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `852b0b8`

- Documentation candidate `852b0b80383f08009a0661223b2e194e6b572b18`, tree
  `2a5c22387c93210e3273a2e05cf052243ad85472`; Mandatory run
  [51225947018](https://github.com/obuhow/MyAndroidDAW/actions/runs/51225947018)
  was confirmed by Actions API with the exact full `head_sha` while in
  progress, then reached terminal `success` in the Actions UI. All five jobs
  passed: Release, ASan/UBSan, TSan, `clang-format` and Android debug
  APK/Kotlin tests. ASan/UBSan Test, evidence upload and stopped-boundary
  repetition all passed. The final REST query was rate-limited after terminal
  UI confirmation; no source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `49c62fd`

- Documentation candidate `49c62fdebd26ced93dcda9846fa8af562b11ce81`, tree
  `342fda9cabf0a77052377cc4605736e9c4154e17`; Mandatory run
  [51228973735](https://github.com/obuhow/MyAndroidDAW/actions/runs/51228973735)
  was located on the exact pushed commit. The terminal Actions UI reports
  `success`, with all five jobs green: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests. ASan/UBSan Test, evidence
  upload and stopped-boundary repetition passed. The REST API was rate-limited
  during terminal checks, so terminal status is recorded from the Actions UI;
  no source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `7802977`

- Documentation candidate `7802977d25b03cc7a5c7555bbf9f969807494b97`, tree
  `61dab5c0b7ea02e2b1f0ac6741abde7d05305e0f`; Mandatory run
  [51231329805](https://github.com/obuhow/MyAndroidDAW/actions/runs/51231329805)
  was located on the exact pushed commit. The terminal Actions UI reports
  `success`, with all five jobs green: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests. ASan/UBSan Test, evidence
  upload and stopped-boundary repetition passed. The REST API was rate-limited
  during terminal checks, so terminal status is recorded from the Actions UI;
  no source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `73c3f88`

- Documentation candidate `73c3f88bdb63568ad5fa8712a6550f3ceb8fe9f6`, tree
  `e7c61b27a0c467af0fc38c1803f23901566a1419`; Mandatory run
  [51234048430](https://github.com/obuhow/MyAndroidDAW/actions/runs/51234048430)
  completed `completed/success` in the Actions API with the exact full
  `head_sha`. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`
  and Android debug APK/Kotlin tests. No source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `334ade0`

- Documentation candidate `334ade0b27e7d762e5c544ff8ab77e34547482bf`, tree
  `3ce73b313df94ea0e06626fa9eab9382625e8d68`; Mandatory run
  [51236700987](https://github.com/obuhow/MyAndroidDAW/actions/runs/51236700987)
  was located on the exact pushed commit. The terminal Actions UI reports
  `success`, with all five jobs green: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests. ASan/UBSan evidence upload
  and stopped-boundary repetition passed. REST API terminal queries were
  rate-limited, so terminal status is recorded from the exact run's job UI;
  no source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `c020536`

- Documentation candidate `c020536326dbe80719fbda606fd783e88657b8d8`, tree
  `fd87e19b1baabd3d4c9e4ceb7aaa24121a33604f`; Mandatory run
  [51239434962](https://github.com/obuhow/MyAndroidDAW/actions/runs/51239434962)
  was located on the exact pushed commit. The terminal Actions UI reports
  `success`, with all five jobs green: Release, ASan/UBSan, TSan,
  `clang-format` and Android debug APK/Kotlin tests. ASan/UBSan evidence upload
  and stopped-boundary repetition passed. REST API terminal queries were
  rate-limited, so terminal status is recorded from the exact run's aggregate
  and job UI; no source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

### Documentation checkpoint exact-SHA CI follow-up — candidate `a17101d`

- Documentation candidate `a17101df1b455878366fd91b2f7d272eff60bf72`, tree
  `c15df3400b3286d017eeb13fedb0f26d7cd93eb5`; Mandatory run
  [51242123432](https://github.com/obuhow/MyAndroidDAW/actions/runs/51242123432)
  completed `completed/success` in the Actions API with the exact full
  `head_sha`. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`
  and Android debug APK/Kotlin tests. ASan/UBSan evidence upload and
  stopped-boundary repetition passed; no source behavior changed.
- Full Extended exact-SHA, production stopped-seek, common sample-indexed
  Live/pinned Export, T8.1e/P08, independent review and T9/HIL remain open;
  Auto stays disabled.

## Authored production Live/pinned Export consumption

- Added `AudioEngineM5ProductionParity.AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport`
  in `core-dsp/tests/AudioEngineRecordingTest.cpp`. The witness uses the normal
  `AudioEngine` configuration and preparation paths, captures a baseline and an
  authored Manual/section `M5ExportSnapshot`, then compares Live callback output
  with pinned `OfflineMixdown` output from the same authored snapshot and source
  revision. The section is addressed on the common absolute project-sample
  scale; Live uses 128-frame blocks and Export uses 257-frame blocks.
- The focused Release CTest selection passed **4/4** in 1.81 s, including the
  new production witness. The standalone witness passed **1/1** in 0.428 s.
  Its XML evidence records 47 frames of effective latency, 32,674 aligned
  samples, zero non-finite values, zero bit differences, zero maximum absolute
  Live/Export error and zero RMS error. The authored policy changed both Live
  and Export relative to the baseline with maximum absolute difference
  `0.2641612664`; the snapshot settings revision matched the active project
  context.
- This closes the authored prepared-decision consumption witness for Live and
  pinned Export. It does not enable or prove production Auto, and it does not
  close T8.1e/P08, Full Extended, independent review, Mandatory exact-SHA CI or
  T9/HIL. Auto remains disabled.

### Mandatory exact-SHA follow-up — candidate `1e7ff1e`

- Mandatory run [51249643725](https://github.com/obuhow/MyAndroidDAW/actions/runs/51249643725)
  reached terminal `failure` for candidate
  `1e7ff1e7ccea72489744af7ae9167fa850eff51e`. The Actions UI identifies the
  pushed commit and branch as `feat/m5-t81d-voice-register`; the full SHA is
  the exact local and pushed HEAD recorded above. All five jobs are terminal:
  `clang-format` passed in 19s, `core-dsp Release` passed in 4m41s,
  `core-dsp TSan` passed in 13m30s, and `Android debug APK` passed in 3m24s.
  `core-dsp ASan + UBSan` is the only failed job, at 2m44s; its sole error
  annotation is `The operation was canceled.`
- The public run page exposes no failing CTest name or sanitizer diagnostic;
  ASan/UBSan test, evidence-upload and stopped-boundary repetition details are
  unavailable because the job was canceled. This is an infrastructure/runner
  interruption signal, not a reproduced source failure, so no source change
  is justified by this run. The four completed jobs do not make Mandatory
  green. No product gate advanced; Full Extended exact-SHA, T8.1e/P08,
  independent review and T9/HIL remain open, and Auto remains disabled.
- Required next step: obtain an exact-SHA Mandatory success (or authenticated
  ASan/UBSan logs identifying a reproducible source failure) before advancing
  the remaining product gates. Do not substitute this run or local targeted
  results for a green Mandatory result.

### Mandatory exact-SHA success — candidate `0f1e023`

- Mandatory run [51254337448](https://github.com/obuhow/MyAndroidDAW/actions/runs/51254337448)
  completed `success` on exact candidate SHA
  `0f1e0234c7e0ae018829a94e7e65e842fd211744` for
  `feat/m5-t81d-voice-register`. The run duration was 15m38s and all five
  jobs reached terminal `success`: `clang-format` (19s), `core-dsp Release`
  (4m23s), `core-dsp ASan + UBSan` (15m33s), `core-dsp TSan` (9m15s), and
  `Android debug APK` (2m24s, including successful `assembleDebug` and
  `testDebugUnitTest`).
- The run produced four artifacts: `app-debug-apk`, `kotlin-junit-xml`,
  `core-dsp-asan-ubsan-evidence`, and
  `core-dsp-asan-ubsan-stopped-boundary`. This is the required Mandatory
  exact-SHA success for the authored consumption candidate. It does not close
  Full Extended, T8.1e/P08, independent review or T9/HIL, and Auto remains
  disabled.
- The next product gate is production stopped-seek evidence, followed by the
  common absolute sample-indexed Live/pinned Export witness. Do not claim
  acceptance until Full Extended exact-SHA and the remaining product,
  independent-review and T9/HIL criteria are also green.

### Mandatory exact-SHA cancellation — candidate `245fc5c`

- Mandatory run [51260324483](https://github.com/obuhow/MyAndroidDAW/actions/runs/51260324483)
  reached terminal `cancelled` on the exact pushed SHA
  `245fc5c3cfca240dd4ed4910b70e6f604ebdf108` for
  `feat/m5-t81d-voice-register`. The run duration was 22m51s. `clang-format`,
  `core-dsp Release`, `core-dsp TSan` and `Android debug APK` completed
  `success`; `core-dsp ASan + UBSan` was cancelled during its `Build` step
  after checkout and sanitizer configuration succeeded. Its `Test`, evidence
  upload and stopped-boundary repetition steps never started.
- The Actions UI exposes only the owner cancellation annotation; the public
  job-log endpoint returns `403` and no compiler, CTest or sanitizer diagnostic
  is available. This is an infrastructure/runner interruption, not a
  reproduced source failure, so no source correction is justified. Mandatory
  is not green and no product gate advanced. Auto remains disabled; Full
  Extended, T8.1e/P08, independent review and T9/HIL remain open.
- Required next step: rerun the failed Mandatory job on this same exact SHA
  and obtain terminal ASan/UBSan and stopped-boundary evidence before
  advancing the remaining product gates.

### Mandatory exact-SHA success after rerun — candidate `245fc5c`

- Mandatory run [51260324483](https://github.com/obuhow/MyAndroidDAW/actions/runs/51260324483)
  attempt 2 completed `success` on the exact full SHA
  `245fc5c3cfca240dd4ed4910b70e6f604ebdf108` for
  `feat/m5-t81d-voice-register`. The Actions API reports all five jobs
  terminal `success`: `clang-format`, `core-dsp Release`, `core-dsp ASan +
  UBSan`, `core-dsp TSan` and `Android debug APK`/Kotlin tests. The rerun's
  ASan/UBSan job completed its full test, ASan/UBSan evidence upload and
  stopped-boundary repetition steps successfully.
- Together with the focused Release witness, this closes the production
  stopped-seek lookup and the authored Manual/section Live versus pinned
  Export comparison on the common absolute sample-indexed scale for this
  checkpoint. It does not enable or prove production Auto. Full Extended
  exact-SHA, T8.1e/P08, independent review and T9/HIL remain open; Auto stays
  disabled and no acceptance is claimed.
- Next required gate: run DSP Extended Verification with profile `full`,
  explicit `candidate_sha` equal to this exact SHA and both sanitizer profiles.

### Full Extended dispatch blocker — candidate `245fc5c`

- No DSP Extended Verification run exists for exact SHA
  `245fc5c3cfca240dd4ed4910b70e6f604ebdf108`; the Actions API lists only
  Mandatory run `51260324483` for this SHA.
- The repository workflow exposes `workflow_dispatch` with the required
  `full`/candidate/Sanitizer inputs, but the current GitHub session has no
  dispatch permission: `gh auth status` reports no authenticated GitHub host,
  the public REST dispatch request returned HTTP `401 Requires authentication`,
  and the workflow UI exposes no `Run workflow` control. No Full Extended
  evidence can therefore be claimed or substituted from another SHA.
- Mandatory remains green on the exact candidate, and the production
  stopped-seek plus common sample-indexed authored Live/pinned Export witnesses
  remain valid. Full Extended, T8.1e/P08, independent review and T9/HIL remain
  open; Auto stays disabled and acceptance is not claimed. Required next action
  is an authenticated dispatch of `dsp-extended.yml` on this SHA with
   `profile=full`, `candidate_sha=245fc5c3cfca240dd4ed4910b70e6f604ebdf108`
   and `sanitizer_profile=both`, followed by exact-SHA terminal verification.

### T8.1e/P08 source checkpoint and Mandatory success — candidate `66e6970`

- Source checkpoint `66e697090eb50d09d7f350940db4431c02a9d524` adds authored
  project voice-section controls to the M5 user layer. The panel edits absolute
  project-sample `[startSample, endSample)` intervals, selects `chest` or
  `falsetto`, adds/removes sections, and applies validated sections atomically
  with M5 settings through the existing `commitStyleEdit` transaction. Existing
  native admission rules remain authoritative: non-negative ordered bounds,
  no overlap, valid profile identity and at most 128 sections. Production Auto
  remains disabled and is not inferred from missing active profile state.
- Mandatory run [51268855203](https://github.com/obuhow/MyAndroidDAW/actions/runs/51268855203)
  completed `success` on the exact full SHA
  `66e697090eb50d09d7f350940db4431c02a9d524` for
  `feat/m5-t81d-voice-register`. The Actions API observed all five jobs at
  terminal `success`: `clang-format`, `core-dsp Release`, `core-dsp ASan +
  UBSan`, `core-dsp TSan` and `Android debug APK`/Kotlin tests. ASan/UBSan
  completed its test and evidence path successfully; the run aggregate was
  terminal `success` with the same exact `head_sha`.
- This closes the source implementation checkpoint for T8.1e/P08 together
  with the already recorded stopped-seek and common absolute sample-indexed
  authored Live/pinned Export witnesses. It does not enable or prove
  production Auto. At that checkpoint, Full Extended exact-SHA, independent
  review and T9/HIL remained open; no overall acceptance was claimed. The
  earlier dispatch blocker was resolved; see the later Full Extended results.

### Full Extended remediation and exact-SHA results

- Full Extended [51272962997](https://github.com/obuhow/MyAndroidDAW/actions/runs/51272962997)
  ran on `66e697090eb50d09d7f350940db4431c02a9d524` with `profile=full` and
  `sanitizer_profile=both`. Strict Release + manifest, ASan/UBSan and TSan
  passed. Storage Witness failed at `production_ownership`; Aggregate report
  reported `FAIL` with missing `witness-30min-metrics` and `memory-evidence`
  after the preparation witness exited before writing metrics. The report
  nevertheless recorded 864/864 tests and 17/17 numerical tests passed.
- At `retiring_and_ready`, the failed log showed `worker=0`, both resident
  generations' full PCM and timeline charges (8,403,424 and 4,067,680 bytes),
  and both disk reservations (548,256 bytes). The aggregate matched live
  tracked requested bytes (12,481,807). The old lower bound doubled the
  Active aggregate, which included DSP delay buffers released by transport
  stop. The witness now checks the two resident generations and both disk
  reservations directly; allocation/aggregate reconciliation and the later
  reclamation checks are retained.
- Witness-only checkpoint `aa50416aef9ff0cd74d8e0c692dedf9a6126ddef` was
  pushed to `feat/m5-t81d-voice-register`. `clang-format`, `git diff --check`
  and strict syntax checking passed. Focused CTest passed 21/21 using the
  existing Release binary; the patched witness was not run locally under
  RESOURCE-GUARD-02.
- Exact-SHA Mandatory [51280384140](https://github.com/obuhow/MyAndroidDAW/actions/runs/51280384140)
  completed terminal `success` on the full candidate SHA. All five jobs passed:
  clang-format, Release, ASan/UBSan, TSan and Android debug APK/Kotlin tests.
  Full Extended [51280453337](https://github.com/obuhow/MyAndroidDAW/actions/runs/51280453337)
  completed terminal `success` on the same full SHA. All six jobs passed:
  Resolve candidate SHA, Storage Witness, ASan/UBSan, TSan, Strict Release +
  manifest and Aggregate report. The downloaded report is bound to candidate
  SHA `aa50416aef9ff0cd74d8e0c692dedf9a6126ddef`, has
  `final_automated_verdict=PASS`, `missing_evidence=[]`, 864/864 tests passed
  and 17/17 numerical tests passed. ASan/UBSan, TSan and leak detection are
  PASS; the 5-minute and 30-minute storage witnesses and preparation memory
  witness are PASS.
- The 30-minute storage artifact recorded 86,400,000 looped source frames,
  420 measured wet transitions matching 420 expected transitions, bitwise
  float equality across 172,800,000 PCM values and repeated cross-page seek.
  Preparation metrics recorded `lifecycle_pass=1`, `cleanup_retry_pass=1` and
  `retained_after_bytes=0`; production aggregate reserved peak was 16,682,744
  bytes against the 234,881,024-byte aggregate limit.
- `adb devices -l` found no connected device in this session. Android/JNI/SAF,
  process-death, directory-fsync, power-loss and owner-device HIL evidence
  remain open. Independent standards/spec review of the ownership correction
  found no issues; formal architect acceptance remains open. Production Auto
  remains disabled and no overall acceptance is claimed.

## Stopped seek к подготовленному решению

- `AudioEngine::captureM5VoiceDecisionAtStoppedPlayhead` — read-only host/native
  evidence seam. Под control mutex он допускает только остановленный transport,
  текущий identity, точное resident generation и шкалу в modulation resource.
  Позиция берётся из реального transport playhead; за пределами диапазона и
  для отозванного identity возвращается отказ.
- Regression доказывает section override на сэмпле внутри секции, затем cold
  stopped seek за её пределы и абсолютное решение Manual Chest без повторного
  replay/dwell; stale identity и exclusive end отвергаются. Focused strict
  Release: 27/27 CTest (9,09 с). Это подтверждает lookup шкалы через transport
  seek. Отдельный production parity witness теперь подтверждает потребление
  authored Manual/section решения в Live и pinned Export на общей sample-indexed
  шкале; это не доказывает production Auto.

## Remaining gates — current status

1. Current source checkpoint `23aa5a1` carries the authored Mirror/Resonator
   fields through Kotlin → JNI → native configuration, snapshot identity and
   invalid-admission. Dedicated production Live/Export A/B and the 23/23
   authored inventory are complete; component, codec and UI evidence remain
   traceability evidence.
2. Mandatory `51584265910` is PASS 5/5 and Full Extended `51584352320` is
   terminal PASS 6/6 on the exact SHA. Aggregate report: 894/894 primary,
   17/17 numerical, `missing_evidence=[]`, sanitizers/leak detection PASS,
   storage 5/30 minutes PASS and preparation memory PASS.
3. The Mandatory APK artifact is ready for owner attestation: artifact
   `17767366637`, SHA-256
   `ea2967ba7fcb5d2c5b0924e64d6c9f79c0098440f36e24c11d40a98b039b1ba8`.
   Earlier AVD P08/Auto evidence belongs to the previous APK and does not
   replace owner verification of the RC package.
4. F07 integration advancement remains unauthorized. F10 device HIL on Xiaomi
   Pad 7 + Scarlett Solo 3rd Gen and F11 release authorization remain open.

Mixed-clip routing and global `defaultRole` remain deferred. Existing acceptance
IDs and historical final-acceptance reports are unchanged.

## Task Metrics Report

| Field | Value |
|---|---|
| Project / Milestone | MyAndroidDAW / M5 |
| Task ID / Complexity | M5-T8.1d host projection checkpoint / L |
| Model / Provider | GPT-5.6 Sol / OpenAI |
| Base SHA | `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6` |
| Final SHA | Initial `511b4b740caf2cca7380fa9575bcd53280af6e00`; section `613a39fd63b9d26a21dc401503638323f761d156`; bands `cb2e6d491d8c925ef5ede63222a8b617ca9807a6`; mode `19cdc396bd0ffdeb2d1b9ccdde4b683b5e113f24`; project sections `7bbb1a044e2b90fc619cb41fcbf47557b33a5e1e`; Manual-unspecified `5b5625757542f8fc726e123539f676988ddf5f28`; authored conversion `bf9ed1c4cc0f2f24defa1356688577611e9b3d40`; context-owned capture `fbe2fcf90c1aa03341f6fc8f8a7bfd0e9d906160`; coherent M4/voice capture `b26ec61b38ade083fa8812cd7cf20ded7fc8b96b`; calibration admission `38dfc9678f83acdbe104e6cf605006b53cc0bd66`; estimator Auto validity `7fb8bcc5200eec7389ca11d488728b546979460a`; authored project voice-section UI `66e697090eb50d09d7f350940db4431c02a9d524` |
| Task created | UNKNOWN |
| Execution started / finished | UNKNOWN; checkpoint timestamp available from Git |
| Acceptance finished | Software qualification `2026-12-24T13:10:58Z`; overall product acceptance remains open for F07, owner APK attestation, F10 and F11 |
| Estimated duration / Actual elapsed time | UNKNOWN / UNKNOWN |
| CI waiting time / Blocked time | No long CI wait in this checkpoint / UNKNOWN |
| Rework time / Human intervention time | UNKNOWN / UNKNOWN |
| Input / Output / Cached tokens | UNKNOWN / UNKNOWN / UNKNOWN |
| Compactions / Model switches | UNKNOWN / UNKNOWN |
| Provider errors / Actual cost | UNKNOWN / UNKNOWN |
| Tool errors | Earlier wrong test executable path; corrected. GitHub CLI has no authenticated host; public API used. Conversion first compile exposed 6-slot M4 vs 8-slot VoiceProfile sidechain arrays; corrected to bounded prefix copy with capacity static_asserts. First capture suite exposed a test-only assumption that incoherent resource completion restores context; corrected to the existing lifecycle contract. Coherent capture first suite: invalid disabled unmask wire mode in fixture; corrected input 0 to 2, keeping effective-mode-0 assertion. |
| Acceptance attempts / First pass acceptance | 0 / UNKNOWN |
| Defects found | Unsafe plain cross-thread observation API; sparse dwell evidence; retained prior calibration; untracked EQ buffer capacity; malformed feature handling; inactive EQ history; unchecked calibration sample rate/order/revisions and lost calibration provenance |
| Defects fixed | Host seam changes address these boundaries, including explicit calibration admission before narrowing/duration arithmetic and retained source revision. Estimator successor also rejects invalid raw Auto features before classifying a synthetic zero vector and clears dwell through the neutral path; F07 integration advancement remains owner-gated |
| Tests before | Earlier 3/3 projection tests are historical working-tree evidence only |
| Tests after | Initial: strict Release PASS; targeted CTest 60/60, including 12 projection tests, 0.74 s. Section: strict Release PASS; targeted CTest 64/64, including 16 projection tests, 0.74 s. Bands and mode: exact-SHA CI 5/5 success each. Project sections: format/diff, static JNI declaration check PASS and exact-SHA CI 5/5 success. Manual-unspecified: targeted Release build PASS; focused CTest 26/26 PASS (0.28 s); exact-SHA CI 5/5 success. Authored conversion: format/diff PASS; strict Release build PASS; final focused CTest 33/33 PASS (0.29 s). Context-owned capture: format/diff PASS; strict Release build PASS; final focused CTest 37/37 PASS (0.35 s); exact-SHA CI 5/5 success. Coherent M4/voice capture: format/diff PASS; strict Release build PASS; final focused CTest 39/39 PASS (1.07 s); exact-SHA CI 5/5 success. Calibration admission: format/diff PASS; strict Release build PASS; final focused CTest 52/52 PASS (1.06 s); exact-SHA CI 5/5 success. Estimator Auto validity: before fix 2/2 new regression cases red (0 ms); final strict Release PASS; focused CTest 54/54 PASS (1.08 s); exact-SHA CI 5/5 success. Authored project voice-section UI: `git diff --check` PASS; `:app:compileDebugKotlin` PASS; exact-SHA Mandatory 5/5 success. Ownership witness correction: format/diff/syntax PASS; focused CTest 21/21 PASS (1.36 s) against existing Release binary. Exact-SHA Mandatory 51280384140 and Full Extended 51280453337: terminal success; Full Extended report 864/864 and 17/17 numerical PASS, 5/30-minute storage PASS, preparation memory PASS, leak detection PASS |
| CI status | Initial: run 50937420193, 5/5 success. Section: run 50941812076, 5/5 success. Bands: run 50945668383, 5/5 success. Mode: run 50951069783, 5/5 success on exact SHA. Project sections: run 50955573494, 5/5 success on exact SHA. Manual-unspecified: run 50965214922, 5/5 success on exact SHA. Authored conversion: run 50968775603, 5/5 success on exact SHA. Context-owned capture: run 50975431131, 5/5 success on exact SHA. Coherent M4/voice capture: run 50979013299, 5/5 success on exact SHA. ZIP validation absent. Calibration admission: run 50986831466, 5/5 success on exact SHA. Estimator Auto validity: run 50992087843, 5/5 success on exact SHA. Authored project voice-section UI: Mandatory run 51268855203, 5/5 success on exact SHA `66e697090eb50d09d7f350940db4431c02a9d524`. Ownership witness correction `aa50416aef9ff0cd74d8e0c692dedf9a6126ddef`: Mandatory run 51280384140 success; Full Extended run 51280453337 success on exact SHA |
| Independent review | NOT REQUESTED / NOT ACCEPTED |
| Current checkpoint / exact SHA | RC candidate `23aa5a1bc2c02d103fc59330edf2722b7a1b72c9`, tree `b52eecef4113e217b53f308c158383dca480288c`. Mandatory `51584265910` is terminal success 5/5; Full Extended `51584352320` is terminal success 6/6 on the exact SHA. |
| Current regression / checks | Source delta: 47 production parity tests, 23/23 authored inventory, 17/17 numerical identities, Mirror/Resonator transaction and dedicated Live/Export A/B. Mandatory evidence: native 894/894, stopped boundary 1/1, Kotlin 273/273 with zero failures/errors/skips. Full Extended: 894/894 primary, 17/17 numerical, sanitizers/leak detection/storage/preparation PASS, `missing_evidence=[]`. |
| Final status | SOFTWARE QUALIFIED — F07 integration advancement, owner APK attestation, F10 device HIL and F11 release authorization remain open. |

### Analysis

- Main effort: separating a host graph seam from the missing authored production
  pipeline; no measured per-operation duration is available.
- Repeated work: incremental C++ compilation after expanding observation and
  graph tests. Local sanitizer and long witnesses remain CI obligations under
  RESOURCE-GUARD-02.
- Rejected hypothesis at initial checkpoint: saved voice profiles already reached
  native M5 configuration. The transport successor adds portable band storage,
   and successors add explicit mode intent and project-section transport;
   calibration, policy activation and production consumption are still missing.
- Workflow improvement: bind the next authored checkpoint to an immutable
  accepted-configuration and prepared-event identity before exposing a meter.
- Infrastructure: SSH remote lookup works; GitHub CLI authentication is absent.
  Public API provided exact-SHA run/job/artifact metadata; archive contents were
  not verified. One incorrect ModulationFrame header lookup was corrected by
  following existing includes; no source was changed by that failed read.
