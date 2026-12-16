# M5-T8 — Persistence, presets and UI

Base: `0f658a858e58537a32932a4af9256429acae314c`, integration CI [49721512400](https://github.com/obuhow/MyAndroidDAW/actions/runs/49721512400) (five successful jobs). Task branch: `feat/m5-spec021-t8-persistence-ui`.

## Candidate checkpoint — 2026-12-16

Status: **implementation candidate, pending exact-SHA CI and device verification**.
The commit containing this section is the candidate; identify it with `git rev-parse HEAD`.
A push to the task branch triggers [`.github/workflows/ci.yml`](../../.github/workflows/ci.yml)
for formatting, Release, ASan/UBSan, TSan and Android debug APK/Kotlin verification.

- The Style dialog uses stable library IDs and shares the existing project snapshot and history path for factory presets, user presets and M5. Imports validate and store JSON before the user can apply it. Rename is metadata-only; deleting the applied preset clears its project and history references after engine acknowledgement.
- Open, restart and replacement restore authored settings and the accepted request. Failed replacement restores the previous lanes and any staged parameters; rejected Undo/Redo retains its entry. Play and selected-clip Play preserve a Ready bundle on the acknowledged timeline.
- Focused witnesses cover v4 migration and M4 payloads, v5 validation and warnings, library CRUD/transfer, project persistence, history rejection, cancelled replacement, and status formatting against native v1 records.
- Local verification: the bounded Kotlin/Compose source compilation against cached dependencies passed, then 81 focused JUnit tests passed. `git diff --check` passed; factory assets and native sources match the base. Resource Guard still blocked Gradle, native and sanitizer builds (1,812/2,047 MiB swap in use on the final check).
- JNI v1 can request baseline M5 and the prepared Keys wet stream. Authored module, profile and role settings are persisted only. The register display reports unavailable, and profile auto-selection is pending the native observation contract. Channel EQ and sends remain project settings; portable style JSON currently covers M4/M5. M6 has no production preset payload at this checkpoint.
- T9 still needs the production Android/JNI and SAF workflows, landscape layout and touch-target checks, request/preparation/stop/Play/fallback observation, restart and history on-device, Live/Export comparisons and HIL on Xiaomi Pad 7 + Scarlett Solo 3rd Gen. The parent DoD’s audio, timing and resource thresholds still apply.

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
