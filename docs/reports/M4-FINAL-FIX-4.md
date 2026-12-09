# M4-FINAL-FIX-4 — project lifecycle, analysis ownership and edit persistence

Branch: `feat/m4-spec014-t8-intensity`

Base: `d0f742618f1dbb69b76115319c0398d663b98300`

Diagnostics: ignored `build/m4-fix-4/`.

## Implemented contracts

### Track restoration — M4-FINAL-06

`StudioSession.syncTracks()` and the live strip update path now use the same
`applyTrackNativeState` mapping. Every accepted owner sends mix gain/pan/mute/solo,
the complete ChannelEq payload (including EQ enable and HPF enable/frequency),
reverb send, and native role to its zero-based DSP slot. Clip IDs and
start/trim/length geometry continue through the existing clip synchronization path.
The JVM regression invokes that production mapping against a recording fake bridge
for Vocal → Keys → defaults and Undo/Redo; it checks the values/commands rather
than only the Kotlin track model. No DSP implementation or project schema changed.

### Project state and file commit lifecycle — M4-FINAL-19/20/21/22

- `projectGeneration` identifies the accepted project; open request IDs identify
  competing load attempts. A failed or superseded load does not replace the active
  project. The currently accepted project is not invalidated merely by starting a
  candidate load. Native strip synchronization is prepared before committing the
  candidate’s Kotlin project identity.
- Each queued autosave reserves a monotonically increasing per-project revision.
  `commitReservedSave` checks it inside `ProjectStore`'s serialized commit lock.
  Delete and rename advance that revision while holding the same lock; stale queued
  snapshots cannot recreate a deleted directory or replace a renamed/newer file.
  Rename writes atomically through a temporary file. `Save As` captures a distinct
  project ID and generation.
- `StudioApp` reports failed autosaves, does not update the remembered project on
  a failed commit, and leaves the prior `project.json` intact through the existing
  temp-file/replace strategy. A successful commit is required before updating the
  last-project preference.
- New and active Delete use one fresh-project initialization path. It clears
  project-owned style and A/B state through the existing atomic style application,
  restores intensity to 100%, limiter/reverb/master gain/tempo defaults, resets
  tracks, clips, voice analysis and pending analysis, invalidates clip reservations,
  clears history and resets the spectrum selection. Device and calibration
  preferences are not reset; user WAV files are not deleted.

### Analysis ownership — M4-FINAL-09/10

Pitch and voice loaders now guard cache, running key, job and StateFlow publication
with one monitor. Each request gets a request ID; a result is cached/published only
if the same request remains current. Cache identity includes project ID and
generation, clip ID where applicable, source identity/path and trim geometry.
Cancellation is not treated as proof that native work stopped.

`StudioApp.analyzeVoice` also captures project ID/generation, clip ID, source path
and geometry, then revalidates all of them immediately after native analysis and
before touching UI state or autosaving. Open, New/Delete and Undo/Redo invalidate
the pending voice/pitch result.

### Edit transactions — M4-FINAL-11

`ProjectEditController` is used by mixer and FX drag/reset paths. One begin/finish
pair stores at most one previous snapshot; no-op resets produce no history entry,
and a changed reset commits and autosaves once. Pointer cancellation runs the same
finish callback, avoiding a stranded transaction. Existing UndoRedoManager remains
the history implementation.

## Regression evidence and boundaries

| Finding | Green evidence | Baseline reproduction |
|---|---|---|
| 06 | `TrackNativeStateRestoreTest`: native mapping records A/B/default EQ, role, mix and send plus Undo/Redo | Historical `syncTracks` at the base omits EQ/role commands. This was verified by source comparison; a full session/JNI bridge was not executed. |
| 09 | `PitchAnalysisLoaderTest` uses `Dispatchers.Default` and a non-cooperative gated old analysis | The old loader has unsynchronized cache/key/job mutation. No deterministic failing baseline test was retained. |
| 10 | `VoiceAnalysisLoaderTest` uses a multi-thread dispatcher and gates an obsolete project-generation result | The base `analyzeVoice` continuation wrote and saved unconditionally. Source-order reproduction; no Android Compose runtime test. |
| 11 | `ProjectEditControllerTest` checks changed drag/reset, one history entry, exact Undo/Redo, unchanged reset and cancellation | The base reset callbacks called setters directly; historical source-path reproduction, not a physical gesture test. |
| 19 | `ProjectStoreRevisionTest` performs actual filesystem refusal and verifies the prior path remains unchanged | Base autosave ignored `save()` and updated the preference unconditionally. |
| 20 | Fresh-project initialization is shared by New and active Delete; existing style/project tests plus full Kotlin suite pass | Base New path retained style/intensity/reverb/voice state; verified by source comparison. Fresh-project reopen was not exercised through Compose. |
| 21 | Request IDs are checked after load, validation work and lock acquisition; failed candidate leaves accepted state unchanged | Base `openProject` had no request identity; reverse completion was verified by source-order analysis, not a Compose integration test. |
| 22 | `ProjectStoreRevisionTest` verifies actual files for stale save/delete, stale autosave/rename and out-of-order revisions | Base synchronized individual saves but delete/rename did not invalidate delayed queued saves; tests added for the revised commit contract. |

The regressions above describe the original FIX-4 verification. At that point, the remaining requested RED
cases (complete delayed-I/O/open/New/Delete/Save-As matrix, all loader cache
consumer races, and full session fake-JNI invocation) are not represented by
deterministic integration tests in this change. The base comparison for several
items is code-path reproduction rather than a retained failing executable test.
No device/HIL gesture, audio, or Android JNI E2E run was possible.

### Follow-up file-store coverage (172 Kotlin tests)

`ProjectStoreRevisionTest` now additionally exercises a Styled A → independently
created clean B → save/reopen B round trip, verifies project-owned style,
intensity, reverb, track EQ/role and voice analysis are absent from B, checks
that deleting A leaves a separately saved project intact, and verifies writes
to A do not alter B's file. These are real temporary-filesystem tests against
`ProjectStore`; they do not invoke StudioApp's fresh-project reset or autosave
queue.

At that point the M4-FINAL-21 open-request race, failure rollback across native
application, delayed-save `lastProjectId` guard, device/latency preference
preservation, and M4-FINAL-09/10 publication-and-persistence races are still
not covered by executable production-path tests. The three supplemental
file-store tests are retained in the final suite.

## Verification at FIX-4 implementation

- `testDebugUnitTest`: **169 tests**, 24 JUnit XML files, 0 failures/errors/skips
  at the implementation commit; the follow-up acceptance attempt runs 172 tests.
- `assembleDebug`: passed.
- Release C++ configure/build/ctest with CI flags: **328/328 passed**.
- ASan/UBSan C++ build and ctest: **328/328 passed**.
- TSan C++ build and ctest under `setarch "$(uname -m)" -R`: **328/328 passed**.
- `clang-format --dry-run --Werror`: passed.
- `git diff --check`: passed after the final documentation updates.
- Final `testDebugUnitTest` rerun and `assembleDebug`: passed; JUnit XML totals
  remained 169 tests, 0 failures/errors/skips across 24 files.
- GitHub Actions run for the implementation commit: all five jobs passed:
  [CI run 48047111530](https://github.com/obuhow/MyAndroidDAW/actions/runs/48047111530).
- Artifacts from that run:
  [Kotlin JUnit XML](https://github.com/obuhow/MyAndroidDAW/actions/runs/48047111530/artifacts/16159834571),
  [debug APK](https://github.com/obuhow/MyAndroidDAW/actions/runs/48047111530/artifacts/16160648220).

The existing 328 C++ tests and 160 previously reported Kotlin tests remain
present; this change adds nine JVM tests (169 total). The suite does not cover
physical audio-device behavior or Compose pointer injection.

## M4-FINAL-FIX-4-SEAMS acceptance

- **Open:** `StudioApp` calls `ProjectOperationCoordinator`. Loading and preparation
  can overlap; the shared clip commit lock serializes native timeline replacement
  and rollback. The coordinator checks the request again after native replacement.
  A stale request or a rejected replacement restores the active timeline before
  the lock is released. Style rejection is atomic; master controls follow only
  after style acceptance. Missing WAVs retain legacy silent playback; rejection
  of an existing WAV triggers rollback. An unsuccessful rollback is reported.
- **New, Delete, Save As, autosave:** New and active Delete share the replacement
  path and fresh defaults. Delete removes the manifest and invalidates queued
  writes while retaining user WAVs. Save As keeps pending saves bound to their
  original project. The writer commits on IO, then checks project generation and
  revision on the editor dispatcher before publishing success or failure.
- **Voice analysis:** `StudioApp` calls `ProjectVoiceAnalysis` using the existing
  voice clip request identity. Only the current request for the same project
  generation, clip ID and WAV slice can publish a result and enqueue autosave.
  Disposal invalidates pending analysis before releasing the session.

The 14 added JVM tests execute those production coordinators with a real
`ProjectStore`, real undo history and gated fakes at the editor/native and analyzer
boundaries. They cover B-first opens, supersession during native application,
preparation/partial-application failures, fresh/reopen defaults, active Delete,
Save As with pending autosave, late and failed saves, WAV and route-keyed latency
calibration preservation, and accepted/rejected analysis through persistence.
Native assertions cover command ordering and rollback at the bridge boundary;
the tests do not perform JNI calls, exercise Android device routing or Compose
instrumentation, or verify realtime audio or HIL behavior.

- Local `testDebugUnitTest`: **186 tests** across **24 JUnit XML files**,
  **0 failures, 0 errors, 0 skipped**. All 172 existing Kotlin tests are retained.
- Local `assembleDebug` and `git diff --check`: passed.
- No C++ sources changed. The existing 328 C++ tests are retained; the three
  full C++ builds were not repeated locally for this follow-up.
