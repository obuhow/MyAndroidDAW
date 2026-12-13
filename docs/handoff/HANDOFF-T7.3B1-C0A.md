# M5-T7.3b.1-C0a — PCM immutability — PROVISIONALLY ACCEPTED

- Branch: `feat/m5-spec021-signal-path-integration`
- Base SHA: `1eb0fb9fa57cc10fc1bc3678db6904dfdf394998`
- Local remote-tracking SHA at entry: `5e2cde0f90fbfcc01dee78d0aafde5843de0166d`
- Checkpoints A and B precede C0a. The original
  [Checkpoint C handoff](HANDOFF-T7.3B1-C.md) is preserved byte-for-byte.

## Defect and publication boundary

On the base, create a stereo `std::vector<float>{0.25F, -0.5F}` and save
`float *writable = source.data()`. Move the vector into
`std::make_shared<const AudioEngine::ClipPayload>(std::move(source), 48000, 2, 1)`.
Install the same payload as Bass and explicit Vocal through `addPreparedClip`.
Capture with `captureM5PreparationRequest(..., M5PcmStream, vocalTrack)` and
read one Vocal frame. Write `writable[0] = 0.75F` and read the same frame from
the same snapshot. It changes from `{0.25F, -0.5F}` to `{0.75F, -0.5F}`.
The moved-to vector owns the live allocation, so this requires no dangling
pointer, cast, concurrency, or timing dependency. Const-qualified ownership
only prevented writes via the published handles; it did not revoke the pointer
obtained before the move.

The publication boundary is **construction of an immutable `ClipPayload`**,
before it enters the WAV cache, prepared-clip registry, or a clip slot.
Spec 021 §§4 and 6 require PCM pins for the complete render and no callback
ownership operations. The geometry publication, render provenance checks and
callback pointer retirement retain their existing contracts.

- Public constructor changed from
  `ClipPayload(std::vector<float> &&, std::uint32_t, std::uint16_t, std::size_t)`
  to `ClipPayload(const std::vector<float> &, std::uint32_t, std::uint16_t, std::size_t)`.
  It copies one resource during construction, including when called with
  `std::move(source)`. The caller must keep the source valid and unmodified
  during that synchronous non-RT copy. Writes after it returns affect only
  the source. The public `samples` member exposes const samples even through
  a non-const payload reference.
- The private `ClipPayload(DecodedPcm, std::vector<float> &&, std::uint32_t,
  std::uint16_t, std::size_t)` constructor is used only by `AudioEngine::decodeClip`.
  `WavReader::readFrames` writes into a decoder-local vector synchronously and
  retains no pointer. After a complete read, the decoder transfers that vector
  into the payload without a PCM copy.
- API signatures for `decodeClip`, `addPreparedClip`, `addTrackClip` and
  `captureM5PreparationRequest` are unchanged. Prepared import normalizes a WAV
  and obtains its decoded payload through JNI; existing/recorded timeline WAVs
  use the file-backed decode/cache path. Recording first finalizes the WAV;
  its capture buffers are not used as clip storage. M4 reads the clip slot's
  borrowed payload and M5 snapshots pin that same published resource.

## PCM allocation, copy and lifetime

The table is analytical code-path accounting for a successful nonempty
resource, excluding allocator rounding, metadata, and pre-existing reader
scratch. Let `N = source.size() * sizeof(float)` and
`C = source.capacity() * sizeof(float)` for the external input. These are
per-resource bounds; this change does not impose a new clip size limit.

| Path | PCM allocations before → during/after publication | Sample bytes copied at publication | Peak sample storage for this operation |
| --- | --- | --- | --- |
| Public vector, base move-in | 1 → 1; same backing allocation | 0 | `C` |
| Public vector, C0a | 1 → 2 while caller retains source; 1 published allocation after source release | `N` | `C + N`, an extra `N` over the live source |
| WAV decode, base and C0a | 1 decoded float buffer → 1, same allocation | 0 | One decoded float buffer at publication; existing encoded WAV scratch is released when `readFrames` returns |
| Slot publication, cache reuse and M5 capture, base and C0a | 0 additional PCM allocations | 0 per slot or snapshot | 0 additional sample buffer bytes; snapshots allocate metadata and hold shared pins |

The decoder now allocates the payload object and `shared_ptr` control block
separately rather than combining them with `make_shared`. Both are non-RT
metadata allocations. Snapshot block reads still mix samples into caller
buffers; that work is distinct from snapshot construction.

Measured assertions: the public test uses two float samples (8 logical
bytes on this host) and observes distinct source and published addresses after
the fix. The decoded test observes the original sample address after the
external handle and engine are released and after the first of two snapshots
is released. The old allocation expires when the last snapshot is released
in that test. The allocation counts and peak bytes in the table were not
measured with an allocator profiler.

On live replacement an old slot owner goes to the existing retirement list;
it can be reaped at a control-side point with no callback readers. Other
slots, cache/registry entries, and snapshots can independently keep it alive.
The last owner releases it. The callback still borrows raw pointers and does
not acquire ownership, allocate, free, or block as a result of this change.

## Verification

- **RED:** Built the base implementation with
  `AudioEngineRecording.PublishedPcmIsolatedFromRetainedWritableAlias` added.
  The test verified the first read, then failed on matching backing addresses
  and on both the payload and Vocal reread returning `0.75F` instead of
  `0.25F`. The source pointer was verified to have live backing before the write.
- **GREEN:** The same runtime checks passed with the copy boundary. Compile-time
  assertions cover construction from a const source and read-only access to
  published samples. The test also rendered the original stereo sample through
  the fake-Oboe M4 callback after mutating the external source.
- **Release `-Werror`: PASS**, incremental build at `--parallel 2`.
  Flags: `-Wall -Wextra -Wpedantic -Werror -O3 -DNDEBUG -std=c++20`.
- **Targeted CTest: 148/148 PASS** with `-j1`. This includes the 121-test
  Checkpoint C baseline selection, one new regression, and 26 WAV reader/importer
  tests. Checkpoint A coordinator, stop-barrier and RT tests and Checkpoint B
  request/provenance tests passed, including rejection of a Vocal source from
  another capture with the same identity. The historical 100-repeat
  stop-barrier stress result was not rerun.
- **M4/producer evidence:** prepared import played without reopening a renamed
  file; the existing clip trim/move and live/float-export checks passed; the
  recorded 65-frame PCM24 take decoded to the exact recorded samples. The
  decoded snapshot survived clip replacement, original owner/engine release,
  and independent release of the first capture.
- **CTest registrations:** 656 before, 657 after. Changed-line `clang-format`
  and `git diff --check` passed.

RED, with only the runtime regression added to the base:

```bash
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 45 --output-on-failure -R '^AudioEngineRecording\.PublishedPcmIsolatedFromRetainedWritableAlias$'
```

GREEN and targeted verification:

```bash
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 45 --output-on-failure -R '^(AudioEngineRecording|M5RenderCoordinatorTest|M5SignalPathTest|M5RenderPreparationTest|SignalPathTest|SignalPathBusTest|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety|WavFile|WavImporter)[^.]*\.|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)'
ctest --test-dir /tmp/opencode/m5-r1-build -N
git diff -U0 -- '*.h' '*.cpp' | clang-format-diff.py -p1
git diff --check
```

## Changed files and remaining verification

- `app/src/main/cpp/AudioEngine.h` — public copy boundary and private decoder transfer.
- `app/src/main/cpp/AudioEngine.cpp` — use the trusted decoder transfer.
- `core-dsp/tests/AudioEngineRecordingTest.cpp` — alias, playback, snapshot reuse
  and recorded-WAV checks; existing GoogleTest discovery registers the added test.
- `docs/handoff/HANDOFF-T7.3B1-C0A.md` — this handoff.
- `docs/handoff/HANDOFF-T7.3B1-C.md` — original handoff added to version control
  with its contents unchanged.

Independent M4 PCM parity against the accepted baseline and full sanitizer
verification remain required before final acceptance. Android and CI builds
were not run. The Checkpoint C project identity and worker lifecycle work
remains open.
