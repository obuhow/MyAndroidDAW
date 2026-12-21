# M5-T8.1c — Production Keys Bass/Riff Routing

## Candidate

- Branch: `feat/m5-t81c-keys-tail`
- Implementation candidate: `f17c6b60a5de1146f59672cc2b5b6466b59e66c5`
- Exact-SHA CI: [run 50861213570](https://github.com/obuhow/MyAndroidDAW/actions/runs/50861213570)
- CI result: 5/5 jobs passed (`clang-format`, Release, ASan/UBSan, TSan, Android debug APK/Kotlin)

This handoff records the production routing checkpoint after the exact-SHA CI
run. It does not authorize advancement of `feat/m5-adaptive-acoustics`.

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
- Integration advancement requires independent architect acceptance / GO and
  must use the accepted exact candidate SHA.

## Next Gate

Independent acceptance should review this handoff and the exact-SHA CI run,
then explicitly approve or reject integration advancement. Until that GO, keep
`feat/m5-adaptive-acoustics` unchanged.
