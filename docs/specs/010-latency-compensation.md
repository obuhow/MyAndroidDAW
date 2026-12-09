# Spec 010: Round-Trip Latency Compensation & Per-Device Calibration

* **Milestone:** M3 (Latency & Calibration)
* **Branch:** `feat/010-latency-compensation`
* **Status:** Implemented

## 1. Goal
Compensate round-trip capture/playback latency when placing recorded takes on the timeline, and persist per-input-device manual/auto calibration.

## 2. Core formula

Both streams provide timestamps on `CLOCK_MONOTONIC`. Let:

- `Ci`, `Ti`: input timestamp position in input frames and time in nanoseconds.
- `Co`, `To`: output timestamp position in output frames and time in nanoseconds.
- `C`: input stream frame of the first complete frame accepted by the take's capture queue.
- `O`, `P`: output stream frame and project frame rendered at the beginning of a callback
  in the same transport generation as `C`.
- `Ri`, `Ro`, `Rp`: actual callback input rate, actual callback output rate and project
  rate, respectively, in frames per second.
- `F`: uncorrected project position: native playhead at first acceptance for a running
  transport, or the user's start position for a take started from Stop.

```text
captureTimeRelativeToO = (Ti - To) / 1e9 + (C - Ci) / Ri + (Co - O) / Ro
Pcapt                  = P + Rp * captureTimeRelativeToO
autoOffsetFrames       = llround((F - P) - Rp * captureTimeRelativeToO)
manualOffsetFrames     = llround(manualOffsetMs * Rp / 1000)
appliedAuto            = autoEnabled && autoAvailable ? autoOffsetFrames : 0
clipStartFrame         = max(0, F - appliedAuto - manualOffsetFrames)
```

The time difference is in seconds; positive values place the capture later than `P`.
Positive automatic or manual offsets move the clip earlier. With automatic alignment
enabled and available, subtracting `autoOffsetFrames` from `F` is equivalent to placing
the first captured frame at `Pcapt` to within one frame of rounding. Both stream delays
are already represented by the time mapping; no additional latency is subtracted.
Manual offset always applies and is bounded to −50…+100 ms.

## 3. Native / JNI and invalidation

Callbacks count frames from stream start. The input callback publishes the first
accepted frame, fallback position and generation together; the output callback
publishes its stream/project anchor as a versioned atomic snapshot. Seek and Rewind
are consumed at an output block boundary. Record reuses running playback with no
seek or restart; it uses the stopped position only when starting a monitor stream.

The control path queries the timestamps and checks both against the current generation,
actual stream rates, callback boundaries and stream frame counters. Timestamps must
be nonnegative in frame position, have monotonic times no more than 250 ms old, and
progress consistently between polls (2 ms jitter allowance plus 2000 ppm). The first
usable pair fixes the correction for that take; acquiring it requires the first input
frame to be within half a second of the input timestamp position. Later polls must
still validate the clocks. No full-take extrapolation or drift correction is performed.

Seek, Rewind, Stop, stream closure/replacement, disconnect and route/rate changes
invalidate the anchors. Missing, stale, contradictory or mismatched clock data gives
`autoAvailable = false` and manual-only placement; it does not by itself reject a
recording. An output-only latency estimate is insufficient. The final position is
computed before the input stream is closed and returned via JNI after Stop.

## 4. Storage

`LatencyCalibrationStore` keeps the SharedPreferences JSON fields `deviceId`,
`manualOffsetMs`, `autoEnabled`, and `autoOffsetFrames`. The key is scoped to input
device + route + sample rate. The route uses the actual Oboe input/output device IDs,
Android device type/address/product identity and capture profile. It is verified when
the duplex stream opens. Unidentified routes allow manual edits in the current session
but do not persist them across configurations. Legacy `device_<id>` records lack
output route and rate information; they remain on disk and are not applied to an
unverified configuration. A missing or damaged entry restores defaults.

A saved `autoOffsetFrames` is a calibration value for display and persistence. It
does not validate a new stream, and it is not applied in place of a current pair of
timestamps.

## 5. UI
`DiagnosticsSheet` provides an auto-latency toggle, auto offset readout, total offset readout, and the existing manual slider (-50..+100 ms).

## 6. Project rate and media

The studio timeline is 48 kHz. Import uses the existing offline resampler, and
native clip admission checks the WAV header even during playback. Input, monitor and
playback must expose 48 kHz PCM to the engine; a stream opened at another callback
rate is rejected before recording or mixing. Takes are stored at the capture rate
(therefore also 48 kHz), and alignment changes only the clip start metadata.
