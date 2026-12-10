# Spec 020 — M5 Keys Routing and Tail

Status: implementation specification for the isolated M5-T6 package.

## Scope

Add reusable `core-dsp` APIs for Keys clip role routing, isolated Keys wet returns,
sample-indexed tail control, offline tail rendering, and immutable rendered wet PCM
with a bounded real-time reader. These APIs remain opt-in and are not connected to
`SignalPath`, `AudioEngine`, `OfflineMixdown`, JNI, Kotlin/Compose, or project schema.
The accepted T1–T5 behavior and algorithms remain unchanged.

## Keys clip roles and routing

Each input descriptor identifies a clip role (`Riff` by default, or `Bass`), a
trimmed interleaved PCM view, its absolute timeline start, and its mix parameters.
`Raw` inputs may be mono or stereo; `Mixer` applies gain and equal-power pan once.
`PostInsert` inputs must be stereo; gain and pan have already been applied. Both
honor `Mixer` mute/solo priority: when any track is soloed, only soloed clips are
eligible, including a clip that is both muted and soloed. The caller supplies
project-wide solo state when clips outside the provided span are soloed.

Overlapping clips sum into their respective role buses in input order; the
unified Keys bus is the samplewise sum of those buses. `KeysRiffPolicy` applies
a block gain of `10^(vocalCutDb × vocalEnvelope / 20)` to Riff only and preserves
the routed Bass bus. `vocalCutDb` is in [−12, 0] dB, default 0. The gain is unity
without a revision-matched `ValidEnvelope` value in [0, 1]. Role selection is
explicit clip metadata. Callers can run additional adaptive processing on the
Riff bus separately.

Preparation allocates scratch for up to 4096 frames; each block accepts up to
256 descriptors. Raw gain must be finite and nonnegative; pan must be finite
and in [−1, 1]. Configuration, range, and alias failures leave outputs untouched.
Nonfinite PCM is treated as silence.

## Isolated Keys wet routing

Keys wet routing resolves mutually exclusive `Off`, `Stereo`, and `Smart`
modes with `effectiveReverbMode`, including legacy Stereo parameters and style
bypass. A Smart selection requires its inner reverb enabled to preserve wet-only
output. A disabled tail or style bypass returns the isolated ordinary wet
signal for A/B comparison. Off opens no new generation. Vocal PCM is an
optional detector input to Smart and cannot reach the wet send.

At a scheduled snapshot replacement or an observed change between valid Bass
MIDI notes from `HarmonicContextTimeline`, the new generation receives Keys
send from that sample and the previous generation receives silence, rings out
with its prior configuration and held pitch command, and fades. Unknown bass
does not erase the previous valid MIDI note. A snapshot and a bass change at
the same sample create one transition. At most four generations may overlap;
a transition exceeding the limit fails atomically. Each generation renders
independently with fresh DSP state; overlapping PCM is summed in start order.
Logical overlap does not require multiple complete PCM buffers or FFT states
in memory at once.

## KeysTailControl

Tail control consumes an immutable modulation timeline and emits a
deterministic pitch command indexed by project sample. It reuses the
accepted T2 `MicroTunerControl` pitch-residual acquisition, 15-sample median,
0.5 Hz low-pass at the corresponding control rate, 20 ms audio-rate smoothing,
and ±50-cent internal command limit. `followAmount01` is applied after that
accepted processing and the result is constrained to `maxShiftCents`.

Defaults are `followAmount01=0.8`, `maxShiftCents=30`, `returnLevelDb=-6`,
`tailHpfHz=250`, `tailLpfHz=6000`, `holdMs=400`, and `releaseMs=120`.
Valid ranges are follow 0–1, maximum shift 0–50 cents, return level −24–0 dB,
HPF 120–500 Hz, LPF 3000–12000 Hz, hold 100–1500 ms, and release 30–400 ms.
Invalid values and unsupported rates are rejected as a whole; they are never
silently clamped. Supported sample rates are 44.1 and 48 kHz. Valid pitch tracking
refreshes the held target. On loss of valid tracking, hold the last target for
`holdMs`, then exponentially release it with the configured time to 5% (T95),
snapping to zero once the absolute residual is at most 1e-4 cents. Control history
is replayed from sample zero so a fresh cursor started at a nonzero project
position has the same history as a cursor advanced one sample at a time. Both
accepted timelines retain their 48 kHz analysis coordinates: a boundary at
analysis sample `n` first applies at project sample `ceil(n × sampleRate / 48000)`.
The T2 smoother ticks in 48 kHz time; hold, release and fade durations use
project samples.

## Tail renderer and immutable PCM

The non-real-time renderer processes each generation through its selected wet
reverb, then its configured second-order Butterworth HPF and LPF, then the
accepted T2 `PitchShiftKernel` at aligned PCM length. Zero pitch command is an
exact no-shift path. `returnLevelDb` scales only the enabled tail. Retirement
uses `0.5 × (1 + cos(π × elapsedFrames / releaseFrames))`; weights at or below
1e-7 are zero. The tail adds no dry delay and has no dry PDC entry. Render bounds
are explicit and exclusive at the end; source PCM is zero padded, and reverb
history begins at the requested start.

`Ready` has a complete immutable timeline; `Missing` means required input is
absent; `Stale` means supplied analysis or detector inputs do not match the
request's presence/revision; `Cancelled` and `Failed` carry no partial PCM.
Cancellation is checked per control/PCM block, at generation boundaries, and
inside the accepted kernel. Identity covers Keys PCM, optional duck key,
modulation, harmonic context, settings, sample rate, range and algorithm
version. Callers must change source/settings revisions when their corresponding
inputs change, and keep borrowed input stable until the render finishes.

The Keys tail path has a 64 MiB PCM storage budget and a 128 MiB working-memory
budget including published PCM. Preflight accounts for the largest potentially
shifted generation (two input and two output float channels) and reserves 4 MiB
for fixed DSP workspace. Oversize requests are rejected before PCM allocation.
The immutable
`RenderedWetTimeline` exposes a non-owning, `noexcept` reader. Reads are bounded to
4096 frames per call, perform no allocation, locking, I/O, JNI, FFT, system calls,
or ownership changes. A partial intersection is zero padded; a disjoint read,
missing timeline, or stale identity yields silence. A malformed or oversized
destination is rejected without touching it. Storage lifetime is owned outside
the audio callback and must cover every read.

## Build and compatibility

The implementation is isolated under `core-dsp/include/dsp/m5` and
`core-dsp/src/m5`, with tests in the existing core-dsp test structure. It uses
strict C++20 and builds with `-Wall -Wextra -Wpedantic -Werror` on Linux x86_64
and Android NDK 27.0.12077973 for arm64-v8a and x86_64. No external DSP
dependencies are introduced. All 558 existing T5 CTest registrations remain
present; new tests are additive.
