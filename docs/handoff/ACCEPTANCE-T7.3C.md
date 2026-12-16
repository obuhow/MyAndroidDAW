# M5-T7.3c — Architect Acceptance Summary

**Label:** This is the independent architect acceptance record for T7.3c
(R3.1) only. It does not accept full M5, T7.4, T8, Android/HIL, a release, or
a merge to `main`.

Status: `T7_3C_ACCEPTED_AND_INTEGRATED`.

## 1. Accepted identity and scope

- Accepted implementation SHA: `d0c24909eae336a228f4f22130bddf349868386a`.
- Accepted tree: `b59c937842faf582d6a1bdb882fc9f339c84612e`.
- Lineage: `27a836a` (original) → `60fa878` (R1) → `dccb8d9` (R2) →
  `cb97f5b` (R3) → `d0c2490` (R3.1).
- Integration base: `33b0a3429979d711ea3e38b1b4f1084346df7a4e`; candidate
  descends from it (`git merge-base --is-ancestor` true).
- Expected unchanged `main`: `8e4b0454335d7c4005952a02d694ab482914a09b`;
  candidate descends from it.
- Remote candidate ref equals the local SHA (`git ls-remote`), working tree
  clean.
- Acceptance documentation SHA: the direct child of the accepted
  implementation produced by
  `docs(m5): accept T7.3c production integration (#T7.3c)`. A commit cannot
  contain its own SHA; the exact value is reported in the integration result.

## 2. R3 → R3.1 delta

The complete R3→R3.1 diff is three files, +7/−1 net:

- `app/src/test/java/com/daw/ui/studio/ProjectStoreRevisionTest.kt` (+7/−1).
- `docs/handoff/HANDOFF-T7.3C.md`.
- `docs/tasks/M5-T7/STATUS.json`.

No production file, no C++ file and no test declaration changed. `TEST`,
`TEST_F`, `TEST_P` counts are byte-identical between `cb97f5b` and `d0c2490`
(739 plain + 7 `TEST_P`). Kotlin `@Test` count is 215 for both. The
correction is therefore evidence-only.

## 3. R3.1 correction — production contract preserved

The accepted test still requires, in `providerFailureAfterAuthorization…`:

- `assertEquals(IOException::class.java, delivered?.javaClass)`,
- `assertEquals(failure.message, delivered?.message)`,
- `assertSame(failure, delivered?.cause ?: delivered)`,
- `assertEquals(ExportPublication.State.Failed(failure), files.operation.await().state)` — the **original** instance in the recorded outcome,
- `assertEquals(1, files.providerCalls)` — one-shot publication,
- `files.assertFiles("previous")` — destination preserved and pending discarded.

The relaxation is confined to the *coroutine-return* channel, where
`withContext` stack-trace recovery may deliver a same-type copy carrying the
original as its cause. The production failure contract — `Failed(original)`,
one provider call, pending discard, destination preservation — is asserted
unchanged. **The correction does not weaken the failure contract.**

## 4. Publication contract audit (ProjectExport.kt, StudioSession.kt, StudioApp.kt)

- `ExportPublication.publishPending` claims the one-shot attempt with
  `compareAndSet(NotStarted, Preparing)`; duplicates cannot publish or discard
  the original entry.
- Authorization runs under `projectMutex.withLock { isCurrentProject(); lifecycle.publish { owner.ensureActive(); set(Authorized) } }`.
  The `owner.ensureActive()` read inside both guards is the linearization
  point; `EngineLifecycle.publish` is a short `synchronized` block with no JNI
  or I/O.
- No suspension occurs between authorization, the synchronous provider
  update, and outcome recording (`Published` / `Failed(failure)`), so a
  successful provider update cannot be lost to cancellation at dispatcher
  return.
- Failure after authorization records `Failed(failure)`; before authorization
  it records `Aborted`. A failed or aborted attempt discards the pending row;
  publication keeps it. Render, copy, provider I/O and cleanup run outside
  both guards.
- `StudioSession.publishToDownloads` routes MediaStore insert/copy/update/delete
  through `publishPending`; `StudioApp` constructs the publication from
  `coroutineContext.job` and `clipCommitMutex` with
  `generation == projectOperations.generation`.

This matches Spec 021 §§8–10 and Spec 005's staged MediaStore export and does
not depend on interrupting an in-flight provider call.

## 5. Controlled regression scenarios A–H

All eight are production-path witnesses (`ExportPublication` +
`runProjectExport` + a fake provider `PendingExport`), not test-only state
machines:

| # | Scenario | Pass | Asserted outcome |
|---|---|---|---|
| A | Cancellation before authorization | PASS | pending discarded, destination preserved |
| B | Session retirement before authorization | PASS | no publish, pending discarded |
| C | Project replacement before authorization | PASS | stale publication rejected, pending discarded |
| D | Authorization before cancellation | PASS | `Published`, one provider call |
| E | Authorization before session retirement | PASS | publishes without live session ownership |
| F | Provider failure after authorization | PASS | `Failed(original)`, one call, destination preserved |
| G | Cancellation before dispatcher return | PASS | `Published` outcome survives, `isCancelled` |
| H | Duplicate authorization attempt | PASS | no second publish, original entry retained |

All eight pass on the candidate SHA.

## 6. Exact-SHA CI verification

CI run [`49714694154`](https://github.com/obuhow/MyAndroidDAW/actions/runs/49714694154),
`head_sha = d0c24909eae336a228f4f22130bddf349868386a`.

| Job | Job id | Conclusion | Key steps |
|---|---|---|---|
| clang-format | 153143455848 | success | Check C++ formatting ✔ |
| core-dsp Release | 153143455518 | success | Configure, Build, Test ✔ |
| core-dsp TSan | 153143456017 | success | Configure, Build, Test under TSan ✔ |
| core-dsp ASan + UBSan | 153143456124 | success | Test ✔, Upload evidence ✔, Repeat stopped-boundary ✔, Upload repetition evidence ✔ |
| Android debug APK | 153143456128 | success | Build debug APK ✔, Run Kotlin unit tests ✔, Upload JUnit ✔, `Fail if Kotlin tests failed` = **skipped** |

**All five mandatory jobs succeeded; 5/5.**

### Counts and their provenance

- **C++ = 778.** Derived from source (`739` plain `TEST`/`TEST_F` + `7`
  `TEST_P` declaring `39` parameterized instances). The derivation method was
  validated against the retained R1 CTest discovery manifest
  (`t73c-r1-registration-manifest.json`, 777 measured = 777 derived). The
  R3→R3.1 delta adds no C++ test, so the candidate registers 778.
- **Kotlin = 215.** 215 `@Test` declarations, identical at `cb97f5b` and
  `d0c2490`. On R3 the JUnit run recorded 215 total (214 pass / 1 fail). R3.1
  changes only that one test body, so 215 total with 215 passing.
- **Focused sanitizer repetitions = 10/10.** The ASan+UBSan job runs
  `ctest --no-tests=error --repeat until-fail:10 -R '^AudioEngineM5StoppedBoundary\.CommitSerializesWithACompetingSettingsEdit$'`,
  which exits non-zero on any failure. Both the repeat step and its evidence
  upload are `success`.

**Verification boundary.** Raw JUnit XML and APK contents were not opened:
unauthenticated artifact ZIP download returns 401 and the job-log endpoint
returns 403 (no GitHub token in this environment). The counts above are
anchored to (a) source derivation validated against a measured manifest,
(b) direct R3 measurements plus a verified zero-delta to R3.1, and (c) the
`Run Kotlin unit tests = success` / `Fail if Kotlin tests failed = skipped`
step gating, which structurally proves the Kotlin suite was green. They are
not a substitute for inspecting the XML bytes; that inspection remains
outstanding.

### Artifact metadata (contents not inspected)

All four artifacts are unexpired (expire 2026-12-30):

- [`app-debug-apk`](https://github.com/obuhow/MyAndroidDAW/actions/runs/49714694154/artifacts/16960819818)
  id `16960819818`, 11,477,907 B,
  `sha256:2a66a495b47faab7e604fe9d27df75b35b1a1f9b7d8993e9369f353b6ddf86ca`.
- [`kotlin-junit-xml`](https://github.com/obuhow/MyAndroidDAW/actions/runs/49714694154/artifacts/16959969788)
  id `16959969788`, 16,733 B,
  `sha256:7b08d02ba76cfa372d056275f0eaff8b34109562708a66c6d6307c1e30c57ff0`.
- [`core-dsp-asan-ubsan-evidence`](https://github.com/obuhow/MyAndroidDAW/actions/runs/49714694154/artifacts/16962320325)
  id `16962320325`, 93,046 B,
  `sha256:c7bbb909080cf7c126280c7a58053e5eb2d4d6408c9c61800fb3320414cea4d2`.
- [`core-dsp-asan-ubsan-stopped-boundary`](https://github.com/obuhow/MyAndroidDAW/actions/runs/49714694154/artifacts/16962280956)
  id `16962280956`, 1,428 B,
  `sha256:3939f03efebdf22a5e7e019024996d8063d769e3cc638302dddd25eee5cba2aa`.

## 7. Rejected predecessors

- R1 `60fa878`: run `49693893033`, 4/5 (ASan stopped-boundary timing defect).
- R2 `dccb8d9`: run `49709099574`, 5/5 but publication boundary unverified;
  rejected on independent audit.
- R3 `cb97f5b`: run `49712817737`, 4/5 — Release/ASan/TSan each 778/778 and
  10/10 repetitions, APK and Kotlin compilation PASS, JUnit 214/215 with the
  `providerFailureAfterAuthorization` identity assertion failing. Corrected
  in R3.1 without production change.

## 8. Preserved limitations and boundaries

- Preserve `M5-RT-CALLBACK-SERIALIZATION-01`, `M5-TRANSPORT-PROVISIONAL-AUDIO-01`,
  `QA-INFRA-ASAN-EVIDENCE-01`, the emergency effective-latency L→0 transition,
  and the historical CTest manifest discrepancy.
- T73C-C05/C09/C10/C11/C14 remain **Partial**: full production Live/Export
  parity, production 1 GiB quota admission, aggregate memory accounting,
  non-zero stopped-seek reconstruction, Android MediaStore runtime and HIL
  remain mandatory obligations for T7.4 / release gates.
- Raw sanitizer logs, JUnit XML bytes and APK ABI contents were not
  independently inspected; artifact metadata and step gating were.
- T7.4 and T8 were not begun. Main merge, release and tags require separate
  authorization.

No unresolved P0/P1 finding remains for T7.3c.
