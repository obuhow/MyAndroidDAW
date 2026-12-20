# M5-T8 — Persistence, presets and UI

Base: `0f658a858e58537a32932a4af9256429acae314c`, integration CI [49721512400](https://github.com/obuhow/MyAndroidDAW/actions/runs/49721512400) (five successful jobs). Task branch: `feat/m5-spec021-t8-persistence-ui`.

The [M5-AUTONOMOUS-04 handoff](HANDOFF-M5-AUTONOMOUS-04.md) tracks the combined development candidate, including the v2 transaction and the remaining D8 decision. The v1 behavior and assessments below describe the historical T8 checkpoints.

## M5-AUTONOMOUS-01 correction checkpoint — 2026-12-16

The independent source review held R1 `5b3e9a0` despite [five successful mandatory jobs](https://github.com/obuhow/MyAndroidDAW/actions/runs/49751387394) on that SHA. This follow-up orders same-project Open behind an admitted Style save, invalidates suspended Play intent at Stop and checks it again at native start, binds clip gestures to the project generation, and removes deleted styles from pending tempo and gesture history baselines as well as the history stacks. Targeted compilation and 53 host tests passed; these tests do not establish live JNI, failure of the manifest write, or Android gesture behavior.

D8 active-preset deletion remains blocked and T8-C05 remains unsatisfied. A failed rollback followed by real repair-path admission still needs evidence. Full T8 remains open and integration remains NO-GO; the table below describes R1, not a reassessment of this checkpoint.

## M5-T8-R1 checkpoint — 2026-12-16

Status: **submitted for checkpoint verification; full T8 remains open.** The commit
containing this section is the R1 candidate and descends from the rejected `1377499`.
The [branch CI](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml?query=branch%3Afeat%2Fm5-spec021-t8-persistence-ui)
requires format, strict Release, ASan+UBSan, TSan and Android APK/Kotlin jobs on that
exact commit. [Run 49728573353](https://github.com/obuhow/MyAndroidDAW/actions/runs/49728573353)
passed those jobs on `1377499` and is historical only. Its artifact metadata was visible;
raw archives and job logs were unavailable with the session's GitHub access.

### Defect corrections and operating limits

| Defect | R1 behavior and witness |
|---|---|
| D1: suspended history | The editor serializes restore and mutations against the same project coordinator; the restore consumes the exact selected snapshot only after acknowledgement. Controlled barriers exercise Undo and Redo versus Add Track, rejection/cancellation versus Redo clearing, and save revision/identity after restore. Once parameter publication is admitted, acknowledgement, history and autosave finish together. |
| D2: replacement and competing edits | Open stages lanes while playback is stopped under the existing resource-update gate. Generation-scoped Add Track, Play and export capture wait for commit or rollback. Stale actions are discarded on successful identity change. On an unsuccessful rollback, Play requires repair before starting. Clip edits publish only after lane acknowledgement. Barrier witnesses cover success, failed lanes, cancellation, supersession, rollback followed by Play and revision-gated save. |
| D3/D8: native commits and deletion | JNI v1 permits either an M4 apply or a stopped standalone M5 change. Combinations that would require both native setters are rejected before either is called; Open preserves saved M5 intent while M5 is off and is rejected before mutation if an active M5 request would have to change. Active preset deletion requires clearing it first; native clear rejection leaves the project/library intact. The inactive delete uses one atomic rename; failed disk deletion leaves the entry and embedded project state intact. Kotlin lane/parameter recovery cannot restore a native Ready bundle already invalidated by staging. |
| D4: external style resolution | An explicit deletion marker clears the preset reference on reopen. Missing, unreadable and malformed entries preserve a validated embedded `appliedStyle` plus project M5 values, including restart and subsequent save. |
| D5: missing WAV | The session tracks omitted audio separately from lane coherence. Both Play buttons load a reappeared WAV before starting. Rejection of an unreadable reappeared file blocks transport; healthy unchanged lanes keep Ready. |
| D6: A/B bypass | Explicit Style Apply on the selected bypassed preset clears bypass. A repeat while already applied issues no style/M5 command, adds no history, and does not trigger autosave. |
| D7: Ghost data | Omitted JI defaults to ET; explicit true/false round-trip. New/portable values need sustain ≥150 ms. Already saved 0–149 ms values load and resave unchanged as dormant data; they cannot activate M5 or be exported as a supported preset. This does not settle their future migration. |

### Reassessment against the original criteria

| Criterion | R1 | Evidence or remaining gap |
|---|---|---|
| T8-C01 | PARTIAL | Ghost defaults, range rejection and retained values covered; full normative v5 payload and portability still open. |
| T8-C02 | PASS | Immutable v4 factory inputs still parse with M5 off; host fixture evidence. |
| T8-C03 | PARTIAL | Embedded restoration, restart and save covered; full authored activation on reopen is absent and Spec 021 project/preset schema wording needs reconciliation. |
| T8-C04 | PARTIAL | History linearization, identity and rejection/cancellation covered on supported paths; combined configuration acknowledgement requires T8.1a. |
| T8-C05 | PARTIAL | Stable CRUD and explicit deletion covered; active deletion requires a separate acknowledged clear. |
| T8-C06 | PARTIAL | Validated style JSON transfer and failure isolation on host; role-scoped EQ/sends and device SAF remain open. |
| T8-C07 | FAIL | Effective authored configuration, atomic M4+M5 acknowledgement and native consumer parity absent. |
| T8-C08 | PARTIAL | Stored, accepted and native v1 status are distinct; per-module and register observation absent. |
| T8-C09 | BLOCKED | Saved-only controls are disclosed and MicroTuner names Keys relative to the vocal reference; effective controls, register/calibration and device evidence remain open. |
| T8-C10 | PARTIAL | M4-only Apply/clear, v4 migration and bypass/no-op paths covered on host; exact-SHA and combined production/device evidence pending. |
| T8-C11 | PARTIAL | Editor/lane, playback and export-capture host witnesses added; exact-SHA CI, combined T7.4 and device/HIL outstanding. |

No waivers. T8.1a still owns the versioned native transaction and accepted-revision
capture. TrackGlobal JI, Fusion/Friction and slew DSP, complete Ghost DSP, Keys
routing, VoiceProfile calibration, Auto Register, factory recipes and role-scoped
M3 EQ/send portability remain open. Project storage remains v1; style preset JSON is v5.
Design context was read directly from `cfa24b3`; SHA-256 prefixes are `a01345d1`
(DESIGN) and `7ebb9452` (Decision Record).

### Combined verification gate

T7.4 `60c5a1d` is an unaccepted sibling of the same T7.3c base. Its [mandatory CI](https://github.com/obuhow/MyAndroidDAW/actions/runs/49726416555)
and [extended run](https://github.com/obuhow/MyAndroidDAW/actions/runs/49726416433)
failed. Although the original branch diffs had no common changed paths, the behavior
overlaps at capture/revision, resource recovery, transport and fallback. An architect
must choose the combined candidate after T7.4 acceptance. Re-run exact-SHA mandatory
CI and T7.4 extended resource/storage/parity witnesses on that candidate, with:

- T7.3c ownership, supersession, cancellation, stale observation, pin/ledger cleanup
  and export publication authorization; Policy C M4 fallback and emergency latency reset.
- T8 Open/Undo/Redo versus Add Track, Play and export; rollback, subsequent autosave
  and restart, restored WAVs, bypass reapply and unchanged Ready; isolated M4/v4 playback.
- Accepted-revision Live/Export parity, stopped activation and fallback with the
  T8.1a transaction in place. T9 still requires Android/JNI, SAF, landscape UI,
  touch targets and HIL on Xiaomi Pad 7 + Scarlett Solo 3rd Gen.

Resource Guard blocks heavy local Gradle, native and sanitizer runs. JVM witnesses
use injected native callbacks; they do not establish JNI, audio or device outcomes.
See [task status](../tasks/M5-T8/STATUS.json).

### Local evidence

- Bounded Kotlin/Compose compilation and all 236 JVM tests passed. The tests exercise the production editor
  coordinator, history restore, playback scheduling, Style dialog apply boundary
  and export capture, with stand-ins for JNI. The Ghost omission witness failed
  against the old JI default before the correction. Restoring the old behaviors
  in temporary copies produced eight expected failures with the R1 tests, covering
  history, Open, combined apply, deletion, embedded restore, bypass and recovered WAVs.
- The local `clang-format` check and `git diff --check` passed. C++ sources,
  factory presets and CI workflows are unchanged. Required native and APK tests
  are CI obligations; native execution counts are unknown.

## Incoming session checkpoint (historical) — 2026-12-16

### Git and verification state

- Working directory: `/home/obuhow/projects/android-daw-t8`; branch `feat/m5-spec021-t8-persistence-ui`.
- `HEAD` is still the base SHA above. The implementation is **uncommitted and unpushed**; the task branch is local.
- `git diff --check` passed at checkpoint. No Android, Kotlin, native, unit-test, or device checks have been run on this work.
- Resource Guard blocks heavy local builds: about 4,724 MiB available and 2,019/2,047 MiB swap used at checkpoint (guard floor is about 5.50 GiB and swap limit 80%). `gh` is not available on PATH. Prefer bounded inspection and CI after a push; do not try a heavy local build unless the guard permits it.
- The working tree includes edits to `StudioApp.kt`, `ProjectOperationCoordinator.kt`, `ProjectStore.kt`, `StudioModels.kt`, `StudioSession.kt`, `StylePreset.kt`, `StylePresetApplication.kt`, `UndoRedoManager.kt`, `VoiceAnalysis.kt`, and `ProjectStoreRevisionTest.kt`; new files are `AdaptiveAcoustics.kt`, `AdaptiveAcousticsJson.kt`, `StylePresetStore.kt`, `M5Panel.kt`, and `UserStylePresets.kt`. This handoff is also currently untracked.

### Implemented, not yet verified

- Added the M5 settings model and shared JSON validation/codec. `StylePreset` now targets schema 5 and parses v4 as M5-off/defaults. `ProjectSnapshot`/`ProjectStore` carry `presetId`, full `stylePreset`, and M5 settings while leaving project storage schema version alone.
- Added `StylePresetStore` for factory/user entries and atomic user-file replacement; factory assets are intended to remain immutable.
- Added `applyM5AndStyle`, a suspend history-restore path, project-style restoration wiring, voice-analysis band fields, and initial Compose components for M5 controls and user preset management.
- Extended `StudioSession.updateM5Configuration` as the single v1 publication path and added optional stopped-boundary gating/rollback coordination.
- These edits are an **in-progress checkpoint**, not a claim that the implementation compiles or fulfills the criteria. The T8 criteria matrix below remains open until tests and exact-SHA CI evidence exist.

### Immediate known blockers / integration gaps

1. `StudioApp.kt` still has the old Style dialog path. At the checkpoint it refers to `STYLE_PRESET_FILES` (the declaration was removed), calls the old `restoreStylePreset`, and assigns `appliedStylePresetName` even though it is now derived as a `val`. These are direct integration/compile blockers. Replace the old path coherently; do not reintroduce parallel preset application/publication paths.
2. The new `M5Panel` and `UserStylePresets` are imported but not mounted/wired into the dialog. Connect them to the existing snapshot/history/persistence path, keep file I/O on IO, and expose honest requested/effective status.
3. Complete preset CRUD/apply semantics: stable ID selection, factory immutability, applied-preset rename/delete behavior, import validation before any project/engine mutation, export, and safe handling of a missing saved preset ID. Check that deleting an applied preset clears its project/history reference only after the style change is accepted.
4. Reconcile all current callers/tests with the suspend signature of `ProjectOperationCoordinator.Editor.applyParameters` and `restoreHistory`. Add the requested tests; so far only an existing test override was edited.
5. Review project replacement, rollback, undo/redo, and cancellation as one transaction. A rejected native/M4 update must not publish the new snapshot or consume a history entry; partial timeline replacement must restore the old state.
6. Revisit Play: ordinary and selected-clip Play still call `session.syncTracks(tracks, clips)` immediately before starting. Earlier inspection flagged that this may invalidate a freshly prepared M5 bundle. Confirm against the native revision contract and fix only if needed without introducing a second publication path.
7. `M5Panel` is a draft UI. Verify its M5 status enum/API references and schema fields against the actual contracts; its copy explicitly says most authored settings are persisted but **not applied by JNI v1**. Do not present them as sounding/effective controls.

### Next-session order

1. Read `/home/obuhow/projects/android-daw-t8/AGENTS.md`, this handoff, `docs/M5_ADAPTIVE_ACOUSTICS.md` §§4–6, `docs/specs/021-m5-signal-path-integration.md`, and the T7.3c acceptance contract. Preserve this worktree and inspect the diff before editing.
2. Fix the known `StudioApp` integration/compile blockers and complete the existing-path wiring before adding features. Keep `nativeSetM5Configuration` v1 unchanged in this checkpoint.
3. Add focused tests for v4/v5 codec and validation; project save/open/restart and no-derived-data persistence; preset store CRUD/import/export/factory immutability; history acknowledgement/rejection; and production status/UI state formatting.
4. Run only lightweight checks allowed by Resource Guard. Then commit/push the feature branch, trigger/identify CI, and report exact candidate SHA and results. Do not merge, tag, release, claim HIL/device PASS, or advance the integration branch.

## Criteria recorded before implementation

These task IDs map to the existing requirements; they do not supersede the M5 DoD or T73C-C01–C14.

| ID | Requirement and existing authority | Required evidence |
|---|---|---|
| T8-C01 | v5 codec and validation, parent §§5.1–5.2, 6.6; FR-M5-06 | Round-trip, defaults, malformed fields, ranges and unsupported version tests |
| T8-C02 | v4 migration, parent §§5.1–5.2; FR-M5-06 | Existing factory fixtures and M5-off migration |
| T8-C03 | Project persistence and restoration, parent §§4.3, 5.4; Spec 006 §7, Spec 008 §4 | ProjectStore save/load and new-store restart; no derived data |
| T8-C04 | Undo/Redo and acknowledgement, Spec 006 §6, Spec 008 §4, Spec 021 §§7–9, T73C-C13 | Production history path with success and rejection |
| T8-C05 | User preset management, parent §§4.5, 5.3–5.4, 6.7 | CRUD, stable identity, name collisions, immutable factory entries |
| T8-C06 | Import/export, parent §§5.2, 5.4, 6.7 | Shared validation, round-trip, failed import leaves project and engine unchanged |
| T8-C07 | Production activation, Spec 021 §§8–9, T73C-C01/C06/C07/C13 | Existing StudioSession path, atomic acknowledgement, stopped activation |
| T8-C08 | Requested/effective status, Spec 021 §8, T73C-C03/C05/C06 | Decode accepted status; exercise preparation, stale, fallback, Ready and Active |
| T8-C09 | Simple/advanced controls, parent §4, 6.6–6.7; FR-M5-06 | Compact Compose panel, required controls and register feedback (device gate T9) |
| T8-C10 | Preserve M4 workflow, Spec 021 §1, T73C-C02 | Existing M4 tests; no implied M5 activation for legacy files |
| T8-C11 | Lifecycle and regressions, Spec 021 §§7–10 and T73C-C03/C04/C08/C11/C12/C13 | Project replacement, exact-SHA CI; Android/JNI and HIL at T9 |

## Baseline architecture notes (pre-implementation inventory)

- `ProjectStore` uses revision-gated atomic manifest replacement. `ProjectSnapshot` is used for autosave, restart/open, and `UndoRedoManager`; legacy projects store a factory display name. Keep the project storage version; embed validated authored data and use stable preset IDs, retaining the legacy fallback.
- `StylePreset` started with v4 M4 validation and four immutable asset presets. The in-progress work extends its codec and adds an app-private preset store; finish SAF import/export and ensure only explicit Apply affects the project.
- `StudioSession.updateM5Configuration` is the single Kotlin publication entry point. The existing pump and observation epoch own preparation and stale suppression. Keep project and history changes behind acknowledgement; keep the existing M4 apply and resource transaction.
- `StudioApp` opens the Style dialog from the mixer. Finish progressive disclosure there and keep transport/mixer layout intact. Render preparation states from the v1 decoder and test production formatters/guards on the host.
- T7.4 worktree showed no delta at inventory. Likely overlap after coordination: `AudioEngine.cpp/.h` and M5 render preparation for config capture and identity, Kotlin session/status if T7.4 extends observation. T8 must avoid native changes and shared T7 status files in this checkpoint.
- Historical pre-implementation Resource Guard check: 4,711 MiB available, 2,047/2,047 MiB swap in use (effective floor 5.50 GiB, swap limit 80%). The newer checkpoint values above are the ones to use for current decisions.

## Native contract coordination required

`JniBridge.cpp::nativeSetM5Configuration` v1 accepts only `enabled`, `requireModulation`, `requireHarmonic`, `keysTailEnabled`, project sample rate and version. The stream flags express data dependencies; they are not module enables. Mapping them to musical controls would misrepresent the effective sound. `AudioEngine::admitM5PreparationLocked` builds `M5RenderPreparation::Config` with default tuner and wet settings; RT/Export select `m5RequestedConfig_`. The v1 status has stream masks and revision/identity, with no register/confidence/note or per-module diagnostics.

The required follow-up is a versioned complete value payload through **the same** StudioSession/JNI/native entry point: stage/validate the RT module config, prepared MicroTuner and Keys wet/tail config, and Keys role policy/clip metadata together; capture those accepted values by revision in both preparation and Live/Export. Coordinate how to atomically acknowledge M4 style/profile bands and M5 authored settings for one project transaction. The existing native modules do not expose all spec fields (for example a configurable Ghost LPF and factory interval restrictions); coordinate support or a normative narrowing before claiming parity. Register/note/confidence and diagnostics require a matching non-RT observation extension (150 ms profile auto-selection requires accepted register data and a specified application boundary).

## Scope guard

Do not change native DSP, SignalPath, RT resource accounting, export ownership, or the four factory JSON assets in this T8 checkpoint. Do not weaken thresholds or claim host tests as HIL. Keep schema version 5 for style presets distinct from the project-store schema version. For authored settings that JNI v1 cannot apply, persistence/UI must say so plainly; full authored activation belongs in a separately coordinated native-contract change.
