# Spec 018 — M5 Harmonic Returns

**Revision M5-T4-R1.** The adjacent-semitone correction in §4.2 is
architect-approved. The single-biquad transfer function, Q range,
detector criteria and other thresholds remain in force.

## 1. Scope and dependencies

- Base: accepted M5-T3-R1, `2ff48f5de61031dfc98442d7dffa0be74e11230a`.
- Parent requirements: [M5 Adaptive Acoustics](../M5_ADAPTIVE_ACOUSTICS.md),
  [architecture](../ARCHITECTURE.md) §2.3 and §6.6, and
  [PRD](../PRD.md) FR-M5-03 / FR-M5-05.
- Dependencies: [Spec 015](015-m5-control-and-analysis.md),
  [Spec 016](016-m5-microtuner-and-pdc.md), and [Spec 017](017-m5-timbral-mirror.md).
- Two isolated wet returns in `core-dsp`: stereo vocal excitation to the
  Keys resonator return; vocal pitch, envelope and harmonic context to the
  centered Ghost return. If used later, both consume pre-return control
  and neither feeds back into it. The source PCM is read-only.
- No production routing, microphone monitoring, schema or MIDI event
  integration. Snapshot publication, ownership, reclamation and
  Live/Offline integration belong to T7. Piano and synthesizer validation
  is a later HIL gate.

## 2. Harmonic context contract and timeline

Use `dsp::m5::ActiveNote` (`midiNote`, `confidence`, `startSample`,
`endSample`) and `Scale` from `M5Control.h`. Do not alter `ModulationFrame`.
The new harmonic frame carries `frameIndex`, `revision`, up to eight
`activeNotes`, `activeNoteCount`, `bassMidiNote`, `keyRoot`, `scale`, and
`validFlags` with the meanings of `ModulationFrame::ValidActiveNotes`,
`ValidBass`, and `ValidKey`. A flag is authoritative. Absent or ambiguous
observations are invalid, with zero notes, bass MIDI −1 or `Scale::Unknown`
as appropriate. Key is known only from explicit metadata, with root 0–11
and Major or natural Minor. Confidence is finite in [0,1], an engineering
reliability score. `startSample` records effective acquisition (no
backdating); explicit fixtures may provide a known exclusive `endSample`.
An analysis frame can attest to its own hop of validity but does not
predict a release; its note end is the exclusive end of the hop or source
range, whichever is earlier.

Analysis input is one project-aligned mono Keys span and an optional
independent, equally long mono Bass span. The first supported configuration
is 48 kHz, 8192 samples per window and 512 per hop. For source start `s`
and exclusive end `e`, the effective frame times are `t=s+8192+k*512` with
`t<e`. Each reads exactly `[t-8192,t)`. No partial startup or padded
ending frames. A window ending exactly at `e` would have no applicable
sample and is omitted. Existing T1 analyzer and reader conventions are
unchanged.

The non-RT timeline builder validates fixed spacing, timestamps, note
fields, capacities, revision, supported geometry and checked range
arithmetic. It supports explicit frame fixtures with the same validation.
Readers hold a non-owning reference to immutable storage and an expected
revision. A lookup is `floor((p-s-8192)/512)` for an applicable project
sample `p`. It returns only the current or earlier frame, with invalid
neutral on startup, outside `[s,e)`, on revision mismatch or on
uninitialized revision 0. No interpolation or lifetime operations.

Use a 64 MiB ceiling for frame storage (caller may lower it). Reject
capacity overflow before allocating; do not truncate. At a 224-byte
frame layout (to be verified with `sizeof`), the steady storage rate is
`48,000/512 * 60 * 224 = 1,260,000` bytes/minute (1.20 MiB/min,
excluding fixed metadata). From start of an exact one-minute source,
there are 5,609 applicable frames. Scratch is independent of project
duration. Revision covers input PCM, alignment, geometry, metadata and
algorithm version; callers must issue a new revision when they change.

## 3. Non-RT Keys and Bass analyzer

The following detector is specified for verification on the §7 fixtures.
Its transcription accuracy is unverified.

1. Replace nonfinite samples with zero in window scratch. Subtract the
   unweighted window mean. Compute RMS of the mean-removed samples; if
   below `1e-3`, there are no Keys candidates. Compute a 32,768-point DFT
   of the windowed scratch followed by zeros, with the symmetric Hann
   `w[n]=0.5-0.5*cos(2*pi*n/8191)`. The one-sided magnitude is
   `M[k]=2*abs(X[k])/sum(w)` for `1<=k<16384`. Ignore DC and Nyquist.
2. Search positive bins between 60 Hz and 14 kHz. A local maximum is
   `M[k]>M[k-1] && M[k]>=M[k+1]`. Estimate frequency and magnitude using
   a three-bin log-parabola: with `l_i=ln(max(M[k+i],1e-20))`,
   `d=clamp((l_-1-l_+1)/(2*(l_-1-2*l_0+l_+1)),-0.5,0.5)`,
   `f=(k+d)*Fs/32768` and `A=exp(l_0-(l_-1-l_+1)*d/4)`.
   Require `A>=F=max(0.0015,0.015*max(M),8*median(M_search))`.
   Keep up to 256 peaks ordered by decreasing `A`, then increasing `f`.
   If the credible peak count exceeds the budget, mark Keys ambiguous.
   Two adjacent credible maxima closer than the Hann first-null
   offset `2*Fs/(N-1)` can be a split main lobe and are not independent
   evidence. Leave both out of candidate matching. This resolves the
   ambiguous close-note fixture without changing the spectral floor,
   score, confidence or timing rules.
3. Search MIDI 36–96 (`f_m=440*2^((m-69)/12)`). A candidate can seed its
   frequency from a peak divided by `h` for `h=1..6` if it lies within
   35 cents of `f_m`. For each seed `f`, match the strongest peak at each
   `h*f` within `max(2 Hz,0.008*h*f)` (lower frequency on equality);
   unmatched amplitudes `A_h` are zero. Exclude a direct fundamental whose
   peak is outside the 35-cent nominal band. For each seed compute
   `S(f)=Σ_(h=1..6) w_h*A_h` with
   `w=[1,0.65,0.5,0.4,0.3,0.25]`. Keep one eligible seed per note by
   largest score, then smallest detuning, then lower frequency.
4. Credible direct evidence requires `A_1>=F`. A missing fundamental
   requires at least three matched partials among `h=2..6` with `A_h>=2F`,
   including `h=2` and `h=3`, and `S>=6F`. Reliability is
   `clamp(S/(8F),0,1)` for direct evidence and
   `0.8*clamp(S/(8F),0,1)` for missing-fundamental evidence.
   Require reliability ≥0.5. Ambiguous evidence is not counted as
   recognition.
5. Sort at most 61 candidates by descending `S`, then direct evidence before
   missing, then ascending MIDI. A selected candidate claims its matched
   peak IDs. Discard candidates whose direct peak is already claimed and
   have fewer than two unclaimed matched upper partials at `A_h>=2F`.
   For missing fundamentals require the original credibility rule on
   unclaimed evidence alone. If a higher candidate would mask a lower,
   credible missing fundamental because its direct peak is one of that
   fundamental's matched peaks, prefer the lower candidate only when the
   lower candidate has all three required partials and the higher candidate
   has fewer than two independent upper partials. Apply this test before
   committing each claim. Independent peaks, including those of a resolved
   detuned octave pair, may support simultaneous fundamentals. Unresolved
   coincident harmonic peaks do not establish a second fundamental.
   Reject an ambiguous frame if more than eight independent candidates
   qualify.
6. Acquire a note on the third consecutive qualifying frame for the same
   MIDI value (1024 samples between first qualification and acquisition).
   Release on the third consecutive miss (same elapsed samples). A miss
   during acquisition clears pending evidence; a hit during release clears
   the miss count. Hold the last accepted confidence during the two-frame
   release grace. Emit ascending MIDI order. If held notes plus new
   acquisitions would exceed eight, emit invalid Keys for that frame.
   With in-range, sustained clearly resolved signal that qualifies at the
   first complete aligned window, acquisition is at sample 9216
   (192 ms) from start. From arbitrary onset a fully covered first window
   is available within `8192+511` samples. An ambiguity or low-signal
   frame with no credible peaks is never positive evidence.

Bass is valid only from a known explicit bass note or the independent
Bass PCM. In the latter case use MPM `PitchTracker` outside RT with
8192/512, min/max bounds at the ±0.5-semitone edges of MIDI 28–60,
confidence ≥`0.8f`, RMS ≥`1e-3`, and no median lookahead. Use streaming
windows on the worker and map each to the same end-exclusive timestamp,
independent of tracker timestamps. A result must be voiced, finite,
and round to MIDI 28–60. Acquire on three consecutive matching
results, release on three consecutive misses; while a different bass
is awaiting acquisition, the old bass is withdrawn. Do not infer
bass from arbitrarily low peaks in mixed Keys.

## 4. Sympathetic resonator

### 4.1 Transfer function and operating range

Prepare at 44.1 or 48 kHz. Default disabled, eight logical modes,
`Q=160`, −18 dB wet, 120 Hz excitation HPF, 30 ms attack T95,
400 ms release T60, 20 ms bypass. Ranges: 4–8 logical modes,
Q 80–300, −60 to −12 dB wet, MIDI 33–115 (55 Hz to about 6.27 kHz).
Reject nonfinite or unsupported configuration outside RT. Rebuilding
the coefficient bank is a non-RT operation at a stopped boundary.
Any later live publication must retain the coefficients for sounding
and retiring voices until they are inaudible.

Use double DF-I state per channel and mode. For `BW=f/Q`,
`r=exp(-pi*BW/Fs)`, `theta=2*pi*f/Fs`, `a1=-2*r*cos(theta)`,
`a2=r*r`, and `A(z)=1+a1*z^-1+a2*z^-2`, prepare
`k=abs(A(exp(j*theta)))/abs(1-exp(-j*2*theta))`. The transfer function is
`k*(1-z^-2)/A(z)`. It has DC/Nyquist zeros and poles `r*exp(±j*theta)`;
require strictly `0<r<1` with finite coefficients. Do not clamp `r` to
0.9995. The target-frequency gain is unity; measure peak and bandwidth
separately. Algorithmic signal-path latency is zero.

### 4.2 Adjacent-semitone rejection — corrected acceptance

At both `f*2^(±1/12)`, require rejection relative to the actual peak
of at least 19.3 dB for `80 ≤ Q < 88` and at least 20.0 dB for
`88 ≤ Q ≤ 300`. The original uniform ≥20 dB gate conflicted with
the transfer function at Q=80. Factoring the denominator gives the
exact magnitude:

```text
D(u) = (1-r)^2 + 4*r*sin(u/2)^2
|H(exp(j*w))| = 2*k*abs(sin(w)) / sqrt(D(w-theta)*D(w+theta))
```

Multiplying numerator and denominator by `exp(j*w)` yields an exact
global maximum where the real part of the denominator vanishes:

```text
w_peak = acos(2*r*cos(theta)/(1+r*r))
|H_peak| = 2*k/(1-r*r)
rejection_dB(w) = 10*log10(1 + (
  ((1+r*r)*cos(w)-2*r*cos(theta))/((1-r*r)*sin(w))
)^2)
```

At 48 kHz / 440 Hz / Q=80, the actual peak is 440.008585 Hz.
Rejection is **19.373419 dB below** and **19.368163 dB above**.
All twelve Q=80 acceptance rows miss 20 dB on both sides.
An independent factored-complex oracle and impulse-response PCM
measurement (fixture §7.2) agree within `1e-9` dB on semitone
rejection. The witness and matrix are in `build/m5-t4/modal-gate.cpp`
and `build/m5-t4/modal-response.csv`. These are measurements of the
specified isolated transfer function; they do not verify a production
implementation. The excitation HPF, envelopes, other modes, wet gain
and protection are excluded. `k` cancels in the rejection ratio.

The earlier integer-MIDI 33–115 sweep at both supported rates found
worst-side rejection of 19.307337 dB for Q=80 and 20.125944 dB for
Q=88. Changing gain normalization or envelope cannot alter the
small-signal modal rejection ratio. The R1 check includes fractional
Q and offsets out to ±50 cents around MIDI 33–115.

R1 witness: 128 measured PCM rows, with a maximum `3.11e-9` dB
error against the analytical response at the §7.2 points. The
deterministic sweep covers MIDI 32.50–115.50 in two-cent steps,
Q 80–300 in steps of 0.125 plus the representable value directly
below 88, at both sample rates. The minimum sampled rejections are
19.303169 dB for the lower-Q band and 20.121777 dB for the upper
band, both at 44.1 kHz and +50 cents on MIDI 115. A separate
monotonic-Q argument and sinc/sinhc frequency-interval bounds
put the respective conservative floors at 19.300823 and
20.119822 dB (with numerical padding; no directed rounding).
The finite sweep alone is not a continuous-domain bound.

### 4.3 Mode assignment, lifecycle and output

Generate MIDI offsets `(0,7,12,19)` with gains `(1,.6,.4,.25)` times
note confidence. Keep only prepared frequencies. Deduplicate MIDI modes,
retain the largest contribution and retain fundamental priority for a
mode supplied by any fundamental. Selection order is fundamental before
derived, higher confidence, lower harmonic rank, lower MIDI. Use fixed
candidate storage of 32 slots and select up to the configured limit.
Divide selected weights by `max(1,sum(weights))`.

Keep unchanged modes and their histories. Smooth their weight changes
on the attack trajectory. A removed mode receives no new excitation;
its weight decays with factor `exp(ln(0.001)/(Fs*0.400))` per sample
while the modal history decays independently. Attack factor is
`exp(ln(0.05)/(Fs*0.030))` towards target, starting from zero.
Retain eight active and up to eight retiring modes physically (16
states, each stereo). Clearing requires an envelope weight below
`1e-7` and negligible weighted state; an exhausted retirement bank
defers replacements and ramps held weights rather than overwriting
an audible slot. Retry only on a new control event or a slot becoming
available. Divide effective active and retiring weights together by
`max(1,sum(abs(weights)))` each sample.

Use a prepared 120 Hz Butterworth biquad HPF, independent stereo
histories, multiply by the normalized weights, and protect the wet
sum with `x/(1+abs(x))` before multiplying by `10^(wetGainDb/20)`.
Large inputs are compressed and acquire harmonics. Nonfinite input
samples become zero, denormal histories may be cleared below `1e-30`.
Initially disabled and settled bypass yield exact zero; runtime
bypass uses a reversible 20 ms phase and `p*p*(3-2*p)` multiplier,
while keeping control and histories in shadow. Reset is a safe
transport-boundary operation and clears state without allocation.

## 5. Ghost selector

- Input pitch fields: `validFlags & ValidPitch`, `voiced`, `freqHz`,
  `midiNote`, `centsDeviation`, `pitchConfidence`. MIDI is the nominal
  integer note, residual T1 cents is not a control trajectory. Require
  finite pitch data, positive frequency, representable MIDI and
  `pitchConfidence >= 0.8f` in the field's own precision, and a valid
  bass with matching revision.
- Sustain tracks `p-firstValidSample` for the same vocal note in
  continuous valid context. Fresh vocal observations have strictly
  successive declared effective timestamps and a bounded validity
  interval no longer than their declared hop. A hold is valid only
  inside that interval; repeated, expired or skipped observations
  cannot extend it. Reset sustain on a vocal note change,
  discontinuity, invalidity or revision change. First eligibility
  is at elapsed sample 7200 at 48 kHz, 6615 at 44.1 kHz. Bass changes
  require rescoring, not a new vocal sustain if context stayed valid.
- Enumerate original upward intervals `3,4,8,9` (only `3,4` when
  sixths are off). Octave-fold candidates into MIDI 48–84, possibly
  below the original register. Reject a duplicate vocal pitch class.
  For bass-relative `i=positiveModulo(candidate-bass,12)`, hard
  reject `1,6,11`. The bass score is
  `[0.5, reject, 0, 2, 2, 0.5, reject, 1, 2, 2, 0, reject]`.
  Add +1.2 for thirds or +1 for sixths, and subtract 1 at `i=0,7`.
  For a known key add +2 for diatonic pitch classes (major
  `{0,2,4,5,7,9,11}`, natural minor `{0,2,3,5,7,8,10}` relative to
  root). A non-diatonic candidate is scored −3 for key fit and rejected
  regardless of total score. Unknown key adds zero. Require score ≥2.
  Break ties by lower original interval then lower folded MIDI.
- Retain a previously eligible note when vocal and bass did not change
  and it is within 0.5 of the best eligible score. On validity or
  revision loss release the voice and forget the prior candidate.
- ET uses the selected folded MIDI frequency. For optional JI, use the
  nominal vocal pitch times `6/5,5/4,8/5,5/3`, respectively, with
  the same octave fold. Equivalently use folded ET and add
  `1200*log2(ratio)-100*originalInterval` cents. Add the finite
  accepted `MicroTunerControl::filteredResidual()` only when an
  upstream snapshot confirms `acquired()` and `validPitch()` for
  the same revision and stable nominal note. Do not use the raw
  `centsDeviation` or the follow-scaled command. Otherwise add zero.
  Clamp the total to ±50 cents. Preparation computes the constants,
  MIDI frequencies and linear-interpolated cents-ratio table.

## 6. Ghost synthesizer and RT contract

Defaults: disabled, −27 dB level (−30 through −24), sustain 150 ms,
attack T95 150 ms, release T60 600 ms (400 through 800), 200 Hz HPF,
3000 Hz LPF, sixths on, ET. Both sample rates as in §4. Level is
`10^(levelDb/20)` relative to valid bounded vocal envelope [0,1],
not a specified RMS ratio to a vocal recording. Use prepared
Butterworth HPF and LPF sections and a single wet sample copied to
both channels.

At least 4096 entries in a prepared sine table, wrapping phase with
linear interpolation. Fixed phase increment per sample for unchanged
target, with phase maintained through pitch or amplitude updates.
Add harmonics at `1,0.35,0.15`, divide by 1.5 and omit a harmonic if
its frequency exceeds `0.45*Fs`. No vibrato or noise generation.
One active and one retiring oscillator; a pending selection can start
only when a silent slot is available. Release from current amplitude,
keeping phase; zero-amplitude new oscillator may start at phase zero.
Use the attack and release factors of §4.3 with Ghost durations.
In absence of validity, do not attack; release from prior amplitude.
Finalize inaudible state below `1e-7` including filtered tail, then
output exactly zero.

To bound filtered overshoot and overlap without hard clipping,
normalize envelopes by `max(1,sum(envelopes))` and use the monotone
smooth curve `x/(1+x^8)^(1/8)` or an equivalently bounded prepared
lookup; the fractional power is non-RT preparation only. The curve
is near-linear at nominal levels. Multiply by the configured level
and a reversible smoothstep bypass ramp as in §4.3. The absolute
wet ceiling at −24 dB is `0.0630957344` (at lower settings use the
corresponding ceiling). No signal-path delay.

After preparation, render and bounded updates must do no allocation
or free, waiting, locks, I/O, syscalls, JNI, logging, FFT, runtime
filter design, runtime trigonometric/exponential/logarithmic functions
or ownership operations. Use fixed capacities, bounded loops, and
non-owning timeline reads. Reset clears audio and cached control at
a transport boundary. Process absolute control events before their
first affected sample, including during bypass, independently of
callback size.

The caller applies timeline frame or neutral events before their
effective sample. The resonator consumes a frame synchronously,
including an explicit neutral event at the end of the source. The
selector accepts independent vocal and harmonic observations with
exclusive validity endpoints at most 512 samples after their
timestamps and returns a `GhostCommand` per sample. The synth
consumes commands with the current revision, preserving the old
oscillator only as a release tail. These are isolated entry points;
T7 owns the event scheduler and lifetime protocol.

## 7. Pre-evaluation fixtures and acceptance

### 7.1 Harmonic analysis

At 48 kHz use one-second fixtures from project sample zero unless
specified. A listed `(m,A,[h...],c)` note is the sum of
`A*h[j]*sin(2*pi*(j+1)*440*2^((m-69+c/100)/12)*n/48000)`.
Unlisted harmonics are zero; default shape `[1]`, detuning 0.
Score hard note-set precision/recall and false positives against the
listed fundamentals after acquisition; invalid/ambiguous outputs do
not count as true positives. Report first-acquired timestamp and
first frame without a released note.

| Fixture | Keys / Bass input and expected evidence |
| --- | --- |
| Silence, noise | zero; separately white noise `0.02*(2*s/4294967295-1)` using unsigned `s=1664525*s+1013904223`, seed `0xC0FFEE`. No notes or bass. |
| Single notes | One at a time: MIDI 36, 57, 69, 84, 96, each `A=.2`. |
| Triads | 60/64/67 and 60/63/67, all `A=.12`, independent fixtures. |
| Open fifth | 48/55, both `A=.14`. |
| Independent bass | Keys 60/64/67 at `.12`; separate Bass 36 at `.25`. Repeat absent Bass, then with noise as Bass instead. |
| Octaves | 69 at `.16` and 81 at `.12`, upper at +30 cents; independent resolved fundamentals. Repeat co-tuned as ambiguous (can be a single note plus its second harmonic); no credit for guessing an upper note. |
| Harmonic rich | 48, `A=.2`, shape `[1,.8,.5,.35,.25,.15]`. No duplicates. |
| Missing fundamental | 48, `A=.2`, shape `[0,1,.8,.62,.48,.35]`. |
| Close notes | 69/70 at `.14`. Also 36/37 at `.14` as a deliberately unresolved pair; no credit for ambiguous recognition. |
| Detuned | 60 at −27 cents and 64 at +24 cents, both `.12`. |
| Unequal | 60/64/67 amplitudes `.3/.026/.09`. |
| Onset/release | 96,000 samples; MIDI 60 at `.2` only for `12000<=n<48000`; expect acquisition by `12000+8192+511+1024` and release by `48000+8192+511+1024`. No startup candidate. |
| Nonfinite | Clean 69 at `.2`; replace samples 137 and 9000 with NaN and +Inf. Compare field-by-field with a zero-substituted control. |
| Future PCM | Replace all samples from `t=16384` onward with noise; context through effective `t` must be identical. |
| Revision/geometry | Start 1000, revision 21, same notes; test reader with revision 22, startup sample 9191, first effective sample 9192, exact hop and exclusive source end; also insufficient budget, non-fixed hops and revision 0. |

Clear sustained fixtures must achieve precision=recall=1 with no
false harmonic duplicates at steady state. The early acquisition
bound at onset is 9727 samples for sustained identifiable input using
complete post-onset windows. No real-world transcription accuracy
is implied. Record analysis throughput and peak scratch and frame
storage separately.

### 7.2 Modal response and transitions

- Matrix: isolated 55, 110, 220, 440, 880, 1760 Hz for Q 80, 160, 300
  at both sample rates. Generate a unit impulse directly into the
  unprotected modal section with full weight and no excitation HPF.
  Independently compute the complex response with factored poles,
  search for the peak, and locate its −3.01029996 dB crossings.
  Record PCM for `ceil(26/-ln(r))` samples; use complex sinusoidal
  projections. Measure the PCM peak via a local quadratic fit
  at oracle peak ±`(f/Q)/256`; independently bisect PCM half-power
  crossings on each side. Both semitone test frequencies are
  relative to the configured MIDI mode. Response gates: peak
  error ≤1%, Q error ≤10%, target gain within ±0.5 dB, each
  semitone meeting the applicable §4.2 threshold, stable finite
  poles. Require PCM-versus-analytical response within 0.05 dB at
  the target, actual peak, both half-power points, and both adjacent
  semitones. Measure the free modal decay independently against
  `tau=Q/(pi*f)`; it is separate from the note-off envelope T60.
- Excitation/return: 55 Hz at Q=300, 10 s at amplitude .5 then
  10 s of silence. Compare the weighted onset, decay and peak to
  double reference; check that silence cannot grow into a tail, and
  that a left-only input gives a right-zero output. With 440 Hz
  steady, measure pre/post-protection fundamental and harmonic
  amplitudes at input amplitudes .001, .1 and 1. Report distortion
  and gain effect. Verify exact initial disabled and bypassed
  wet zero; common wet ceiling at every sample.
- Transition fixture at 48 kHz: two seconds of
  `0.2*sin(2*pi*220*n/Fs)+0.1*sin(2*pi*440*n/Fs)` left, opposite
  sign right, then two seconds of silence. Supply eight confidence-1
  fundamentals `{45+i}` for `i=0..7`, switch to `{57+i}` at 24000,
  `{69+i}` at 24064, and alternate these banks and the empty bank
  every 512 samples from 24576. Repeat with ramps toggled every
  4800 samples. Compare to a reference that separately integrates
  each fixed mode, applies sample-indexed attack and release weights
  including deferred reuse, and then protection. Measure peak
  residual ≤.001 (−60 dBFS); legitimate ringing is in the reference.
  Separately measure the first release-envelope crossing at
  `0.001*startWeight` (400 ms ±20%), excluding modal decay. Exercise
  unchanged notes, duplicate partials, maximum capacity, and reset.

### 7.3 Ghost scoring, pitch and transitions

- Independently enumerate vocal MIDI 36–96, bass MIDI 28–60,
  unknown and all 12 roots of each supported scale, and sixths
  enabled/disabled. Validate every enumerated candidate score,
  interval selection, hard rejects, diatonic rejects, no-candidate
  results, folding and exact ties. For hysteresis keep bass and
  vocal fixed while changing known/unknown or root/scale; use
  pairs with an eligible previous score within .5 and outside
  .5, plus a newly rejected previous candidate. Compare to the
  exact score rule, then step vocal and bass separately.
- Use valid pitch at `0.8f`, one float ULP below, NaN/Inf in
  each pitch scalar, missing bass, invalid pitch, duplicated
  timestamp, skipped update and mismatched revision. At each
  sample rate use observations spaced every 512 from sample 0;
  check the immediately preceding sample and exact sustain
  threshold. Include events ending before the threshold and
  changes exactly there. Check old ghosts cannot survive
  revision invalidation as valid selections.
- For each of `3,4,8,9`, measure ET and JI pitch over the last
  second of a two-second recording at each supported sample rate,
  using envelope 1, tuning-center residuals 0 and +17 cents,
  at a folded target and unfolded target. Compare to independent
  sinusoidal fit and exact ratios: ≤0.5 cents. Test correction
  clamp with ±50-cent residuals and zero residual fallback.
  In steady oscillator fixtures at minimum/maximum folded MIDI
  and correction ±50 cents, exclude the three intended
  harmonics and use a sinusoidal residual measured under a Hann
  window; alias components must be below −80 dBFS.
- Exercise repeated centered transitions between folded MIDI
  60 and 72, then 84, with envelope .6 and selection events at
  samples `0,24000,24064,24128,48000,96000` at 48 kHz
  (`60,72,84,60,72,invalid` after sustain eligibility). Use direct
  sine generation, prepared filter equations evaluated independently,
  exact attack/release trajectories, and independent slot scheduling
  in the reference. Preserve legitimate oscillator waveform and
  intentional envelopes in that reference. Maximum residual ≤.001.
  Check phase continuity on unchanged-note control, distinct
  release configurations 400/600/800 ms, 150 ms T95 ±20%, T60 ±20%,
  silence, stereo identity, configured wet ceiling, reset and
  exact zero after completed release or bypass.

### 7.4 RT, reproducibility and performance

Compare partitions `1,64,128,256,511,512,1024,4096` and irregular
repeating `17,509,2,1021,64,4093` with identical absolute events in
the combined fixture. Assert selected notes, voice slots, envelope
weights, oscillator phase, PCM and final state, and reset/restart.
Require bitwise equality in identical arithmetic order; any justified
different order must remain within 2e-6. Assert zero algorithmic latency
and verify no dry buffer mutation.

Use calibrated allocation/free counters with deliberate alloc/free
controls, including C++ aligned and sized paths and observable C
allocation paths; audit reachable sources for uncovered APIs. Cover
all public RT paths, including capacity, control, reset and bypass.
Negative controls for numerical harnesses alter frequency by +2%,
Q by −20%, weight gain by ×2, a selector result to an ineligible
pitch, sustain by one sample, JI to ET, expected revision to a
mismatched one, and bypass to nonzero wet.

In host Release, measure mean, p95, p99 and max at 128/256/512
frames for eight active modes, eight active plus eight retiring,
two Ghost oscillators, and combined returns. Report prepared bytes
and measured peak voice counts, plus analyzer throughput and peak
memory. These timings do not establish Android headroom.

## 8. Verification and publication

One heavy operation at a time under RESOURCE-GUARD-02; R1 evidence
under `build/m5-t4-r1/`, with the original diagnostic retained in
`build/m5-t4/`. Run targeted numerical gates before
the strict Release/ASan+UBSan/TSan matrix. Preserve all 506 accepted
registrations. Each suite needs a fresh manifest and JUnit XML.
Commit and push only after mandatory local gates pass, then verify
exact-SHA CI and artifacts.
