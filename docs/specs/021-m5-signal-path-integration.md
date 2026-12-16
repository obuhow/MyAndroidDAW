# Spec 021 — M5 Production Signal-Path Integration

Status: normative T7 integration specification.  This specification is intentionally
limited to the native/session integration of the accepted M5 components.  T8 owns
the user interface, project schema v5 migration, and persisted M5 configuration.

## 1. Scope and compatibility

M5 is adaptive accompaniment controlled by recorded Vocal material.  It is not
vocal autotune.  The source WAV, clip geometry, project model, track gain/pan,
mute/solo, channel EQ, M4 Dynamic EQ, M4 dry Vocal sidechain key, style semantics,
reverb-mode exclusivity, metronome, limiter, recording, export contract, and
Undo/Redo remain authoritative.

M5 is disabled for projects without an explicit M5 configuration.  With M5
disabled the existing `dsp::SignalPath` graph is selected directly and contributes
zero additional latency.  Live and Offline use the same M5 algorithms and project
sample coordinates, but own separate mutable DSP state.

The accepted public T1–T6 APIs remain source compatible.  T7 adds opt-in session,
identity, cache, bundle, graph, and control-contract APIs; old whole-render APIs
remain valid compatibility entry points.

## 2. Production dependency graph

The graph is acyclic and is evaluated from immutable source snapshots:

```text
Source PCM + clip geometry + roles + audibility + faders
  ├─► role-aware clip summation
  ├─► audible Vocal aggregate (pre-pan, pre-insert) ─► M4 dry Vocal key
  │                                                   ├─► modulation analysis
  │                                                   └─► harmonic/pitch analysis
  ├─► Vocal M4 processing ───────────────────────────────► Vocal bus
  ├─► Bass/ Riff role buses
  │     ├─ Bass protection ─► eligible tuned Bass stream
  │     └─ Riff ─► MicroTuner ─► TimbralMirror ─► BreathGroove
  │                         └─► Tremolo ─► MicroDetune ─► Riff bus
  ├─► Keys post-fader send ─► ordinary reverb / isolated KeysTailReturn
  │                                          └─► aligned wet Keys stream
  ├─► Vocal analysis + Bass context ─► SympatheticResonator return
  └─► Vocal analysis + Bass context ─► GhostHarmony return

Vocal + Bass + Riff + Other + harmonic returns + compatible wet returns
  ─► parallel delay compensation ─► musical sum ─► Glue once
  ─► master gain/limiter ─► final output safety

Metronome and reference tone are appended outside musical Glue, as in M4.
```

Analysis consumes the recorded Vocal snapshot and never consumes adaptive output,
Glue output, reverb output, or pitch-shifted Keys.  A cached stream is never
processed again in RT.  Every simultaneously consumed derived stream belongs to
one immutable `M5RenderBundle`.

## 3. Absolute time and latency

All derived stream ranges and control lookups use signed 64-bit project sample
coordinates with checked arithmetic.  The accepted variable-rate convention is

```text
r(n) = 2^(cents(n)/1200)
```

and cumulative time mapping is integrated from project sample zero.  A session may
process input in arbitrary storage partitions, but it must retain fractional
mapping, WOLA/synthesis state, resampler history, pending context, and drain state.
Partition boundaries are not musical events.

At 48 kHz the nominal aligned latencies are: MicroTuner 0, TimbralMirror 0,
SympatheticResonator 0, GhostHarmony 0, BreathGroove 0, aligned KeysTailReturn 0,
MicroDetune 12, and Glue 47 samples.  The longest serial enabled path is therefore
59 samples.  Runtime bypass of a prepared stage retains its declared latency;
stopped M5 topology selection contributes zero latency.  Artistic reverb predelay
is not PDC.

## 4. Immutable render identity and bundle

`M5RenderIdentity` separates project/source revision, settings revision, request
identity, algorithm versions, rate, and the inclusive/exclusive project range.
Request identity is monotonically increasing and is never reused after project
close/reopen.  A late worker completion is accepted only when both project identity
and request identity are current.

`M5RenderBundle` is immutable after publication and contains or references the
compatible modulation timeline, harmonic timeline, aligned Bass/Riff PCM, aligned
Keys wet PCM, cache format/chunk metadata, declared latency, and readiness status.
It is temporary reproducible data in application-private cache storage, never user
source audio and never project JSON.  The source snapshot owns or pins every PCM
buffer for the complete render.

The internal cache format is little-endian, versioned, and uses an explicit header
and fixed-size chunk index.  Headers record magic, format version, algorithm
version, sample rate, channel count, absolute start, exclusive end, chunk size,
frame count, render identity, and checked 64-bit byte offsets/lengths.  Float32
PCM is the only payload representation.  A temporary file is validated and
atomically renamed before a Ready bundle is published.  Truncation, malformed
headers, mismatched identity, disk/quota failure, cancellation, and interruption
invalidate the temporary entry and cannot create Ready state.

The initial quota is 1 GiB per application cache.  Active or referenced bundles
are never evicted.  Only unreferenced derived entries may be removed by a later
non-RT maintenance pass.

## 5. Continuous non-RT rendering

The accepted whole-buffer T2/T6 render remains the compatibility reference.  T7
sessions use fixed scratch and bounded storage chunks.  A session retains the
accepted PhaseVocoder, WOLA normalization, transient placement, absolute time-map,
BandlimitedResampler history, T2 control history, reverb state, detector state,
tail filters, generation retirement state, and final drain semantics across calls.
The compatibility wrapper delegates to the session when it is equivalent; if a
legacy call requires its exact execution order, it remains the reference path and
the session is tested against it.

The session contract is non-RT and supports cancellation.  It writes only complete
validated ranges and never publishes partial output.  It rejects checked index
overflow, unsupported rates, invalid partitions, and budget violations before
allocating output.  Five-minute and 30-minute witnesses exercise actual addressing
and state continuity; arithmetic-only duration checks are insufficient.

T6's four-generation limit is not a project-wide playback failure.  The integrated
renderer schedules generation contributions sequentially or in bounded batches,
accumulates them in project coordinates, retains old-tail tuning, prevents new
excitation in retiring generations, and keeps simultaneous live state bounded.
No audible retiring generation is silently discarded.
At 48 kHz the accepted Bass tracker needs three consecutive voiced updates at
hop 512 to confirm a change (1536 samples minimum spacing). The default 120 ms
retirement can therefore exceed the legacy four-generation capacity even without
settings changes. The accepted 400 ms control hold and 120 ms release are retained.

The legacy `KeysTailRenderer::render` whole-buffer compatibility entry point keeps
T6's four-concurrent-generation capacity and returns `Failed` when it is exceeded;
that limit applies only to the compatibility path. `KeysTailRenderer::renderContinuous`
is the T7 reference path for playback and offline: it visits generation contributions
sequentially, so any number of audible retiring generations can overlap without
consuming live-generation capacity. Both paths accumulate in the same project
coordinates with the same retirement gain; only the concurrency of the visit differs.
`JiScope::NoteEvent` remains reserved: the accepted DSP does not implement
per-note Just Intonation.

## 6. RT page reading and publication

Disk I/O, opens, writes, mapping, page faults by design, allocation, ownership
changes, locks, waits, logging, JNI, FFT, and unbounded search are forbidden in the
callback.  A non-RT prefetch worker fills a preallocated immutable resident page
pool.  The callback uses bounded indexed metadata and reads only pages whose
generation and identity have been published as ready.  Missing, stale, or
incompatible pages select the explicit fallback contract; zero-filled M5 audio is
not treated as successful rendering.

Bundle publication uses a fixed-capacity slot pool.  A producer owns a free slot,
fully constructs and validates immutable payload, then publishes an index with
release ordering.  The callback acquires the index, acknowledges the slot only
after its bounded read has completed, and never destroys or ref-counts a bundle.
Retirement occurs only after a stop/acknowledgement epoch proves that no callback
can hold the slot.  Publication overflow rejects/coalesces the newest pending
request according to latest-request-wins policy.  No raw pointer is replaced
without a lifetime proof and no atomic shared ownership is used in RT.

## 7. Revision and invalidation rules

Source replacement, clip insert/delete/move/trim/split, role changes, Lead Vocal,
mute/solo, gain/pan, channel EQ, M4 style/intensity/bypass, reverb mode/parameters,
sends, Follow, JI/harmonic context, TimbralMirror profile/strength, BreathGroove,
Tremolo, MicroDetune, KeysTailReturn, manual key metadata, BPM/tempo-dependent
controls, sample rate, algorithm version, reopen, Undo, and Redo advance the
appropriate source/settings revision and supersede pending requests.

Source/geometry/role/audibility changes invalidate the source snapshot, vocal key,
modulation, harmonic context, role buses, tuned streams, wet streams, and bundle.
Lead selection changes invalidate vocal-dependent analysis and all dependent
streams.  Gain, pan, mute, and solo invalidate dependent buses and sends; they do
not invalidate analysis when they do not change the immutable recorded Vocal
snapshot.  Channel EQ, M4 style, adaptive module settings, sends, reverb, tail,
and Glue invalidate only the downstream cached nodes they affect.  Pure RT-only
master gain, limiter telemetry, and metronome controls do not invalidate PCM.

## 8. Requested/effective state and fallback

The native/session contract exposes requested configuration, pending configuration,
effective active configuration, fallback reason, active bundle identity, progress,
status, and declared latency.  States are Disabled, Pending, Rendering, Ready,
Active, Cancelled, Failed, ResourceLimited, and Stale.

Activation occurs at a safe stopped transport boundary.  During playback the
previous bundle is retained only while its complete source snapshot remains
compatible.  Otherwise the engine requests a controlled transition (fade/stop,
reset, activate, restart at a documented project position).  The default fallback
is the complete original M4 path.  It is never mixed with incompatible derived dry
or wet streams and is never mislabeled Active M5.

Export waits for or constructs the requested Ready bundle, or explicitly exports a
selected coherent fallback and reports its effective configuration and bundle
identity.  Live and Offline do not silently choose different configurations.

## 9. Android/session boundary

See the [M5 authored configuration amendment](M5-AUTHORED-CONFIGURATION-AMENDMENT.md)
for transaction acknowledgement, immutable capture and version compatibility.

One versioned validated configuration update is submitted atomically at the native
control layer.  JNI validates all lengths, enums, ranges, revisions, and sample
rate before changing state.  The UI/session layer observes status and progress,
coordinates transport, project lifecycle, cancellation, recording priority, and
export readiness.  Heavy analysis/rendering never runs on the callback, UI thread,
capture-critical worker, or blocking JNI caller.

Projects remain schema-compatible until T8.  No transient cache data is persisted
in project JSON.  Recording always preserves the source WAV and geometry, advances
source revision after commit, and schedules background invalidation/rendering.

## 10. Acceptance evidence

T7 acceptance requires continuous partition invariance against the accepted
reference, five-minute and 30-minute actual renders, cache/ownership/reclamation
proof, M4-off parity, Live/Export parity, exact integer PDC witnesses, revision and
failure-injection tests, integrated callback allocation instrumentation, Release /
ASan+UBSan / TSan, Android arm64-v8a and x86_64 compilation, Kotlin unit tests, and
the existing regression set without registration loss.  HIL hardware acceptance
and user-facing schema migration remain T9/T8 responsibilities respectively.

## 11. T7.1 bounded-storage amendment

The accepted logical frame contents, precision, validity flags and causal
timestamps are unchanged. Production-length analysis uses incremental builders
and versioned paged stores (initially 256 analysis frames per page), appending
completed frames without retaining the complete frame sequence in a vector. The
whole-buffer constructors remain compatibility APIs.

Timeline and PCM files use explicit scalar headers, identity metadata, checked
counts and payload sizes; native struct padding is not a file-format contract.
Temporary files are validated before finalization. Truncated or malformed files
cannot become Ready. Derived PCM uses chunked Float32 payloads with an initial
4096-stereo-frame page target.

The aggregate budgets remain 128 MiB working storage, 64 MiB resident PCM/pages,
32 MiB resident analysis pages/indexes, and a 224 MiB total incremental target.
The production derived-cache quota remains 1 GiB and includes pending, active,
retiring, temporary and reserved bytes. Reservation uses checked 64-bit arithmetic.

`M5RenderIdentity` separates project/source/settings/request revisions and carries
dependent analysis, DSP, range and format identities. `M5RenderBundle` reaches
Ready only after all required streams complete. `M5PagePool` implements fixed
Filling → Published → Reading → Retired → Free transitions with release/acquire
publication and acknowledged reclamation.

The stores remain non-RT file-backed APIs. T7.1 additionally provides resident
PCM and timeline readers over immutable fixed-capacity pages; the worker fills
those pages from the stores before publication. Resident readers do not access
files, allocate, lock, wait, log or retry unboundedly. This isolated proof is
not a claim about the Android `onAudioReady` integration, which remains T7.3/T7.4.
