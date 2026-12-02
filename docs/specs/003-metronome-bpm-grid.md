# Spec 003: Sample-Accurate Metronome & BPM Grid (`core-dsp`)

* **Milestone:** M2 (Timeline & Rhythm)
* **Branch:** `feat/003-metronome-bpm-grid`
* **Status:** Ready for implementation

## 1. Цель
Реализовать в независимом C++20 модуле `core-dsp` математику музыкальной сетки (`TempoGrid`: конвертация `frames ↔ Bar.Beat.Tick`, привязка `Snap`) и lock-free сэмпл-точный синтезируемый метроном (`Metronome`) с акцентом сильной доли, чтобы подготовить детерминированное ядро таймлайна до интеграции в Android UI.

## 2. Интерфейс и архитектура (`core-dsp`)

### 2.1. `dsp::TempoGrid` (`include/dsp/TempoGrid.h`, `src/TempoGrid.cpp`)
* Константы:
  * `kMinBpm = 20.0`, `kMaxBpm = 300.0`, `kDefaultBpm = 120.0`
  * `kTicksPerBeat = 960` (стандартное разрешение PPQN для точного отображения `Bar.Beat.Tick`)
* Типы:
  * `struct TimeSignature { uint32_t numerator = 4; uint32_t denominator = 4; };`
    * Валидация/клэмп: `numerator` в `[1, 16]`, `denominator` из `{2, 4, 8, 16}` (невалидный `denominator` приводится к `4`).
  * `struct BarBeatTick { int64_t bar = 1; int32_t beat = 1; int32_t tick = 0; };` (`bar` и `beat` — 1-based, `tick` — `0..959`).
  * `enum class SnapDivision { Bar, Beat, HalfBeat, QuarterBeat };`
* Формула длительности доли (в `double` для исключения дрейфа):
  * `framesPerBeat = (sampleRate * 60.0 / bpm) * (4.0 / static_cast<double>(denominator))`
  * `framesPerBar = framesPerBeat * static_cast<double>(numerator)`
* Методы `class TempoGrid` (все `noexcept`, без аллокаций):
  * Конструктор `TempoGrid(double sampleRate = 48000.0, double bpm = kDefaultBpm, TimeSignature sig = {}) noexcept;`
  * Сеттеры/геттеры: `setSampleRate`, `setBpm`, `setTimeSignature`, `sampleRate`, `bpm`, `timeSignature`, `framesPerBeat`, `framesPerBar`.
  * `BarBeatTick frameToBarBeatTick(int64_t frame) const noexcept;` (для `frame <= 0` возвращает `{1, 1, 0}`).
  * `int64_t barBeatTickToFrame(BarBeatTick pos) const noexcept;` (использует `std::llround`, для `bar < 1` или `beat < 1` клэмпит к `0`).
  * `int64_t snapFrame(int64_t frame, SnapDivision division) const noexcept;` (привязка к ближайшей линии сетки: `Bar`, `Beat`, `1/2 Beat`, `1/4 Beat`; не возвращает отрицательные значения).

### 2.2. `dsp::Metronome` (`include/dsp/Metronome.h`, `src/Metronome.cpp`)
* Lock-free параметры (через `std::atomic` с `memory_order_relaxed` — безопасны для изменения из UI-потока во время работы аудиопотока):
  * `setEnabled(bool enabled) noexcept` / `isEnabled() const noexcept`
  * `setBpm(double bpm) noexcept` / `bpm() const noexcept`
  * `setTimeSignature(TimeSignature sig) noexcept` / `timeSignature() const noexcept`
  * `setGain(float gain) noexcept` (клэмп `[0.0f, 1.0f]`, дефолт `0.5f`) / `gain() const noexcept`
* Методы аудиопотока (строго `noexcept`, без аллокаций, мьютексов и I/O):
  * `void prepare(double sampleRate) noexcept;`
  * `void reset() noexcept;` (сбрасывает активную фазу клика)
  * `void mixIntoStereo(float* outStereoInterleaved, size_t numFrames, int64_t startFrame) noexcept;`
    * **Сэмпл-точная логика:** для диапазона `[startFrame, startFrame + numFrames)` вычисляет, попадает ли граница доли (`k * framesPerBeat`, `k >= 0`) внутрь текущего блока.
    * На точном смещении `sampleOffset` внутри блока запускает клик:
      * **Сильная доля (акцент, `k % numerator == 0`):** синус `1500 Hz` с короткой экспоненциальной огибающей (`~20 ms`, пик `1.0`).
      * **Слабая доля (`k % numerator != 0`):** синус `1000 Hz` с экспоненциальной огибающей (`~20 ms`, пик `0.7`).
    * Аддитивно суммирует сигнал клика (`sample * gain`) в оба канала `L` и `R` буфера `outStereoInterleaved`.
    * Если `enabled == false` (или `outStereoInterleaved == nullptr`, или `numFrames == 0`, или `startFrame < 0`), буфер не модифицируется (при выключении активный хвост клика либо чисто затухает, либо сразу сбрасывается без `NaN`/`Inf`).

## 3. Ограничения
* Все методы обработки `TempoGrid` и `Metronome` — строго `noexcept`, без динамических аллокаций, блокировок и файлового I/O.
* `core-dsp` остаётся полностью независимым от Android SDK / Oboe.
* Сборка с `-Wall -Wextra -Wpedantic -Werror`, форматирование по `.clang-format`.

## 4. Критерии приёмки (Acceptance Criteria)
1. Новые юнит-тесты `core-dsp/tests/TempoGridTest.cpp` и `core-dsp/tests/MetronomeTest.cpp` проверяют:
   * Точность `framesPerBeat` / `framesPerBar` для `48 kHz` / `44.1 kHz`, разных темпов (`60`, `120`, `128.5`, `174 BPM`) и размеров (`4/4`, `3/4`, `6/8`).
   * Round-trip `frame ↔ BarBeatTick` (включая границы тактов, `frame == 0`, отрицательные значения, клэмп невалидного `BPM` и `TimeSignature`).
   * `snapFrame` для всех `SnapDivision` (`Bar`, `Beat`, `HalfBeat`, `QuarterBeat`).
   * **Сэмпл-точность метронома:** при `48 kHz`, `120 BPM`, `4/4` (1 доля = ровно `24000` сэмплов) клики начинаются ровно на фреймах `0`, `24000`, `48000`, `72000`, `96000` — в том числе при «кривых» размерах блока (`numFrames = 192`, `256`, `511`, `1024`).
   * **Акцент сильной доли:** амплитуда и/или частота (число пересечений нуля) клика на доле 1 (`bar start`) отличается от долей 2–4 в `4/4` и долей 2–3 в `3/4`.
   * **Длительный прогон без дрейфа:** прогон 60 секунд при дробном `framesPerBeat` (например, `127 BPM` при `48 kHz`) не накапливает ошибку позиционирования более `±1` сэмпла.
   * **Инварианты сигнала:** при `enabled == false` выходной буфер не меняется; при `enabled == true` нет `NaN`/`Inf`, значения строго в пределах `[-gain, +gain]` на пустом буфере; параллельная смена BPM/TimeSignature из другого потока под TSan проходит без data race.
2. Все тесты `core-dsp` проходят в **Release** (`-Werror`), **ASan+UBSan** и **TSan** (`setarch -R`).
3. `clang-format --dry-run --Werror` проходит без ошибок.
