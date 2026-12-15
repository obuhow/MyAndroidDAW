# M5-T7.3c production integration checkpoint

Status: **CI PENDING**, not accepted or integrated.

- Branch: `feat/m5-spec021-t7.3c-production-integration`.
- Base: `33b0a34`; candidate: the implementation commit containing this document.
- Required workflow: `.github/workflows/ci.yml`, automatically triggered by the feature-branch push.
- Required jobs: clang-format, core-dsp Release, ASan + UBSan, TSan, Android debug APK (including Kotlin unit tests).
- Required Android artifacts: `app-debug-apk`, `kotlin-junit-xml`; links and contents must be verified against the exact candidate SHA in the verification session.

## Implemented boundary

`StudioSession` publishes a complete transient M5 configuration, uses the private
`cacheDir/m5-derived` root, submits scalar-only requests, and advances native
preparation on its IO poll path. Disabled sessions still advance cancellation and
reclamation. Project replacement preserves the newly published generation;
incoherent updates discard Kotlin eligibility. Native revisions reject stale work.
Engine destruction cancels preparation before closing its registry owner.

Native canonical identities derive from committed clip geometry, roles, revisions,
selected Vocal and project range `[0, projectEnd)`, including leading silence.
Production quota is the existing 1 GiB disk-cache limit. Kotlin now exposes Bass
with the existing native role value. No T8 persistence/UI activation is added.

Export captures style and M5 owner tokens in one session command and releases both
in `finally`. A requested but unready M5 configuration returns an explicit error;
it does not silently export M4. Ready resources remain pinned across live
invalidation. Offline rendering uses its own `SignalPath` and store-backed
providers, not live page pools or mutable DSP state. Custom export windows retain
project coordinates. Ordinary send-reverb post-roll detaches M5 after the validated
window while preserving ordinary reverb state.

## Local evidence

- Release CTest: **772/772 PASS**, existing 770 registrations retained.
- New native cases: canonical production identity/stale context rejection; export
  resource ownership across live invalidation.
- Updated configuration-transition case checks settings revision invalidation.
- Five new Kotlin cases: private cache-root derivation, required stream mask,
  submit-before-advance, stale next-turn resubmission, disabled advancement without
  stale resubmission.
- `:app:testDebugUnitTest :app:assembleDebug`: PASS after final Kotlin correction.
- Full workflow C++ formatting scope: PASS; `git diff --check`: PASS.

## Verification boundaries

Local results are implementation evidence, not exact-SHA CI acceptance. Sanitizers
must run in CI. C01–C14 in `docs/E2E_SESSIONS.md` are exploratory device charters,
not CTest IDs; they have **not** been executed or claimed passed here. New tests
are focused boundary coverage, not a full production Live/Export numeric parity
or Android runtime/HIL proof. Aggregate memory acceptance remains separate.

Retain `M5-RT-CALLBACK-SERIALIZATION-01`,
`M5-TRANSPORT-PROVISIONAL-AUDIO-01`, and `QA-INFRA-ASAN-EVIDENCE-01`.
No T7.4 acceptance, integration advancement, main merge, release or tag is granted.

Next session: resolve the exact pushed SHA, retrieve its five CI job conclusions
and Android artifact links, inspect evidence and outstanding criteria, then seek
independent architect acceptance. Do not wait or poll for long CI in this session.
