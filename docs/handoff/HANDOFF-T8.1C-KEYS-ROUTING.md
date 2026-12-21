# M5-T8.1c — Production Keys Bass/Riff Routing

## Candidate

- Branch: `feat/m5-t81c-keys-tail`
- Implementation candidate: `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6`
- Exact-SHA CI: [run 50920213287](https://github.com/obuhow/MyAndroidDAW/actions/runs/50920213287)
- CI result: 5/5 jobs passed (`clang-format`, Release, ASan/UBSan, TSan, Android debug APK/Kotlin)

This handoff records the production routing checkpoint after the accepted
exact-SHA CI run. The independent acceptance below authorizes advancement of
`feat/m5-adaptive-acoustics` to the exact candidate SHA.

## Delivered

- `TrackUi.m5KeysRole` persists an explicit `Riff` or `Bass` role for Keys
  tracks; legacy projects default to `Riff`.
- The role propagates through ProjectStore, StudioSession, JNI restore/update,
  native track state, preparation capture, Live `SignalPathTrack`, and Export
  `MixdownTrackSpec`.
- Non-Keys tracks canonicalize the stored role to `Riff` for routing and
  identity purposes. Mixed clip semantics and factory recipes are unchanged.
- Keys role edits participate in source identity and invalidate the active M5
  preparation before a replacement is admitted.

## Evidence

The production parity suite includes:

- `KeysBassAndRiffRolesMatchLiveAndExportRouting`
- `KeysRoleEditRepreparesAndKeepsExportPin`

The lifecycle witness verifies that a role edit changes `sourceRevision`,
preparation generation, and routing identities; the replacement Live output
matches the replacement Export output; and an Export request captured before
the edit remains reproducible with its original M5 snapshot and track specs.

The complete `AudioEngineM5ProductionParity.*` suite passed `16/16` in local
Release and ASan/UBSan runs. The exact-SHA CI run additionally passed the full
Release, ASan/UBSan, TSan, formatting, and Android/Kotlin gates.

## Explicit Boundaries

- A Keys wet preparation requires an effective Riff input. A project containing
  only Keys Bass clips is not made eligible by this checkpoint merely because
  the wet stream is enabled.
- Mixed clip routing remains outside this checkpoint. No global `defaultRole`
  behavior was introduced for Keys clips.
- Factory recipes, M4 bases, and legacy non-Keys routing remain unchanged.
- Integration advancement required independent architect acceptance / GO and
  used the accepted exact candidate SHA.

## Independent Acceptance

**Decision: GO**

- Accepted implementation SHA: `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6`
- Integration branch: `feat/m5-adaptive-acoustics`
- Integration branch was fast-forwarded from `d3a75d80eeedfe2ead5d53d2c6358f7ebca7d234`
  to the accepted SHA.
- Exact-SHA integration CI: [run 50920213287](https://github.com/obuhow/MyAndroidDAW/actions/runs/50920213287), 5/5 jobs passed.
- Independent standards review: GO.
- Independent spec review: GO.
- Independent architect acceptance: GO; no blocking findings.

The accepted checkpoint is limited to authored Keys routing and
vocal-conditioned Bass protection. Mixed-clip routing, global `defaultRole`,
Android/HIL device validation, and previously documented broader M5
transport/callback-ordering risks remain deferred and do not block this
checkpoint.
