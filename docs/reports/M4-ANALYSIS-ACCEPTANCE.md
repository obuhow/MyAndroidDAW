# M4 Analysis Acceptance

**Candidate:** `0.4.0-m4-rc1` (versionCode 2)  
**Branch:** `feat/m4-spec014-smart-mixing`  
**Baseline:** `f588779a180738f07626237067366f236bfbd31d`  
**Scope:** additional FFT/LTAS tests and acceptance evidence only; no production DSP, Android, signing, preset, or project-schema changes.

## FFT / LTAS

`FftAnalyzer::computeLtas` returns `numBins()` dB magnitudes. Each analyzed frame applies a coherent-gain-normalized window, divides the one-sided FFT magnitude by `N` (doubles non-DC/non-Nyquist bins), averages **linear magnitudes** across frames, then converts that mean to dB. This is not mean power or a PSD, so the documented “white noise ≈ −3 dBFS” is not a valid expected level for this implementation: normalized per-bin magnitude decreases with FFT size. No scaling or padding behavior was changed.

The new fixed-seed (`std::mt19937`, seed `0x4d34414e`) noise coverage analyzes FFT sizes 2048/4096 at 48 kHz, with Hann and 75% overlap. It checks broadband low/high band consistency within 1 dB, short (32-FFT-duration) versus long (96-FFT-duration) linear-mean magnitude within 1.5 dB, expected frame count (381 for 96 FFT-duration input), and finite bins. A separate boundary-length case uses 44.1 kHz, and the bin-centered sine case uses 48 kHz. These are statistical tolerances rather than a requirement that a single window be spectrally flat; Hann windowing and correlated overlapped frames make a tighter single-window bound inappropriate.

For the same fixed seed at 48 kHz, independently measured band-mean results were:

| FFT | Long LTAS band mean | Short/long delta | Low/high band delta | Bin spacing |
|---:|---:|---:|---:|---:|
| 2048 | −31.1359 dBFS | +0.0106 dB | +0.0219 dB | 23.4375 Hz |
| 4096 | −34.1499 dBFS | −0.0055 dB | −0.0092 dB | 11.71875 Hz |

Short means were −31.1465 dBFS and −34.1443 dBFS respectively. These values are seed- and implementation-specific acceptance observations, not calibrated noise-floor specifications.

Additional tests cover empty, one-sample, `N−1`, `N`, `N+1`, non-hop-multiple and long inputs; the partial-window policy (one zero-padded frame only when input is shorter than `N`; otherwise only complete windows and discard an incomplete trailing window); silence at the −120 dB floor; impulse finiteness; bin-centered sine placement; sample-rate/bin spacing; and a 20 dB input reduction yielding a 20 dB LTAS reduction. No NaN/Inf was observed. There is no public frequency-axis accessor; the tested axis is the contract `bin * sampleRate / fftSize`.

**Real vocal WAV:** none was found among tracked repository assets or available local diagnostic material. No WAV was downloaded or fabricated. Therefore there is no WAV provenance/hash, independent FFT comparison, vocal LTAS CSV, or human-vocal spectral conclusion in this run. The real-vocal FFT criterion remains open.

## PitchTracker benchmark

No real-vocal recording with an independent F0 or note reference was available in the repository or permitted local materials. Accordingly, no synthetic signal or PitchTracker output is represented as a human-vocal benchmark. There are no benchmark-derived precision, recall, cents-error percentiles, octave-error, note-miss, or unvoiced false-positive figures to report. Existing deterministic sine/noise tests remain useful unit tests, but do not satisfy the M4 real-vocal criterion (>90% of reference notes within ±20 cents). The independent real-vocal note-accuracy criterion remains **OPEN / NOT RUN**; no production tracker defect was established and no algorithm changes were made.

## Android E2E

`adb` is installed, but `adb devices -l` returned no devices and no Android emulator executable was available. No instrumented Android test runner/E2E run was performed. A locally built APK, host JNI harness, or JVM fake bridge is not counted as Android E2E. The specified JNI/preset/band/intensity/project/SAF/MediaStore/permission/cancellation smoke sequence remains **OPEN / NOT RUN**.

## APK signing review (read-only)

- Local `~/.android/debug.keystore` exists and is the standard Android debug key. Its SHA-256 certificate fingerprint is `8b6291708d6bab8182938c028fe1d730f5a41c5719149c7b4e637b572adf576d`.
- The M4 integration record reports the published `v0.4.0-m4` APK fingerprint as `176e1878f4c42cfd2e876f59339d7772d77286c68e3c6ddb1e0898bcdc49abf3`. It differs from the local key. CI runners without an explicitly configured keystore generate/use their own debug key, explaining why separately built/published debug APKs can differ.
- No stable CI signing key is currently configured or confirmed as matching the already published APK. Signing configuration and credentials were not changed; no key was created.
- Recommendation for a future separately approved change: create/retain one release identity under secure ownership, encode the existing compatible keystore as a protected GitHub Actions secret (or use a managed signing service), and store the keystore password, key alias, and key password as separate Actions secrets or environment-scoped secrets. Decode only into a runner temporary file, restrict release signing to trusted protected-tag workflows, and never print/upload the key. Do not replace the published certificate: Android update compatibility requires the same signing identity (or a valid signing lineage). Until its private key is available and verified, do not promise in-place updates; different certificates can require uninstall/reinstall and risk local data.

## Verification results

| Check | Result |
|---|---|
| Release C++20, `-Wall -Wextra -Wpedantic -Werror` | PASS, 344/344 CTest |
| ASan + UBSan | PASS, 344/344 CTest |
| TSan (`setarch "$(uname -m)" -R` for build and ctest) | PASS, 344/344 CTest |
| Full CTest names across Release/ASan+UBSan/TSan | 344 entries in each; lists match |
| Original C++ suite | All 341 base tests retained; 3 additional FFT tests |
| `assembleDebug` | PASS |
| `testDebugUnitTest` | PASS; 24 JUnit XML files: 190 tests, 0 failures, 0 errors, 0 skipped |
| `clang-format --dry-run --Werror` (changed C++ test) | PASS |
| `git diff --check` | PASS |

The three added GoogleTests are:

1. `FftAnalyzerTest.WhiteNoiseHasStableBroadbandSpectrumAtSupportedSizes`
2. `FftAnalyzerTest.BoundaryLengthsAndIncompleteTailFollowFullWindowContract`
3. `FftAnalyzerTest.BinCenteredSineAndInputLevelScalingAreConsistent`

No historical PCM matrices T5–T10 were rerun and no product requirements or tolerances were loosened.

## M4 acceptance matrix

| Criterion | Status |
|---|---|
| Deterministic FFT/LTAS noise and boundary coverage | **PASS** (host; detailed above) |
| FFT/LTAS against real human-vocal WAV | **OPEN / NOT RUN** (no permitted fixture) |
| PitchTracker >90% real-vocal reference notes within ±20 cents | **OPEN / NOT RUN** (no recording plus independent note reference) |
| Android JNI/SAF/MediaStore E2E | **OPEN / NOT RUN** (no ready emulator/device/test runner) |
| C++ Release, ASan/UBSan, TSan gates | **PASS** |
| Kotlin unit tests and APK assembly | **PASS** |
| Stable signature/installed APK update compatibility | **OPEN** (published and local certs differ; stable key unavailable) |
| Xiaomi Pad 7 + Scarlett Solo HIL | **OPEN / NOT RUN** |

Remaining release/HIL items include real-vocal spectral and note-reference acceptance, Android E2E, physical duplex/latency/drift and recording checks, USB disconnect/reconnect, sustained 48 kHz/256 duplex/xrun observation, and visual/acoustic HIL.

## Publication

This report was prepared on the requested feature branch. Push, final remote SHA verification, GitHub Actions run/job verification and artifact links must be recorded after publication of the resulting commit. In the current shell, `gh` is unavailable; therefore remote CI status, the final workflow's five jobs, uploaded APK/JUnit artifacts, and artifact URLs are not claimed here.
