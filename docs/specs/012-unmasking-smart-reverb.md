# Spec 012: Vocal–Synth Unmasking (`Static Carve` & `SidechainUnmasker`) and `SmartReverb` (`core-dsp`)

* **Milestone:** M4 (Smart Mixing, Vocal Assistant & Overdubbing)
* **Branch:** `feat/012-unmasking-smart-reverb`
* **Status:** Implemented
* **Related:** `docs/M4_SMART_MIXING.md` (§3, §5.1), `docs/specs/007-channel-eq-master-limiter.md`, `docs/specs/009-send-reverb-bus.md`, `docs/specs/011-fft-analyzer-dynamic-eq.md`

## 1. Цель
Реализовать в независимом C++20 модуле `core-dsp` два ключевых DSP-блока умного сведения:
1. **Vocal–Synth Unmasking (`dsp::SidechainUnmasker` + генератор `Static Carve`):** автоматический расчёт зеркальных вырезов для синтезатора из вокального LTAS (`dsp::FftAnalyzer`) и real-time sidechain динамическая эквализация синтезатора по огибающей вокала.
2. **`dsp::SmartReverb`:** современная обработка wet-шины поверх `dsp::StereoReverb` — `Pre-delay` (`15–40 мс`), `Abbey Road EQ` (`HPF 400–600 Гц` + `LPF 5–8 кГц` на wet) и `Sidechain Ducking` от сухого вокала.

## 2. Расширение `dsp::BiquadFilter` (обратно совместимое)
* В `core-dsp/include/dsp/BiquadFilter.h` и `src/BiquadFilter.cpp` добавить `BiquadType::LowPass` по формулам **RBJ Audio EQ Cookbook** (2-й порядок, 12 дБ/окт, единичное усиление на DC, `0` на Найквисте).
* Обновить `magnitudeAt(freqHz, sampleRate)` для `LowPass` (уже покрывается общей формулой по коэффициентам `b0,b1,b2,a1,a2`).
* Полная обратная совместимость со всеми существующими тестами `ChannelEqTest` и `DynamicBiquadEQTest`.

## 3. Vocal–Synth Unmasking (`include/dsp/SidechainUnmasker.h`, `src/SidechainUnmasker.cpp`)

### 3.1. Режимы и конфигурации
* Фиксированный максимум полос: `static constexpr size_t kMaxBands = 6;` (хранение в `std::array`, строго без аллокаций в real-time пути).
* Структуры:
  ```cpp
  enum class UnmaskingMode {
      Off = 0,
      StaticCarve = 1,
      SidechainDynamic = 2
  };

  struct StaticCarveBand {
      float frequencyHz = 1000.0f; // clamp [200.0f, 8000.0f]
      float gainDb = -3.0f;        // clamp [-12.0f, 0.0f]
      float q = 3.0f;              // clamp [0.5f, 10.0f]
      bool isActive = true;
  };

  struct SidechainBandConfig {
      float frequencyHz = 1000.0f;  // clamp [200.0f, 8000.0f]
      float q = 2.0f;               // clamp [0.5f, 10.0f]
      float thresholdDb = -18.0f;   // clamp [-60.0f, 0.0f]
      float ratio = 3.0f;           // clamp [1.0f, 20.0f]
      float attackMs = 5.0f;        // clamp [0.5f, 200.0f]
      float releaseMs = 50.0f;      // clamp [5.0f, 1000.0f]
      float maxReductionDb = -6.0f; // clamp [-18.0f, 0.0f]
      bool isActive = true;
  };
  ```

* Генератор Static Carve из LTAS (оффлайн, control/worker thread):
  ```cpp
  std::vector<StaticCarveBand> buildStaticCarveFromFormants(const FftAnalyzer::ProblemZones& zones, float defaultCutDb = -3.0f, float defaultQ = 3.0f);
  std::vector<SidechainBandConfig> buildSidechainBandsFromFormants(const FftAnalyzer::ProblemZones& zones, float thresholdDb = -18.0f, float ratio = 3.0f, float maxReductionDb = -5.0f);
  ```

### 3.2. Класс dsp::SidechainUnmasker
См. `include/dsp/SidechainUnmasker.h`.

* Алгоритм:
  * `Off`: мгновенный bit-exact passthrough, `lastBandReductionDb == 0.0f`.
  * `StaticCarve`: применяет каскад статических `BiquadFilter` (Peaking) к `synthInOut`; `vocalKey` не требуется.
  * `SidechainDynamic`: стерео-линкованный детектор огибающей на `vocalKey` для каждой активной полосы; при `levelDb > thresholdDb`: `reductionDb = max(maxReductionDb, -(levelDb - thresholdDb) * (1.0f - 1.0f / ratio))`; иначе 0.0f. Обновление коэффициентов `BiquadFilter` (Peaking) каждые 16 сэмплов или при `|deltaDb| >= 0.05f`.
  * Защита от денормалов (`|x| < 1e-20f -> 0.0f`).

## 4. dsp::SmartReverb (`include/dsp/SmartReverb.h`, `src/SmartReverb.cpp`)

### 4.1. Конфигурация и API
См. `include/dsp/SmartReverb.h`: `SmartReverbParams`, `SmartReverb`.

* Цепочка обработки в `processWetStereoInPlace`: `enabled` bypass, pre-delay (кольцевой стерео-буфер, выделенный в `prepare`), core `StereoReverb`, Abbey Road Wet EQ (HPF/LPF, Q=0.7071), sidechain ducking от dry key.
* Буферы pre-delay и `StereoReverb` выделяются один раз в `prepare(sampleRate)`.

## 5. Сборка и ограничения
* `core-dsp` остаётся полностью независимым от Android SDK / Oboe.
* Подключены `src/SidechainUnmasker.cpp` и `src/SmartReverb.cpp` в `core-dsp/CMakeLists.txt`.
* Guard-проверки в `app/src/main/cpp/CMakeLists.txt` расширены.
* Компиляция с `-Wall -Wextra -Wpedantic -Werror`, форматирование по `.clang-format`.

## 6. Критерии приёмки
Все критерии из задачи реализованы и покрыты тестами `SidechainUnmaskerTest` и `SmartReverbTest` (см. `core-dsp/tests/`).
