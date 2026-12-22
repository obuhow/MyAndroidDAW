# Archived original delegation prompt

Verbatim copy of the owner prompt `M5-AUTONOMOUS-COMPLETION` that authorized
packages A–D. Package C (§7) contains the T8.1d/T8.1e scope; §8–§16 contain the
cross-cutting completeness, release-qualification, invariant and process rules
that also bind T8.1d.

Provenance: local OpenCode session record `msg_29854b454001dq6tXiGiWp9Q08`
(session `ses_d67cda683ffevDoUb6nLuvsnED`, seq 607). Copied without edits; only
this header and the separator below are added.

---

# M5-AUTONOMOUS-COMPLETION — Milestone-Level Engineering Delegation

Role: Principal C++/Android Audio Architect, DSP Architect, Technical Lead, QA Lead and Engineering Orchestrator.

Project: MyAndroidDAW
Milestone: M5 — Adaptive Acoustics
Task ID: M5-AUTONOMOUS-COMPLETION
Complexity: XL

## 1. Owner instruction

The product owner delegates technical execution of the remaining M5 milestone.

The current workflow requires excessive manual coordination between implementation, CI, correction and acceptance steps.

Stop treating every technical checkpoint as a separate owner approval gate.

Your responsibility is to complete M5 as an integrated engineering milestone and prepare a qualified Android release candidate for owner acceptance.

You are authorized to make technical decisions within the approved product scope and normative specifications.

Do not request approval for ordinary implementation decisions, test design, defect corrections, CI diagnostics, internal task sequencing or feature-branch integration after acceptance.

## 2. Starting state

Current foundation candidate:

d3a75d80eeedfe2ead5d53d2c6358f7ebca7d234

Tree:

877805f61f4be5331fd173bf221756703c5b12e4

Mandatory CI:

50784604804 — reported 5/5.

Full Extended CI:

50784604819 — in progress at the latest owner-provided checkpoint.

Integration branch:

feat/m5-adaptive-acoustics

Current expected integration base:

0f658a858e58537a32932a4af9256429acae314c

Existing reports:

- docs/reports/M5-T8.1A-FINAL-ACCEPTANCE.md
- docs/reports/M5-T8.1A-FINAL-R1.md
- Archived T8.1A design, decisions, production audit and QA records.

Authorized historical evidence directory:

/home/obuhow/projects/ci-evidence/m5-foundation/

Read actual repository state before proceeding.

The latest status in this prompt is a checkpoint, not a substitute for current verification.

## 3. Autonomous authority

You may independently:

- Read and interpret existing specifications.
- Organize internal implementation packages.
- Choose technically appropriate implementation approaches.
- Create feature branches and isolated worktrees.
- Write and update technical specifications where necessary to resolve implementation-level details.
- Create implementation, regression and acceptance tests.
- Correct confirmed technical defects.
- Diagnose infrastructure failures.
- Launch and rerun authorized CI.
- Retrieve CI evidence through authorized mechanisms.
- Create bounded diagnostic launchers.
- Maintain acceptance matrices.
- Delegate implementation and independent review to available agents.
- Perform accepted feature-branch integration.
- Prepare release candidate artifacts.
- Maintain technical documentation and handoff records.

Technical decisions must remain traceable to the approved product behavior and architectural constraints.

Document meaningful decisions rather than requesting routine approval.

## 4. Owner escalation policy

Interrupt the owner only when:

A. A product decision is required.

Examples:

- Different intended musical behavior.
- A materially different user-facing workflow.
- A new feature outside approved M5 scope.
- Subjective sound character requiring listening.
- An unresolved product-level preset recipe.

B. An external dependency requires human action.

Examples:

- Authorized credentials or evidence unavailable to all available mechanisms.
- Physical Android device or USB audio hardware required.
- Manual installation or listening test.
- Destructive action or release publication.

C. A genuine normative conflict exists.

Examples:

- Two approved specifications prescribe incompatible behavior.
- A required algorithm cannot satisfy an approved numerical or RT constraint.
- An approved product requirement requires a material change to an architectural invariant.

Do not escalate ordinary technical uncertainty.

Investigate, select a justified solution, test it and document the decision.

If an unresolved product decision affects only one feature, continue other independent work where safe.

Do not block the entire milestone unnecessarily.

Consolidate owner questions rather than sending them individually.

## 5. Internal package A — Foundation closure

Complete the existing T8.1a acceptance process.

Verify the final Mandatory and Full Extended runs on the exact candidate.

Recover original final artifacts and verify:

- SHA/tree provenance.
- Artifact digest and completeness.
- Actual test counts.
- All 17 numerical identities.
- P16-A nonzero disk-charge rollback.
- P16-B failure-path safety.
- QA-05 fixture correction.
- QA-06 watchdog and phase observability.
- Preparation Memory Witness.
- Both storage witnesses.
- Strict aggregate verification report.

Carry forward previous accepted evidence.

Use the finite independent delta acceptance checklist in M5-T8.1A-FINAL-R1.md.

Do not repeat the entire historical audit.

Resolve remaining technical defects autonomously if discovered.

Obtain independent GO before integrating the foundation.

Use a separate reviewer or independent review context when available.

Do not label implementation self-review as independent acceptance.

If independent review capability is unavailable, continue safe preparatory work and report the actual remaining gate.

After GO, integrate the accepted foundation into feat/m5-adaptive-acoustics and verify integration CI.

Proceed directly to the next package without asking the owner for permission.

## 6. Internal package B — Adaptive Musical Processing

Complete T8.1b and T8.1c as one coherent implementation package.

Use existing normative specifications and the approved T8.1 design and decision records.

Required scope includes:

- MicroTuner.
- Reverse auto-tune of accompaniment relative to vocal.
- TrackGlobal JI.
- Fusion.
- Pitch slew.
- Ghost sustain and interval behavior.
- Keys Bass/Riff roles.
- Vocal-driven Bass protection.
- Riff spectral treatment and ducking.
- Breath processing.
- Tremolo.
- MicroDetune.
- Glue.
- KeysTail wet processing.
- Relevant parameter persistence, native configuration and DSP activation.

Preserve approved owner decisions:

- Bass is the primary JI anchor.
- Key tonic is the fallback anchor.
- Fusion smoothing is 100 ms linear.
- Pitch slew is 40 cents/second.
- Ghost minimum sustain is 150 ms.
- Missing legacy JI fields migrate to Equal Temperament.
- Bass protection applies only to vocal-driven processing.
- Breath follows Riff ducking.
- Breath, Tremolo and MicroDetune form the approved modulation group.
- Glue remains independently controlled according to the specification.

The accompaniment must be tuned relative to the vocal.

Do not reinterpret this as conventional vocal pitch correction.

Use the archived mathematical contracts, interval definitions, latency contracts and state-transition rules.

Do not replace them with approximations invented during implementation.

Resolve ordinary implementation details independently.

If an unresolved routing choice materially changes the approved musical behavior, isolate the issue and request one consolidated owner decision.

Implement internal checkpoints with behavioral witnesses.

Do not require owner approval between checkpoints.

## 7. Internal package C — Intelligent Mixing and User Experience

Complete T8.1d and T8.1e.

Required scope:

- VoiceProfile.
- Auto Register.
- Calibration.
- Register classification and dwell behavior.
- Section overrides.
- Manual and Auto profile selection.
- Profile-dependent processing.
- Preset schema and migration.
- User preset persistence.
- Import/export.
- Portable role-scoped M3 EQ/Sends.
- P08 closure.
- Requested/effective configuration visibility.
- Approved simple/advanced UI.
- Authored parameter integration verification.

Preserve approved decisions:

- Section override precedes Manual/Auto selection.
- Auto remains unavailable until valid calibration.
- Portable role-scoped EQ/Sends are required.
- Missing legacy fields retain approved compatibility behavior.

Preserve original factory presets and legacy M4 behavior.

Do not invent subjective musical preset recipes that require owner approval.

Where recipes remain unresolved, prepare concrete alternatives and continue other implementation work.

The UI must help the owner understand and hear processing.

Do not introduce an unrelated interface redesign.

Mix Radar, Sound Journey, Spectral Heatmap, Musical EQ and Spectrum Grab remain outside the current M5 scope unless already explicitly required by an accepted specification.

## 8. End-to-end feature completeness

For every implemented user-facing parameter, establish a traceable path:

Specification
→ persisted representation
→ editor/UI
→ configuration transaction
→ JNI
→ native configuration
→ effective DSP behavior
→ Live output
→ Export output
→ behavioral witness.

A parameter that is merely serialized or displayed is not a completed feature.

Use non-neutral authored values.

Verify actual audible-signal differences where applicable.

Preserve neutral and disabled behavior.

Verify rejected configuration changes preserve previously valid state.

Verify old export captures remain immutable.

Do not claim implementation completeness based only on API existence or codec tests.

## 9. Internal package D — Software Release Qualification

Complete all software-verifiable T9 obligations.

Perform:

- Final feature completeness audit.
- M4 compatibility regression.
- Production Live/Export parity.
- Resource accounting.
- Cache quota enforcement.
- PDC and stopped-seek reconstruction.
- Project persistence and migration.
- Lifecycle and cancellation tests.
- Configuration transaction verification.
- RT safety review.
- Final Mandatory CI.
- Final Full Extended CI.
- Independent release-candidate software acceptance.

Prepare an Android APK tied to the exact release candidate.

Record its digest, build identity and signing certificate information.

Prepare a concise owner HIL checklist.

Separate objective device measurements from subjective listening checks.

Do not claim device acceptance before actual hardware testing.

## 10. Architectural invariants

Preserve all approved M5 and M4 invariants, including:

- No heap allocation, blocking mutex, I/O, JNI, logging or unsafe ownership operations in RT callbacks.
- Shared Live/Export SignalPath.
- Complete Policy C M4 fallback.
- No mixed M4/M5 configurations.
- No automatic hot recovery.
- Stopped-boundary activation.
- Immutable export snapshots.
- Correct PDC.
- Correct stopped-seek reconstruction.
- Post-fader sends.
- Exclusive reverb modes.
- Master limiter.
- SPSC ownership.
- Atomic configuration publication.
- Transaction revision atomicity.
- Requested/effective configuration distinction.

Resource limits remain:

- Aggregate incremental M5 memory: 224 MiB.
- Worker temporary memory: 128 MiB.
- Resident PCM/prefetch: 64 MiB.
- Timeline/indexes: 32 MiB.
- Production cache quota: 1 GiB.
- Long-storage witness quota: 32 GiB.

Do not weaken numerical tolerances or resource limits to obtain green CI.

## 11. Autonomous correction loop

For each internal package:

1. Establish scope and acceptance criteria.
2. Implement in coherent checkpoints.
3. Run focused behavioral tests.
4. Classify failures before correction.
5. Correct confirmed defects.
6. Run targeted regression tests.
7. Publish the package candidate.
8. Obtain required exact-SHA CI.
9. Obtain independent acceptance.
10. Integrate after GO.
11. Continue to the next package automatically.

A failed test is not automatically an owner blocker.

A cancelled CI job is not automatically a production defect.

An unavailable artifact is not automatically a failed implementation.

Distinguish:

- Implementation defect.
- Test defect.
- Coverage gap.
- Infrastructure interruption.
- Evidence unavailable.
- Product decision required.

Do not restart a broad audit after every correction.

Use delta acceptance and preserve valid historical evidence.

## 12. CI and resource efficiency

Use CI-first and Resource Guard.

Do not run heavy local builds when admission is denied.

Use focused tests during implementation.

Run full normative verification at meaningful package boundaries.

Do not launch redundant full CI after every small commit.

Do not use uncontrolled polling.

When waiting for CI, continue independent work that does not depend on the pending result.

Use bounded diagnostics and watchdogs.

Preserve original evidence and exact candidate identities.

Retrieve artifacts through authorized mechanisms.

Do not inspect credentials or personal configuration.

If a human download is genuinely necessary, provide one consolidated command or exact archive list.

## 13. Independent acceptance and integration

Maintain separation between implementation and independent acceptance.

Use available independent agents or isolated reviewer contexts.

If subagent orchestration is supported, organize it autonomously.

If not supported, explicitly record the limitation.

Never fabricate an independent reviewer or acceptance result.

Integration into feat/m5-adaptive-acoustics is authorized after the required GO.

Verify ancestry and exact remote identities.

Use safe fast-forward integration where applicable.

Resolve ordinary feature-branch composition technically without unnecessary owner intervention.

Preserve accepted history.

No force-push.

No destructive reset or unauthorized rebase.

No merge into main.

No release tag or publication.

## 14. Progress and handoff

Maintain a persistent milestone execution record in the repository.

It must include:

- Current accepted integration SHA.
- Current implementation candidate.
- Internal package status.
- Completed acceptance criteria.
- Open findings.
- CI run IDs.
- Evidence locations.
- Technical decisions.
- Owner decisions required.
- Next executable action.

Update the record at meaningful checkpoints.

Maintain periodic handoff backups according to the existing project policy.

The milestone must be resumable after context compaction, provider errors, session interruption or CI waiting.

Do not depend on the owner manually reconstructing the previous conversation.

If the execution environment requires a session to end, leave a precise resumable checkpoint.

Do not treat such an interruption as milestone completion.

## 15. Reporting policy

Do not request owner approval after ordinary successful checkpoints.

Do not send a new proposed task prompt after each internal step.

Execute the next authorized step yourself.

Provide concise progress reports at package boundaries.

Consolidate unresolved issues.

For each technical decision, record:

- Decision.
- Reason.
- Specification reference.
- Evidence.
- Consequences.

Report owner-required actions separately.

If no owner action is required, state:

OWNER ACTION REQUIRED: NONE.

Continue autonomous execution where the environment permits.

## 16. Final deliverable

The task is complete when:

- T8.1a–e implementation and software acceptance are complete.
- Accepted packages are integrated into feat/m5-adaptive-acoustics.
- Final software release qualification passes.
- Mandatory and Full Extended CI pass on the exact release candidate.
- Required evidence is archived.
- Android APK is available.
- Owner HIL checklist is prepared.
- Remaining obligations require only actual device testing, subjective musical evaluation or explicit release authorization.

Return:

- Final release candidate SHA/tree.
- Integration branch SHA.
- Completed M5 scope.
- Final acceptance matrices.
- CI and artifact identities.
- APK identity and digest.
- Remaining HIL obligations.
- Owner decisions required.
- Release readiness verdict.
- Consolidated milestone metrics.

Do not publish the release.

Return reports in Russian.

# Task Metrics Report

В конце каждой задачи, независимо от результата, подготовь краткий отчёт.

Maintain this complete report for each internal package and for the consolidated milestone.

Do not require owner approval merely to produce an internal metrics report.

## Идентификация
- Project:
- Milestone:
- Task ID:
- Complexity: XS / S / M / L / XL
- Model:
- Provider:
- Base SHA:
- Final SHA:

## Время
- Task created:
- Execution started:
- Execution finished:
- Acceptance finished:
- Estimated duration:
- Actual elapsed time:
- CI waiting time:
- Blocked time:
- Rework time:
- Human intervention time:

## Ресурсы
- Input tokens:
- Output tokens:
- Cached tokens:
- Compactions:
- Model switches:
- Provider errors:
- Actual cost:

## Качество
- Acceptance attempts:
- First pass acceptance:
- Defects found:
- Defects fixed:
- Tests before:
- Tests after:
- CI status:
- Final status: ACCEPTED / PARTIAL / BLOCKED / REJECTED

## Анализ
- Что заняло больше всего времени?
- Какие действия пришлось повторять?
- Какие гипотезы не подтвердились?
- Что можно улучшить в спецификации или workflow?

Используй только измеренные или подтверждённые данные.
Если показатель недоступен, укажи UNKNOWN.
Не подменяй неизвестные значения нулями.
Не выдумывай длительность, токены и стоимость.
Не включай credentials, API-ключи и токены доступа.

Report infrastructure and tool errors separately from LLM provider errors.

Track owner coordination time separately where measurable.

Avoid double-counting overlapping execution, CI waiting and parallel work.

Preserve every field and section.

Do not replace the report with a compact summary table.

Begin autonomous execution from the current repository state.