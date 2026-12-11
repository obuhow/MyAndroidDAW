# M5-T7 / Spec 021 handoff

Status: `T7_2_SUBMITTED_FOR_CI`.

Branch: `feat/m5-spec021-signal-path-integration`
Base SHA: `e3b3b1e7403c73753e4da68c520d8bd7e888bc2f`
Checkpoint SHA: `d88766d1d42e4be0a6089dab36d4f1895f917c7f`
Accepted SHA: `bb647ea1ec0820b6859197cea93287a7af047697`

T7.1 status: `ACCEPTED_WITH_DOCUMENTED_LIMITATIONS`.

T7.1 checkpoint preserved. Do not start T7.2 until integrated base confirmed (done).

Integration branch: `feat/m5-adaptive-acoustics`
Integration before SHA: `e3b3b1e7403c73753e4da68c520d8bd7e888bc2f`
Integration after SHA: `bb647ea1ec0820b6859197cea93287a7af047697` (fast-forward)

CI-01 adds async verification workflow `dsp-extended.yml`, scripts under `scripts/qa/`,
version-controlled witness `core-dsp/tests/witnesses/M5StorageWitness.cpp`, task state
under `docs/tasks/M5-T7/`.

Evidence:
- Smoke R7: CI #48726678342 (historical, SHA 9893438f94887fbcf90e5365f466adcd36609302).
- Storage 5 min R8: CI #48734619593 (historical, SHA f3facf55b37a1f9f28426c8f15b4f9754da5c491), 14400000 PCM frames.
- Storage 30 min R8: CI #48738155079 (historical, SHA dfaa33d0bbaefc82685c39b87c84847d69176b5b), 86400000 PCM frames.
- Final Linux CI: #48744234856 (PASS, SHA bb647ea1ec0820b6859197cea93287a7af047697).
- Final Extended CI: #48744234765 (storage witness PASS; aggregate report FAIL, SHA bb647ea1ec0820b6859197cea93287a7af047697).
- Final Fast Feedback CI: #48744234975 (PASS, SHA bb647ea1ec0820b6859197cea93287a7af047697).

Dry/wet bitwise equality verified. Actual bass transitions: 79 / 479.
Actual wet-generation lifecycle verified. Peak RSS: 14608 / 15712 KiB.
Production disk quota: 1 GiB. Test-only long witness quota: 32 GiB.

Open obligations:
- T7.2: SignalPath DSP state and PDC memory accounting.
- T7.3: worker, resident PCM, timeline/index and active/pending/retiring bundle memory accounting.
- T7.4: aggregate 224 MiB verification and final complete CI.
- T9: Android hardware performance and HIL.

## T7.2 implementation checkpoint

Status: `IMPLEMENTED_VERIFICATION_PENDING`.

Base SHA: `73bf4c1a9f4d067974eee29b74714bf7fdae1a54`.

Changed files:
- `app/src/main/cpp/AudioEngine.cpp`
- `core-dsp/CMakeLists.txt`
- `core-dsp/include/dsp/SignalPath.h`
- `core-dsp/include/dsp/m5/M5SignalPath.h`
- `core-dsp/src/OfflineMixdown.cpp`
- `core-dsp/src/SignalPath.cpp`
- `core-dsp/src/m5/M5SignalPath.cpp`
- `core-dsp/tests/M5SignalPathTest.cpp`

Ownership and activation contract:
- `SignalPath` owns `M5SignalPath` through `std::unique_ptr`; construction and destruction
  occur on the control/transport thread during `prepare()` or stopped-boundary teardown.
- `configureM5()` has no production call site yet; it is a stopped-boundary API reserved for
  the T7.3 publication/wiring layer. No concurrent configuration safety is claimed.
- Prepared PCM and control providers are borrowed immutable sources. Their backing storage,
  context, identity, and revisions must remain valid until a stopped-boundary detach.
- Live/Offline consumers only update the absolute project sample before processing.

Fallback contract:
- Any M5 preflight or callback failure (`Missing`, `Stale`, `Invalid`, `Unavailable`) returns
  before M5 output is mixed. The unified M4 buses and sends remain authoritative.
- M5 state may have validated controls/PCM before a later callback failure, but no partial M5
  output escapes; the current block falls through to M4. A seamless latency transition is not
  claimed. T7.3 must activate prepared topology at a stopped/controlled boundary.
- Ready KeysTail owns the Keys send exclusion; failed or unavailable KeysTail preserves the
  complete M4 Keys send path.

PDC evidence:
- Declared serial latency: 44.1 kHz = 58 samples; 48 kHz = 59 samples.
- Disabled M5 topology reports 0 samples.
- These are component/API latency declarations verified by `M5SignalPathTest`; integrated
  physical impulse alignment and production Live/Export M5 parity are `UNVERIFIED` because
  `configureM5()` has not yet been wired by T7.3.

Memory evidence (local prepared-capacity inspection, not aggregate acceptance):
- `sizeof(M5SignalPath)`: 3,034,568 bytes; heap-owned through `SignalPath::m5Path_`.
- Five stereo delay lines are prepared at 12/0/12/12/12 samples for the default 48 kHz
  enabled MicroDetune topology; raw delay storage is 192 float bytes (plus vector/object
  overhead; exact allocator overhead is unverified).
- `sizeof(SignalPath)`: 218,776 bytes excluding heap-owned M5 and vector backing storage.
- Per-track state: 13,296 bytes × 16 slots = 212,736 bytes inline; track scratch capacity is
  16 × 8,192 floats = 524,288 bytes when prepared.
- Seven new 2×4096 stereo float buses/scratch vectors (`keysBass`, `keysRiff`, `other`, `send`,
  `keysSend`, `m5Wet`, `vocalKey`) account for 229,376 bytes of float payload. Existing
  `vocalBus`/`keysBus` add 65,536 bytes. Exact allocator overhead and indirect M4 object
  allocations remain `UNVERIFIED`; aggregate 224 MiB compliance remains T7.4.

Numerical/RT evidence:
- Release CTest: 611/611 passed.
- M5 readiness/PDC tests: 5/5 passed (`M5SignalPathTest.*`).
- RT witnesses: 9/9 passed; calibrated allocation tests report zero allocations/frees during
  processing, including harmonic, Breath/Glue and Keys routing/tail witnesses.
- No independent M4 maxAbs parity measurement or integrated production Live/Export M5
  numerical parity measurement is available; mark both `UNVERIFIED`.

Required CI after push: standard `core-dsp Linux CI` jobs for clang-format, Release,
ASan+UBSan, TSan and Android debug APK. No storage profile marker is used.

Task state: `docs/tasks/M5-T7/STATUS.json`.
