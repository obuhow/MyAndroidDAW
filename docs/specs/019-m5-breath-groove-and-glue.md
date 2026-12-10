# Spec 019 — M5 BreathGroove, Tremolo, MicroDetune and nonlinear Glue

## Scope and timeline

This package is isolated in `core-dsp`, in `dsp::m5`, at 44.1 and 48 kHz.
Supported planar stereo block sizes are 0–4096 frames; corresponding input and
output buffers can alias for in-place processing. The two output channels must
be distinct. Finite PCM is preserved by dry paths, including signed zero and
values outside nominal full scale. Nonfinite PCM is replaced with zero.

BreathGroove, Tremolo and MicroDetune are Keys/Riff effects. MicroDetune is
independent of the accepted Spec 016 MicroTuner. Existing M4 SidechainUnmasker
and T1–T4 processing are unchanged. T7 will bypass these three effects on Bass
clips. T7 will use one shared Glue on Vocal + Keys + other musical tracks + wet
returns, before the master limiter. The metronome stays outside Glue. T5 does
not route any of these processors in production or modify original vocal PCM.

`prepare()` and `reset()` run at stopped transport boundaries. Preparation
validates the whole config before mutating state, allocates no dynamic memory,
prepares coefficients/tables, and clears history. `setConfig()` validates the
whole update and cannot change sample rate or a latency-bearing topology. The
caller owns the processor and applies updates at absolute sample indices,
splitting a block at a control event. No asynchronous latest-frame publication.
Fixed-time ramps advance once per base-rate sample, retarget from the current
value after a reversal, land exactly at the target, and are not restarted by
repeated identical targets. Phase and filter history are never reset by an
ordinary runtime update. Reset is not a mid-stream transition.

## BreathGroove

Disabled by default. Parameters:

| Control | Default | Inclusive range |
| --- | ---: | --- |
| `attackMs` | 15 | 10–20 |
| `releaseMs` | 180 | 120–250 |
| `maxDuckDb` | 2.5 | 0–2.5 |
| `filterMinHz` / `filterMaxHz` | 800 / 12000 | `20 <= min <= max <= 0.45*Fs` |
| `filterDepth` | .35 | 0–1 |
| `strength` | 1 | 0–1 |
| `bellowsPolarity` | false | boolean |

Spec 015 `ModulationFrame::vocalEnvelope` is normalized aggregate audible Vocal
RMS, not dBFS and not lead-vocal pitch. A finite field with `ValidEnvelope` and
matching nonzero revision supplies `E = clamp(vocalEnvelope,0,1)`. Missing
context is delivered explicitly as a neutral frame. Invalid data and an
expected-revision change withdraw the previous target and supply `E = 0`.

The per-sample envelope is `e += (1-a)*(E-e)` with
`a = exp(ln(.05)/(Fs*T95))`. Use attack when `E > e`, release otherwise.
257-node prepared coefficient tables span each T95 range, interpolated at
control updates. With `E = 0`, `e < 1e-7` snaps to exact zero.

Define `g` as a 20 ms ramp toward one only while the valid frame supplies
`E > 0`, else toward zero. The normal attenuation amount is `e`; the bellows
amount is `g*(1-e)`. Bellows therefore opens with increasing activity across
the whole sustained active range, and releases to exact neutrality on silence
or context loss. The gate fades in/out, so a newly active quiet phrase does
not jump to full attenuation. Polarity changes interpolate between these two
amounts over 20 ms. Strength, duck range, cutoff endpoints, filter depth and
enable also transition over 20 ms. The gain stage uses
`gainDb = -enable * strength * maxDuckDb * amount`, converted by 1025 linearly
interpolated nodes spanning 0 to −2.5 dB. There is no positive gain or makeup.

`u = strength*filterDepth*amount`; `fc = (1-u)*filterMaxHz + u*filterMinHz`.
Use two cascaded first-order low-pass direct-form sections per channel,
`y[n] = (1-p)*x[n] + p*y[n-1]`, with `p = exp(-2*pi*fc/Fs)`.
Only previous output is required in each section because the previous-input
coefficient is zero. The bank has 1025 uniformly spaced cutoff nodes across
the supported range. Linear interpolation preserves `0 < p <=
exp(-2*pi*20/Fs) < 1`; each update is a convex combination, which bounds the
time-varying response as well as the frozen response. Its pole interpolation
never substitutes an identity denominator. The filtered signal is blended
at `enable*u` and multiplied by the gain. The filter runs while bypassed.
When both contributions are zero, output is exact dry. `latencySamples() = 0`.

## Tremolo

Disabled by default. Depth .35 and strength 1 (each in [0,1]), explicit rate
0 (sync) or [0.5,8] Hz, division 2 (1/2/4 for quarter/eighth/sixteenth),
stereo offset 90° (0/90/180), vibrato follow off by default.

Priority: nonzero explicit rate; otherwise valid 4–7 Hz `ValidVibrato` when
follow is selected; otherwise matching-revision `ValidTempo` with positive
finite BPM. Tempo rate is `BPM/60*division`, clamped to [0.5,8] Hz.
`effectiveRateHz()` gives the clamped target (zero when no valid source);
`currentRateHz()` reports the instantaneous ramped rate. `rateClamped()` marks a
clamped target, for which the unclamped BPM accuracy guarantee does not apply.
Invalid context does not invent tempo or vibrato: depth fades to zero in 20 ms
unless explicit rate is selected. The oscillator continues at its last rate.
Explicit rates transition over 20 ms; sync/vibrato rates over 100 ms. Offset,
depth, strength and enable changes ramp over 20 ms.

The 4096-entry sine table has a duplicate endpoint and linear interpolation.
`phiR = phiL + offset`; `m = (1 + sin(phi))/2`;
`gainDb = -1.5 * depth * strength * m`. A 1025-node gain table converts to
linear attenuation. Zero depth is exact dry. The phase accumulator integrates
rate without reset on changes. At a safe seek/restart, after supplying context,
`anchorProjectPhase(s)` sets the fractional cycle from the target rate and
`max(0,s)/Fs`. It anchors to a constant target rate rather than replaying the
historical rate trajectory of a continuous render. `latencySamples() = 0`.

## MicroDetune

The stopped topology defaults to disabled, with 0 samples of latency.
The enabled topology requests amplitude .10 ms by default (0–.20 ms), rate
.5 Hz ([.5,8] Hz), and stereo offset 90° (0/90/180). Rate, offset, amplitude
and bypass targets ramp over 20 ms. After the ramp, an active slew limit can
extend settling. Runtime bypass targets zero amplitude rather than crossfading
two time maps or changing the declared latency.

`sMax = 1 - 2^(-4/1200)`. The sinusoidal delay request is
`d0 + Fs*min(Arequested, sMax/(2*pi*rate))*sin(phi)` with amplitude in seconds.
Each channel slews the actually used delay toward its request by at most
`sMax - 1e-12` samples per sample (binary64 rounding margin). Thus the
time-map ratio lies in `[1-sMax,1+sMax]`, within four cents on either side,
also when the stationary bound alone would be inadequate at a rate, stereo
phase or amplitude update. No state is reassigned to an arbitrary delay.

`d0 = floor(Fs*.0002) + 3`: 11 samples at 44.1 kHz, 12 at 48 kHz. Instantaneous
bounds are [2.18,19.82] and [2.4,21.6] samples, respectively. Four-point
cubic Lagrange interpolation reads lags `floor(d)-1` through `floor(d)+2`
(largest lag 23). Each channel has a 32-frame fixed ring; 24 slots would cover
the entire causal support including the newly written sample. At integer
delay the implementation returns the PCM directly. At bypass/zero amplitude,
after settling, that is precisely `input[n-d0]`. `latencySamples()` describes
the fixed center of the enabled topology and does not track modulation.

## Glue

Disabled stopped topology is exact dry with latency 0. Enabled topology
defaults: drive 6 dB ([0,12]), bias .08 ([0,.3]), wet mix 1 ([0,1]), fixed 2×.
The architecture-approved transfer is

```
k = 10^(driveDb/20)
S(x) = (tanh(k*x+b) - tanh(b)) / (1 + abs(tanh(b)))
S'(0) = k*(1 - tanh(b)^2)/(1 + abs(tanh(b)))
```

It is monotonic, exact zero at zero, odd at bias zero and asymmetric for
positive bias, with endpoints bounded by ±1. Small-signal gain is not unity
in general (about 1.836 at defaults). Drive zero is still nonlinear; exact dry
is a bypass/mix operation. Drive is interpolated in a 2049-entry linear-gain
table at update time; drive multiplier, bias and mix ramp over 20 ms. Both
high-rate phases use that base sample's smoothed values. `tanh` uses an
8193-node binary64 table on [0,8] with odd extension and linear interpolation;
at magnitude ≥8 the result is ±1. Tail error ≤2.26e-7; the composite
transfer gate is ≤2e-6 for all finite float input and supported drive/bias.
The lookup argument is formed in binary64 and checked before indexing.
Normalization uses the same table value for the bias and the zero-input term.

### 2× FIR and aliasing

L=95, M=47. At lag `j=-M..M`, start with
`0.5*sinc(j/2) * I0(10.95*sqrt(1-(j/M)^2))/I0(10.95)`, where
`sinc(t)=sin(pi*t)/(pi*t)`. Nonzero noncentral taps occur at odd lags. Keep
the center exactly .5 and normalize all side taps together to sum .5.
Generate and accumulate in binary64. Interpolate with `2h` on a
zero-stuffed input, apply `S` at 2×, and decimate with `h` on phase zero
(`y[n] = sum_j h[j]*wet[2n-j]`). Up and down use symmetric tap pairs: 24
products in each nontrivial phase, plus one scaled center contribution for
decimation (49 products per channel per base sample). DC gain of the linear
path is unity. The two FIR centroids are each 47 high-rate samples, totaling
47 base-rate samples of linear-phase delay. DC-blocker phase is separate.

Passband [0,5Fs/12]: 20 kHz at 48 kHz, 18.375 kHz at 44.1 kHz.
Stopband [7Fs/12,17Fs/12] in the 2× domain: starts at 28 kHz / 25.725 kHz.
Required two-filter ripple ≤0.1 dB; required single-filter attenuation ≥90 dB
in that stopband. The initial 63-tap Kaiser candidates fail attenuation.
The selected 95-tap candidate measures approximately 0.000065 dB ripple
and 108.6 dB stopband attenuation. 2× passes the defined mandatory fixtures
and is fixed when stopped; a 4× topology is unnecessary for these gates.

For alias qualification, use a coherent steady window, analytic high-rate
sinusoids at 32×/64×/128×, and compare complex aligned spectra. Separate
legitimate harmonics (including the reconstruction response), folded excess,
numerical noise, passband error and DC. The 1 kHz −12 dBFS peak-sine fixture
requires ≤−80 dBFS alias at 6 dB drive and ≤−60 dBFS at 12 dB drive, at both
rates, including bias 0, .08 and .3. At 100/5000/10000/15000 Hz use the same
amplitude at nominal and maximum drive; two-tone fixtures use 1000+7000 Hz
and 5000+11000 Hz, each tone half the nominal amplitude, at nominal drive.
Transient stress uses a unit impulse, with comparisons separated from
steady-state spectral gates. High-frequency stress can have audible folded
products (e.g. 90 kHz folds to 6 kHz at 96 kHz before reconstruction).
No arbitrary broadband alias guarantee follows from the 1 kHz gate.

### DC, mix, protection and PDC

After decimation apply `y[n] = (1+R)/2*(x[n]-x[n-1]) + R*y[n-1]` with
`R=exp(-2*pi*20/Fs)`, prepared outside RT, binary64 independent stereo
history. DC residual must be ≤−80 dBFS for biased fixtures after settling
for 100 ms. DC removal is not instantaneous. The linear impulse, small
nonlinear impulse, phase slope, correlation and dry/wet alignment qualify
the FIR delay. The dry path has a matching integer delay; the wet branch
remains warm through bypass. Use correlated linear mixing
`(1-mix)*dryAligned + mix*wet`, replacing the original equal-power rule.
Zero mix returns the aligned PCM exactly; runtime bypass ramps to zero mix
in 20 ms and retains 47 samples of declared latency.

Wet protection is identity for `abs(x) <= .90`, otherwise
`sign(x)*(.90 + .09*u/(1+u))`, `u=(abs(x)-.90)/.09`. The algebraically
equivalent implementation uses a bounded reciprocal, with slope 1 on both
sides of the knee. The processed wet is bounded by ±.99. Architect-approved
clarification: exact dry/bypass preserves finite PCM even above ±.99; mixed
output is bounded by ±.99 if both branches satisfy that bound. Arbitrary-input
±.99 and bit-exact bypass cannot both be guaranteed. No dry clipping or
hidden makeup gain is applied.

The accepted Spec 016 PDC is unchanged: add serial latencies and align
parallel paths to the maximum. A fully disabled stopped configuration adds
zero T5 latency. T7 owns production compensation, export trimming, metronome
and recording alignment; T9 owns device validation.

## Verification

Post-prepare processing and bounded control updates prohibit allocation/free,
locks/waiting, logging/I/O/JNI/syscalls, FFT, coefficient design, sample-time
transcendentals, shared ownership and unbounded retries. Host counter tests
cover C/C++ allocation and release; inspect reachable Release edges separately.

All 537 T4 registrations must be preserved. New independent checks include
gain and filter PCM response (≤0.25/0.5 dB), T95 (one sample or 1%), Tremolo
frequency/phase/attenuation (≤0.1%, 0.5°, 0.05 dB), actual delay derivative
and interpolation, harmonic amplitudes and THD (10% relative, absolute
1e-5 for ratios near the floor), DC, aligned mixing, protection, and
smooth-reference transition residual ≤−60 dBFS. Bare and complete-chain
THD are measured separately using topology-matched references. Negative
controls cover the sign, envelope, phase, delay bound, normalization, FIR,
oversampling gain, latency, bypass, DC and allocation gates.

Use absolute sample-indexed events over a 60-second adversarial stereo fixture.
Compare 1, 64, 128, 256, 511, 512, 1024, 4096 and irregular partitions.
Require bitwise equality if arithmetic order is identical, otherwise justify
≤2e-6 absolute. Report mean, p95, p99 and max callback work separately and
combined at 128/256/512 frames, including prepared memory; host numbers do not
predict Android timing. Strict C++20 Release, ASan+UBSan and TSan validation,
exact manifests, JUnit and exact-SHA CI evidence precede acceptance.
