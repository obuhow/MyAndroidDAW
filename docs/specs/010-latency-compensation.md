# Spec 010: Round-Trip Latency Compensation & Per-Device Calibration

* **Milestone:** M3 (Latency & Calibration)
* **Branch:** `feat/010-latency-compensation`
* **Status:** Implemented

## 1. Goal
Compensate round-trip capture/playback latency when placing recorded takes on the timeline, and persist per-input-device manual/auto calibration.

## 2. Core formula
`totalOffsetFrames() = (autoEnabled && autoAvailable ? autoOffsetFrames : 0) + manualOffsetFrames()`

where `manualOffsetFrames() = std::llround(manualOffsetMs * sampleRate / 1000.0)`.

The manual offset always contributes, even when the automatic estimate is unavailable.

## 3. Native / JNI
`AudioEngine` tracks `autoLatencyEnabled`, `autoLatencyAvailable`, `autoLatencyOffsetFrames`, `manualLatencyOffsetMs`, and `latencySampleRate`. It exposes `setAutoLatencyEnabled`, `isAutoLatencyEnabled`, `autoLatencyOffsetFrames`, `autoLatencyAvailable`, `totalLatencyOffsetFrames`, and `computeClipStartFrame(engineFrameAtRecordStart)`.

## 4. Storage
`LatencyCalibrationStore` persists `manualOffsetMs`, `autoEnabled`, and `autoOffsetFrames` per device id in SharedPreferences.

## 5. UI
`DiagnosticsSheet` provides an auto-latency toggle, auto offset readout, total offset readout, and the existing manual slider (-50..+100 ms).

## 6. Recording alignment
Recorded clip start frames are computed as `engineFrameAtRecordStart - totalOffsetFrames()` via `StudioSession.computeClipStartFrame`.
