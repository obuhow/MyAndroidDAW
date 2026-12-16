# M5-T8.1a — Atomic Configuration Transaction

**Status: BLOCKED before implementation.** The task requires reading the complete `M5-T8.1-DESIGN` report and the approved `M5-T8.1 Decision Record` before implementation. Neither was available with the task or located in the project worktrees, repository history, or public issue/PR search. The owner decisions in the task are recorded below. They do not establish the complete payload, compatibility, or scope contract.

## Base and coordination

Worktree: `/home/obuhow/projects/android-daw-t81a`; branch: `feat/m5-t8.1a-atomic-configuration`. Its base is the accepted T7.3c integration commit. Confirm the approved dependency baseline with the T7.4 and T8 owners when the missing design is supplied.

| Exact SHA | CI evidence | Acceptance |
| --- | --- | --- |
| `0f658a858e58537a32932a4af9256429acae314c` | [Integration CI 49721512400](https://github.com/obuhow/MyAndroidDAW/actions/runs/49721512400): 5/5, including Kotlin tests; [other branch run 49721450108](https://github.com/obuhow/MyAndroidDAW/actions/runs/49721450108) failed ASan/UBSan | [T7.3c architect acceptance](ACCEPTANCE-T7.3C.md), implementation `d0c24909eae336a228f4f22130bddf349868386a`. The integration commit adds only that acceptance documentation. |
| `60c5a1de6d9b64439ef93635f3b989ca7b7560be` | [Mandatory CI 49726416555](https://github.com/obuhow/MyAndroidDAW/actions/runs/49726416555): format and Android/Kotlin passed; Release, ASan/UBSan, TSan failed. [Extended CI 49726416433](https://github.com/obuhow/MyAndroidDAW/actions/runs/49726416433): strict Release, both sanitizer jobs and aggregate report failed; storage witness passed. | [T7.4 handoff at candidate](https://github.com/obuhow/MyAndroidDAW/blob/60c5a1de6d9b64439ef93635f3b989ca7b7560be/docs/handoff/HANDOFF-T7.4.md) records architect acceptance as pending in its task status. Coordinate the resource ledger and pin lifetime changes with T7.4. |
| `13774999637e987f77dff6ffd01469170d20e8ec` | [Mandatory CI 49728573353](https://github.com/obuhow/MyAndroidDAW/actions/runs/49728573353): 5/5, including Kotlin tests. | [T8 handoff at candidate](https://github.com/obuhow/MyAndroidDAW/blob/13774999637e987f77dff6ffd01469170d20e8ec/docs/handoff/HANDOFF-M5-T8.md) records a candidate pending verification; no architect acceptance found. Coordinate the authored model, persistence, history and UI with T8. |

The two candidates are separate children of the accepted base. Their worktrees, task records and handoffs were preserved. The shared T7 status continues to describe its own work. T8.1a status lives in [`docs/tasks/M5-T8.1A/STATUS.json`](../tasks/M5-T8.1A/STATUS.json).

## Owner decisions supplied in the task

- TrackGlobal JI uses valid revision-matched Bass, then valid Key tonic; without either there is no JI correction. Absent legacy JI fields resolve to ET.
- Fusion smoothing is linear over 100 ms; slew is 40 cents/s; Ghost sustain is at least 150 ms.
- Bass protection only gates vocal-driven processing. Breath follows Riff duck. The Breath group controls Breath Groove, Tremolo and MicroDetune; Glue is independent.
- VoiceProfile selection uses Section override before session Manual/Auto. Auto is unavailable without calibration.
- Portable M3 EQ/Sends use role-scoped mapping.
- Reverse Auto-Tune uses actual vocal pitch as reference and tunes eligible keyboard material; vocal PCM stays unchanged. Full TrackGlobal JI math, Fusion/Friction DSP, Slew and complete Ghost Harmony remain T8.1b scope, except for essential interfaces.

The authoritative ADR still needs to be supplied before it can be updated.

## Implementation checkpoint to resume after design review

1. Reconcile the approved payload and ownership boundaries with Specs 015–021, project/preset compatibility requirements, and T7.4/T8. Establish exact authored fields, their supported effective values, and their preparation/RT/export projections in the traceability matrix.
2. Extend `StudioSession.updateM5Configuration` and the native configuration entry point together. Validate project/session identity, versions, source/settings revisions and the entire M4/M5 candidate before mutation. Stage M4 and M5 as one configuration. Return an acknowledgement with revision, identity and effective values, or a structured rejection. Preserve Ready, transport, history and export ownership on rejection, and preserve prepared resources on no-op.
3. Drive preparation admission and execution from the same immutable capture. Keep dependencies independent from musical enables. Publish at the existing stopped boundary or through accepted fixed-topology ramps, preserving complete Policy C fallback, SPSC ownership and the export authorization and pin lifetime contracts.
4. Wire project replacement and Undo/Redo through the same acknowledgement. Add the production-path cases specified in the task and an audible non-neutral RT witness. For MicroTuner, verify vocal PCM and keyboard source identity without replacing the accepted T2 renderer.
5. Run bounded local verification under `RESOURCE-GUARD-02`, push the implementation, and bind all five CI gates to the exact implementation SHA. Record those results without independent acceptance.

The [vertical witness preflight](../reports/M5-T8.1A-VERTICAL-FEATURE-WITNESS.md) records the existing production gaps. No transaction, DSP behavior, or regression test changed in this documentation checkpoint.
