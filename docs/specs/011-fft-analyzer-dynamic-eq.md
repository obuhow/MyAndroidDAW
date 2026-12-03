# Spec 011: FFT Analyzer & Dynamic Biquad EQ (`core-dsp`)

* **Milestone:** M4 (Smart Mixing)
* **Branch:** `feat/011-fft-analyzer-dynamic-eq`
* **Status:** Implemented
* **Related:** `docs/ARCHITECTURE.md`, `docs/M4_SMART_MIXING.md`, `docs/specs/007-channel-eq-master-limiter.md`

## 1. Цель

Добавить в независимый C++20 модуль `core-dsp`:
- `dsp::FftAnalyzer` — итеративный Radix-2 Cooley-Tukey FFT с окнами Hann/Blackman-Harris, накопление LTAS в dB, детекция проблемных зон.
- `dsp::DynamicBiquadEQ` — частотно-селективная динамика на базе `BiquadFilter` с детектором огибающей.
- Новый тип `BiquadType::BandPass` в `BiquadFilter`.

## 2. API

### 2.1 `dsp::BiquadFilter`

Добавлено значение `BiquadType::BandPass` (RBJ band-pass, unity gain at centre).

### 2.2 `dsp::FftAnalyzer`

См. `include/dsp/FftAnalyzer.h`: конфигурируемые `fftSize` (степень двойки), `hopSize`, окно, `sampleRate`. Методы `compute`/`analyze`/`computeLtas`, `spectrogram`/`getSpectrogramFrames`, `detectProblemZones`.

### 2.3 `dsp::DynamicBiquadEQ`

См. `include/dsp/DynamicBiquadEQ.h`: `DynamicBandConfig`, `setBands`, `prepare`, `process`, `getFrequencyResponse`, RT-safe.

## 3. Ограничения

- `core-dsp` не зависит от Android SDK/Oboe.
- Strict C++20, `-Wall -Wextra -Wpedantic -Werror`.
- RT-безопасность `DynamicBiquadEQ::process` (без аллокаций/блокировок/I/O).
