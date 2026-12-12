# T7.3a R1-B — verification handoff

Status: **R1-B submitted for CI.** Verify standard CI, DSP Extended
Verification, and Storage Witness Fast Feedback against the exact R1-B
checkpoint SHA. See the [feature branch Actions runs][actions].

Local Release `-Werror` verification passed: 13/13 coordinator and preparation
tests, plus 36/36 infrastructure, bounded analysis, and signal path tests.
The end-to-end witness processed all 49,157 stereo frames and verified the
prepared Bass PCM and Keys wet return in the active mix.

Nothing here is accepted. Do not merge to `feat/m5-adaptive-acoustics`, do not
start T7.3b, do not weaken T7.3a acceptance criteria. Local `TASK.md` /
`ACCEPTANCE.md` are not authoritative over the global contract.

[actions]: https://github.com/obuhow/MyAndroidDAW/actions?query=branch%3Afeat%2Fm5-spec021-signal-path-integration

## 1. Branch / checkpoints

| Item | Value |
| --- | --- |
| Branch | `feat/m5-spec021-signal-path-integration` |
| T7.3a base | `6dc0175de7c0a8fe7f31276bd467d0e24b689bc3` |
| R1-A checkpoint | `888bca2402f03631b2a2c7d676e82e2c639f810f` (ancestor of R1-B) |
| R1-B | Commit containing this status update |
| Required final commit message | `feat(m5): complete owning render bundle and background preparation (#T7.3a-R1) [FULL-CI]` |
| Integration branch | `feat/m5-adaptive-acoustics` (do not touch before architect acceptance) |

## 2. Definition of done for R1-B

Add a reusable non-RT `M5RenderPreparation` unit, audio-side resident access
through the owning bundle, and one deterministic E2E witness that runs through
the coordinator's real worker path and actually renders PCM.

The witness must prove, in one test process and without sleeps:

- deterministic Vocal/Keys/Bass PCM (exact frame counts, finite samples);
- nonzero pitch-correction evidence and nonzero dry/wet energy;
- finalized PCM/timeline stores reachable from the Ready bundle;
- resident (page-pool) readers/providers work for the audio side;
- Ready bundle activation at a stopped boundary, `activeResources()` returns
  the owning bundle;
- actual M5 processing through `M5SignalPath` with **no fallback** (status
  `Ready`, `keysTailEnabled()` true, processed output differs from input);
- typed completion evidence per stream: identity/type, request generation,
  dependency identity, sample rate, covered range, finalized resource handle,
  explicit status; duplicate/unexpected/stale/incompatible/out-of-order
  completions rejected.

## 3. Bundle and coordinator changes

R1-B changes:

1. `core-dsp/include/dsp/m5/M5ControlProvider.h` + `src/m5/M5ControlProvider.cpp`
   - `M5ResidentModulationProvider` / `M5ResidentHarmonicProvider`: audio-side
     providers over an `M5ResidentTimelineReader`; no file I/O; `identity()` is
     the revision; status mapping `M5ReadStatus -> M5ControlStatus`.
2. `core-dsp/include/dsp/m5/M5ResidentReader.h`
   - timeline reader exposes `sourceRange()/sampleRate()/windowSize()/hopSize()/frameCount()`.
3. `core-dsp/include/dsp/m5/M5RenderBundle.h` + `src/m5/M5RenderBundle.cpp`
   - `M5CacheDirectory` (owns and removes the request-scoped cache dir);
   - `M5PcmResource` / `M5TimelineResource` / `M5WetResource` carry an optional
     `std::shared_ptr<M5CacheDirectory>`;
   - `M5TimelineResource` can own modulation/harmonic providers;
   - resource slots are now a fixed `std::array<std::unique_ptr<...>, 4>` keyed by
     `resourceIndex(stream)` plus `compatibilityResources_` for
     `markStreamComplete()`;
   - `M5MemoryResource` gained an explicit metadata-only constructor.
4. `core-dsp/include/dsp/m5/M5RenderCoordinator.h` + `src/m5/M5RenderCoordinator.cpp`
   - lazy `std::unique_ptr<M5RenderWorker>`;
   - `Request` gained `sourcePcm` + `renderFunction` (manual/legacy requests keep
     the deterministic completion seam);
   - `advance()` pumps completions → `acceptCompletion`, stopped barriers →
     `acknowledgeWorkerStopped`, then retries unsubmitted `Rendering` entries;
   - latest-wins cancellation of older non-active entries; `cancelWorker()`;
   - aggregate budget accounting; destructor stops/joins the worker first;
   - `acceptCompletion` handles Cancelled / Failed / ResourceLimited before
     attempting the bundle accept.
5. `core-dsp/tests/M5RenderCoordinatorTest.cpp` — request fixture updated for the
   new fields only.

## 4. Preparation and witness implementation

### Step 1 — typed bundle / resource access

- `M5RenderBundle`: add typed accessors (`pcmResource()`, `timelineResource()`,
  `wetResource()`) that return `nullptr` when the slot holds a compatibility
  memory resource. Keep `resource(stream)` returning the base pointer.
- `M5PcmResource` / `M5TimelineResource`: add a resident `generation` member
  (constructor parameter with default `0` so existing construction stays valid)
  and a `residentGeneration()` accessor. This is the generation every page was
  published with; readers must use it. `M5WetResource` needs no pool generation.
- The defaulted parameters preserve existing construction sites.

### Step 2 — `core-dsp/include/dsp/m5/M5RenderPreparation.h`

Design constraints:

- copyable, self-contained `Config` (paths, budgets, page sizes, revisions,
  tuner/reverb settings, resident generation) so the coordinator can bind the
  callback by value through `std::function` without shared state;
- public seam `prepare(const M5RenderWorkRequest &, const std::atomic_bool &cancel,
  M5RenderWorker::CompletionSink) noexcept`;
- an independent worker callback factory, e.g.
  `static M5RenderWorker::RenderFunction callback(Config)` that captures the
  preparation object by value.
- no dependency on `M5RenderCoordinator`; the unit works standalone.

### Step 3 — `core-dsp/src/m5/M5RenderPreparation.cpp`

Pipeline (all non-RT, on the worker thread):

1. Validate: identity valid, generation ≠ 0, range/rate match, `sourcePcm`
   non-null and sized `2 * (end - start)` samples for stereo, required
   modulation/harmonic revisions nonzero when those streams are required.
2. Create a request-scoped temp directory under `Config::cacheRoot`
   (`<root>/<bundleName>.prep.<pid>.<steady_clock nonce>/`), no exceptions
   escaping: use `std::error_code` / `std::filesystem::remove_all(path, ec)`.
3. Create + fill the stores:
   - dry (tuned Bass) PCM store in the temp dir (`M5PcmConfig{identity, stream 7,
      2, pageFrames, startSample, endSample}`; `create` needs `identity.valid()`,
     `startSample == identity.startSample`, `endSample == identity.endSample`);
   - modulation timeline `{revision, 48000, 2048, 512, frames, 1, 256}`;
   - harmonic timeline `{revision, 48000, 8192, 512, frames, 1, 256}`.
4. Analysis:
    - modulation: `M5FeatureExtractor::IncrementalSession(extractor).prepare(revision, startSample, frames)`,
     `consume(start, lead, aggregate, ctx, sink)` with mono mixdown
     `0.5f * (l + r)`, then `finish` into a store-append sink;
   - harmonic: `HarmonicContextAnalyzer::IncrementalSession(Config{...})`,
     `prepare(frames)`, `consume(start, keys, bass, ctx, sink)` (`keys.size() ==
     bass.size()` when bass is non-empty), then `finish` into a store-append sink.
5. Dry render: `VoiceMasterMicroTuner::renderContinuous(source, sink, frames,
    PagedModulationProvider(modulationStore), revision, startSample, partition, {&cancel})`
   with an in-memory `RenderStereoSource` over `sourcePcm` and a
   `RenderStereoSink` that interleaves planar spans into the dry store append.
   Following requires `cfg.sampleRate == 48000` (default `followAmount01 = 1`),
   so the E2E fixture uses 48000. `projectStart < INT32_MAX`.
6. Wet render: `KeysTailRenderer::render(KeysWetRenderRequest)` and take the
   returned in-memory `RenderedWetTimeline`. Pass **providers**
   `PagedModulationProvider(modulationStore)` / `PagedHarmonicProvider(harmonicStore)`
    (no in-memory control timelines). `keysSend` is the interleaved Keys PCM span
    (falls back to `sourcePcm` when omitted), `duckKeyRevision = 0` with empty `duckKey`;
   `KeysWetConfig` initial `reverb.masterReverb.enabled = true` and
   `tailEnabled = true` (witness pattern). Identity: modulation/harmonic revisions
   from `identity.modulation` / `identity.harmonic`; nonzero `keysRevision` and
   `settingsRevision`; `algorithmVersion == 1`; `startSample >= 0`;
   `endSample > startSample`; supported rate.
7. Finalize every store, then publish every page into the resident pools with
   **one** generation (all pages before any completion is pushed):
   - PCM pool: `pageFrames * channels * sizeof(float)` per slot; request pages
     via `prefetch.requestPage(page, sample, count)` + `service(store, pool,
     identity, generation)` (one page per call; `count = min(pageFrames,
     end - sample)`);
   - timeline pools: `kPageFrames = 256` per slot (`sizeof(Frame)`); timeline
     `service` caps frames at `pageFrames` and reads indices `start + i`; request
     `requestPage(page, page * pageFrames, count)`.
   - Pool sizes must cover the whole range (page count), or readers will miss.
8. Build typed resources (all holding the same `shared_ptr<M5CacheDirectory>`,
   pools, prefetches, providers, resident generation) and push one Ready
   completion per required stream **after** everything is finalized. Metadata
   must equal the completion/bundle range and rate; `dependencyIdentity` must
   match between metadata and completion; `status = Ready`;
   `requestGeneration = work.requestGeneration`.
9. Failure/cancel: emit exactly one terminal completion
   (`Cancelled` / `Failed` / `ResourceLimited`), release stores/pools/quota and
   remove the temp dir. `prepare` must never throw: `M5RenderWorker::run()` does
   not catch exceptions, so a throw terminates the process.

The worker `CompletionSink` silently drops anything after 32 queued completions;
R1-B emits at most 4 per request, which is fine.

### Step 4 — `core-dsp/tests/M5RenderPreparationTest.cpp`

Deterministic E2E (no sleeps, bounded `advance()` loop):

- fixture: `kRate = 48000`, `frames ≈ 49152`, stereo; deterministic Vocal /
  Keys / Bass signals; expected modulation frames
  `1 + (frames - 2048) / 512` (≈ 93); harmonic `1 + (frames - 8192 - 1) / 512`
  (≈ 80–81);
- budget: quota 1 GiB, `Request` workerTemp 8 MiB, residentPcm 4 MiB,
  residentTimeline 1 MiB, disk 16 MiB;
- flow: `request()` (with `sourcePcm` + preparation `renderFunction`) →
  `beginRendering()` → bounded `advance()` loop until `state() == Ready` (assert
  `advance()` made progress; no `sleep`) → `activateAtStoppedBoundary(identity)`
  → `activeResources()` → typed resources → resident readers/providers →
  `M5SignalPath::prepare/process` evidence → `acknowledgeActiveRead()` /
  `reclaimRetired()` after replacement if exercised;
- assertions per stream: identity/type, request generation, dependency identity,
  rate, start/end, finalized handle/status; resident generation matches the
  published pages; duplicate/out-of-order completions are rejected;
- signal path evidence: `requireModulation` / `requireHarmonic` /
  `requireTunedBass` true, resident providers with `identity() == revision` and
  `sampleRate() == rate`, `M5PreparedPcm` tunedBass reading the dry store,
  keysTail from the wet `RenderedWetTimeline` reader; `status() == Ready`,
  `keysTailEnabled()`, processed output ≠ input, finite;
- negative controls: cancel before/inside preparation yields exactly one
  `Cancelled` completion and no Ready bundle; resource-limit path returns
  `ResourceLimited` explicitly and rolls back budget categories.

Reference recipe with proven helpers: `core-dsp/tests/witnesses/M5StorageWitness.cpp`
(`PagedPcm` at ~line 156, `DrySink` ~204, `WetStore` ~221) and the
`M5PreparedPcm` pattern in `core-dsp/tests/M5SignalPathTest.cpp`.

### Step 5 — register in `core-dsp/CMakeLists.txt`

- source: add `src/m5/M5RenderPreparation.cpp` after `src/m5/M5RenderCoordinator.cpp`
  (line 66 area);
- test: add `tests/M5RenderPreparationTest.cpp` after
  `tests/M5RenderCoordinatorTest.cpp` (line 145 area).

## 5. Contracts that must not be weakened

- RT callback: no allocation/locks/IO/JNI; preparation is non-RT only.
- `core-dsp` stays free of Android SDK / Oboe dependencies.
- Budgets: worker/temp 128 MiB, resident PCM 64 MiB, resident timelines 32 MiB,
  aggregate 224 MiB, disk cache 1 GiB; overflow-safe; account for
  active + pending + cancelled-running + retiring; `ResourceLimited` explicit.
- Exactly one terminal completion per request; Ready completions only after every
  required store is finalized and every page is published.
- Activation: serialized stopped-boundary control, generation-specific ack,
  stale ack rejected, no generation reuse after overflow, retire only after the
  last reader detached.
- Bundle owns finalized stores/timelines/readers/prefetch/reservations; Ready
  requires real resources; borrowed audio-side providers valid through
  detach/retirement.
- Typed completion rejection: duplicate, unexpected, stale, incompatible,
  out-of-order all rejected.

## 6. Verified API fact sheet

- `M5RenderIdentity` fields: `project, sourceRevision, settingsRevision, request,
  sampleRate, startSample, endSample, sourcePcm, clipGeometry, roles, leadVocal,
  modulation, harmonic, microTuner, reverb, tail, algorithm, cacheFormat`;
  `valid()` needs `project/sourceRevision/request != 0`, rate > 0,
  `0 <= startSample <= endSample`.
- Bundle bits: `M5PcmStream = 1<<0`, `M5ModulationStream = 1<<1`,
  `M5HarmonicStream = 1<<2`, KeysWet = `1u<<3`.
- `M5RenderBundle::accept` requires: bundle pending; identity/start/end/rate
  equal; non-null resource; stream bit required and not already completed;
  `status == Ready`; `resource->finalized()`; metadata stream/dependency/rate/
  start/end equal. `completeStream()` always returns false (count-only
  completion removed).
- `acceptCompletion` requires entry `state == Rendering`,
  `identity == requested_`, `requestGeneration == entry->generation`.
- `acknowledgeWorkerStopped` rejects a generation mismatch, then releases
  Cancelled/Failed/ResourceLimited/Stale entries.
- `activateAtStoppedBoundary` requires `state == Ready` and
  `identity == requested_`; moves the previous active entry to retiring with
  `callbackReadOutstanding = true`; `reclaimRetired()` frees it.
- `activateConfiguration` requires an active entry, `config.enabled`, rate
  44100/48000, `projectSample >= 0`; activation clears the stored config.
- `M5PagePool`: caller sizes slot payload (PCM `pageFrames*channels*sizeof(float)`,
  timeline `kPageFrames*sizeof(Frame)`); `setMetadata` rejects generation 0;
  `publish` requires `Filling`; readers take published pages by generation/page.
- `M5PcmStore::create` needs `identity.valid()`, channels/pageFrames ≠ 0,
  range inside identity; `append` is sequential and bounded by
  `endSample - startSample`; `read` validates the expected identity.
- `M5TimelineStore::create` + `append` + `finalize`; `append` rejects frames
  with a mismatched revision; kind (modulation vs harmonic) is fixed by the
  first frame.
- `M5CacheTransaction::begin/commit/cancel` exists but R1-B uses its own
  request-scoped directory (resources keep `M5CacheDirectory` alive).
- `M5RenderWorker::submit` accepts at most one pending item and fails while
  stopping; `cancel` sets the active flag or pushes a stopped barrier for a
  pending item immediately; `run()` has no exception guard.
- `M5ResidentPcmReader(pool, identity, channels, pageFrames, start, end,
  generation)` validates the whole range before copying and caps 64 pages per
  read; resident timeline read maps sample → index via window/hop/source length.
- `M5SignalPath::prepare` computes `status_` only after all processor prepares:
  `controlsReady` needs providers with `identity() == revision` and
  `sampleRate() == rate`; `M5PreparedPcm` needs `read/context` non-null,
  nonzero identity, `expectedIdentity == 0 || identity == expectedIdentity`,
  matching rate, `0 <= startSample <= endSample`.
- `VoiceMasterMicroTuner::renderContinuous(provider overload)`: needs
  `cfg_.sampleRate == 48000` when following is enabled (default);
  `projectStart < INT32_MAX`; provider `identity() == expectedRevision`;
  `frameCount() != 0`; `partition` in `[1, 4096]`.
- `KeysTailRenderer::render` validation: `keysRevision/settingsRevision != 0`,
  `algorithmVersion == 1`, `startSample >= 0`, `endSample > startSample`,
  supported rate, valid config, non-empty even-sized `keysSend`, provider
  identities equal identity revisions, strictly increasing in-range changes.

## 7. Verification commands

```bash
cmake -S core-dsp -B /tmp/opencode/m5-r1-build -G 'Unix Makefiles' \
  -DCMAKE_BUILD_TYPE=Release -DCORE_DSP_BUILD_TESTS=ON \
  -DCMAKE_CXX_FLAGS='-Wall -Wextra -Wpedantic -Werror'
cmake --build /tmp/opencode/m5-r1-build -j2
ctest --test-dir /tmp/opencode/m5-r1-build \
  -R 'M5RenderCoordinatorTest|M5RenderPreparationTest' \
  --output-on-failure -j1
```

Sanitizers are CI obligations; run them locally only when RESOURCE-GUARD-02
allows heavy local work. Keep output short (`--output-on-failure`, `tail -n 40`).

## 8. Pitfalls discovered so far

- `M5RenderCoordinator::beginRendering` returns `true` even when worker submit is
  deferred; readiness is only observed through `advance()`.
- `advance()` is the only place worker completions/stop barriers become state;
  tests must loop it, never sleep.
- Completions for a superseded request are dropped by `acceptCompletion`
  (`identity != requested_`), so cancellation must not rely on stale Ready
  completions.
- `M5PcmResource` metadata must carry the same dependency identity as the
  completion; the bundle does not derive it.
- Timeline prefetch `service` takes `revision` explicitly; passing the wrong
  revision yields `Stale` and no page.
- Slot payload sizes are the caller's responsibility; a short payload fails at
  `service` time with `Missing`, not at construction.
- If the preparation callback captures a local object by pointer, the worker can
  outlive it; capture `Config` by value.

## 9. External blocker (unchanged)

Android CI job `150468644890` failed only at "Build debug APK" (`exit code 1`,
Kotlin steps skipped) with no compiler text; `gh` is unavailable and anonymous
GitHub log fetch returns 403. Reproduce locally or obtain logs before claiming a
fix. Do not attribute it to this branch without evidence.

## 10. Do not

- Do not merge to `feat/m5-adaptive-acoustics`.
- Do not start T7.3b.
- Do not weaken budgets, rejection rules, or RT invariants to make a test pass.
