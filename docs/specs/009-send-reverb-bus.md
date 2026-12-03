# Spec 009 — Send FX Bus: Stereo Algorithmic Reverb

Status: implemented
Branch: `feat/009-send-reverb-bus`

## Goal

Add a single global send FX bus with a stereo algorithmic reverb (Freeverb topology)
to the DAW: per-track post-fader send levels, a master reverb return, Mixer UI,
Undo/Redo, JSON persistence and WAV export with a reverb tail — bit-identical
to the real-time engine path.

## DSP: `dsp::StereoReverb` (core-dsp)

- Freeverb topology: 8 comb filters + 4 allpass filters per channel,
  +23 sample stereo spread at 44.1 kHz; all lengths scaled by `sampleRate / 44100`.
- POD parameter struct, clamped:

```cpp
struct ReverbParams {
    bool  enabled    = false;
    float roomSize   = 0.55f;  // 0..1
    float damping    = 0.45f;  // 0..1
    float width      = 1.0f;   // 0..1 (stereo image)
    float returnGain = 0.50f;  // 0..1.5 (master return level)
};
```

- API: `prepare(double sampleRate)` (allocates all delay buffers — the only
  allocation, before the audio starts), `reset() noexcept`,
  `setParams(const ReverbParams&) noexcept`, `params()`,
  `processWetStereoInPlace(float*, size_t) noexcept` — 100 % wet processing of a
  stereo-interleaved send buffer; the return gain and width cross-blend are applied
  inside, and the buffer is zeroed when the reverb is disabled.
- Feedback is capped at ≤ 0.96; denormals (< 1e-20f) are flushed to zero.

## Engine / export parity (post-fader send bus)

Chain order in both `AudioEngine::onAudioReady` and `OfflineMixdown::exportMixToWav`:

```
clips → ChannelEq → dry mix (post-fader send tapped here)
                 → StereoReverb (wet, 100 %)
                 → wet · masterGain added to dry
                 → MasterLimiter → (engine only: Metronome → clamp)
```

- The send is post-fader: track Gain/Pan (equal-power, same
  `computePanGains` formulas), Mute/Solo and the "recording track is silent"
  skip all apply to the send exactly as to the dry path. The send is tapped
  before the master gain; the wet return is multiplied by the master gain.
- Old `project.json` without `reverbSend` / `masterReverb` loads with the
  reverb off (optDouble / optJSONObject).

## WAV export tail

If the reverb is enabled and any track send > 0, rendering continues past
`maxFrames` until the tail peak drops below −72 dBFS or a +3.0 s cap is hit.
Tail frames count toward `framesWritten` and `peakLinear`.

## JNI / engine

- `setTrackReverbSend(index, send)` (0..1, post-fader).
- `setMasterReverbParams(enabled, roomSize, damping, width, returnGain)`.
- `nativeExportMixToWav` extended with an optional `reverbSends: FloatArray`
  plus the 5 reverb parameters.
- All new engine state is lock-free atomics; buffers are allocated in
  `prepare(sampleRate)`; `sendReverb_.reset()` on `fxResetRequested_`
  (stop / rewind / seek / project switch).
- RT invariant: `onAudioReady` performs no allocation, mutex, I/O or JNI.

## UI (MixerScreen)

- Per-track `Rev` slider (`testTag "track_reverb_send_$index"`), 0–100 %,
  double-tap resets to 0 %, one UndoRedoManager step per drag.
- Master `Rev` button (`testTag "master_reverb_button"`, highlighted `#8AB4F8`
  when on) next to `Lim`, opening `MasterReverbDialog`:
  presets Vocal Plate (0.52/0.35/0.90/0.45), Small Room (0.30/0.60/0.75/0.35),
  Hall (0.80/0.40/1.00/0.55); sliders Room / Damping / Width (0–100 %) and
  Return (0–150 %); Reset button. Sliders follow the Spec 008 gesture contract
  (`pointerInput(Unit)` + `rememberUpdatedState` + `change.consume()`).

## Persistence

- Per track: `reverbSend` (0..1).
- Root: `masterReverb { enabled, roomSize, damping, width, returnGain }`.
- All Undo/Redo aware like the Spec 008 FX state.

## Acceptance

- New `core-dsp/tests/StereoReverbTest.cpp`: bypass, tail decay vs room size,
  damping, width mono/stereo behaviour, reset cleanliness (no NaN/Inf/denormals).
- Extended `OfflineMixdownTest.cpp`: send bus mixes wet, tail rendering,
  disabled-reverb bit-exact parity with Spec 008 output.
