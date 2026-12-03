# Spec 007: Channel EQ (HPF + 3-Band) & Master Limiter (`core-dsp`)

* **Milestone:** M3 (DSP Effects)
* **Branch:** `feat/007-channel-eq-master-limiter`
* **Status:** Ready for implementation
* **Related:** `docs/ARCHITECTURE.md`, `docs/TEST_STRATEGY.md`, `docs/specs/002-multitrack-mixer.md`

## 1. Цель

Реализовать в независимом C++20 модуле `core-dsp` базовую студийную обработку звука — поканальный
**HPF + 3-полосный EQ** (`ChannelEq`) и стерео-линкованный **Master Peak Limiter** (`MasterLimiter`),
а также обратно совместимо подключить их к `dsp::OfflineMixdown`, чтобы живой микшер (в Spec 008) и
оффлайн-экспорт WAV использовали идентичный DSP-код.

## 2. Архитектура и API (`core-dsp`)

### 2.1. `dsp::BiquadFilter` (`include/dsp/BiquadFilter.h`, `src/BiquadFilter.cpp`)

* Типы фильтров: `enum class BiquadType { Bypass, HighPass, LowShelf, Peaking, HighShelf };`
* Топология: **Direct Form II Transposed** с независимыми состояниями для левого и правого каналов
  (`z1L, z2L, z1R, z2R` плюс отдельные моно-состояния `z1M, z2M` для моно-дорожек) и защитой от
  денормалов (обнуление состояний при `|z| < 1e-20`).
* Коэффициенты: классические формулы **RBJ Audio EQ Cookbook** (расчёт в `double`; частота клэмпится
  в `[10.0, 0.45 * sampleRate]`, `Q >= 0.1`).
* Методы (все `noexcept`, без аллокаций):
  * `void configure(BiquadType type, double sampleRate, double freqHz, double q,
    double gainDb = 0.0) noexcept;`
  * `void reset() noexcept;`
  * `void processStereoInPlace(float* stereoInterleaved, size_t numFrames) noexcept;`
  * `void processMonoInPlace(float* mono, size_t numFrames) noexcept;`
  * `double magnitudeAt(double freqHz, double sampleRate) const noexcept;` — точная аналитическая
    амплитудная характеристика |H(e^{jω})| для построения графика АЧХ в UI и проверки в тестах.

### 2.2. `dsp::ChannelEq` (`include/dsp/ChannelEq.h`, `src/ChannelEq.cpp`)

* Параметры (POD-структура `ChannelEqParams`, по умолчанию полностью в bypass):

```cpp
struct ChannelEqParams {
    bool enabled = false;
    bool hpfEnabled = false;
    float hpfFreqHz = 80.0f;   // clamp [20.0f, 300.0f], Q = 0.7071
    float lowGainDb = 0.0f;    // Low Shelf @ 120 Hz, clamp [-12.0f, +12.0f]
    float midGainDb = 0.0f;    // Peaking @ midFreqHz, Q = 1.0, clamp [-12.0f, +12.0f]
    float midFreqHz = 1000.0f; // clamp [250.0f, 6000.0f]
    float highGainDb = 0.0f;   // High Shelf @ 8000 Hz, clamp [-12.0f, +12.0f]
};
```

* Цепочка из 4 каскадов `BiquadFilter`: HPF → LowShelf → MidPeak → HighShelf.
* Методы (все `noexcept`, без аллокаций и блокировок):
  * `void prepare(double sampleRate) noexcept;`
  * `void reset() noexcept;`
  * `void setParams(const ChannelEqParams& params) noexcept;` — пересчитывает коэффициенты только
    при изменении параметров или sampleRate; безопасна для вызова на границе блока в аудиопотоке.
  * `const ChannelEqParams& params() const noexcept;`
  * `void processStereoInPlace(float* stereoInterleaved, size_t numFrames) noexcept;` — при
    `enabled == false` мгновенный bit-exact passthrough; полосы с `|gainDb| < 1e-3f` и выключенный
    HPF пропускаются без лишней математики.
  * `void processMonoInPlace(float* mono, size_t numFrames) noexcept;` — моно-путь для моно-дорожек
    (обработка до микширования, панорама не искажается).
  * `float magnitudeDbAt(double freqHz) const noexcept;` — суммарная АЧХ в dB активных полос для
    отрисовки кривой EQ в Spec 008; при `enabled == false` возвращает `0.0f`.

### 2.3. `dsp::MasterLimiter` (`include/dsp/MasterLimiter.h`, `src/MasterLimiter.cpp`)

* Параметры (POD-структура `MasterLimiterParams`, по умолчанию выключен для обратной совместимости):

```cpp
struct MasterLimiterParams {
    bool enabled = false;
    float ceilingDb = -0.3f;   // clamp [-6.0f, 0.0f]
    float releaseMs = 80.0f;   // clamp [10.0f, 500.0f]
};
```

* Алгоритм (zero-latency, чтобы не добавлять задержку при овердаббинге):
  * Стерео-линкованный детектор пиков: `peak = max(|L|, |R|)`.
  * Мгновенная атака при `peak > ceilingLinear` (`targetGain = ceilingLinear / peak`), плавный
    экспоненциальный релиз
    (`releaseCoeff = exp(-1 / (releaseMs * 0.001 * sampleRate))`) при спаде уровня.
  * Применение одинакового gain к L и R (сохранение стереообраза) + финальный
    `clamp` в `[-ceilingLinear, +ceilingLinear]`.
* Методы (все `noexcept`, без аллокаций и блокировок):
  * `void prepare(double sampleRate) noexcept;`
  * `void reset() noexcept;`
  * `void setParams(const MasterLimiterParams& params) noexcept;`
  * `const MasterLimiterParams& params() const noexcept;`
  * `void processStereoInPlace(float* stereoInterleaved, size_t numFrames) noexcept;` — при
    `enabled == false` bit-exact passthrough и `lastGainReductionDb_ = 0.0f`.
  * `float lastGainReductionDb() const noexcept;` — максимальное ослабление в последнем
    обработанном блоке в dB, `<= 0.0f` (для индикатора GR в MixerScreen).

### 2.4. Обратно совместимое подключение в `dsp::OfflineMixdown`

* В `dsp::MixdownTrackSpec` добавить поле `ChannelEqParams eq{};` (по умолчанию `enabled = false`).
* В `dsp::OfflineMixdown::exportMixToWav` добавить опциональный параметр
  `const MasterLimiterParams& masterLimiter = {}` (со значением по умолчанию — все существующие
  вызовы и тесты компилируются без изменений).
* Внутри `exportMixToWav`:
  * подготовить `ChannelEq` для каждой дорожки (если `track.eq.enabled`), обрабатывать аудио дорожки
    до подачи в `dsp::Mixer` — моно-дорожку через `processMonoInPlace` до стерео-развёртывания,
    без искажения панорамы и без аллокаций в цикле блоков;
  * после `dsp::Mixer::mixBlock` (с masterGain) применить `MasterLimiter` (если
    `masterLimiter.enabled`) до подсчёта итогового `peakLinear` и записи в `WavWriter`.

## 3. Ограничения

* Все методы обработки `BiquadFilter`, `ChannelEq`, `MasterLimiter` — строго `noexcept`, без
  динамических аллокаций, мьютексов и I/O.
* `core-dsp` остаётся полностью независимым от Android SDK / Oboe.
* Сборка с `-Wall -Wextra -Wpedantic -Werror`, форматирование по `.clang-format`.

## 4. Критерии приёмки (Acceptance Criteria)

Новые юнит-тесты `core-dsp/tests/ChannelEqTest.cpp` и `core-dsp/tests/MasterLimiterTest.cpp` +
расширение `OfflineMixdownTest.cpp`:

* **Bypass:** `ChannelEq` и `MasterLimiter` с `enabled = false` дают bit-exact passthrough.
* **HPF (200 Гц):** ослабляет синус 40 Гц не менее чем на 12 dB и пропускает 2000 Гц в пределах
  ±0.5 dB.
* **Low / Mid / High EQ:** буст и срез (+6 dB / -6 dB) на 50 Гц, 1000 Гц и 12000 Гц дают ожидаемое
  изменение RMS, не затрагивая удалённые частоты.
* **Точность кривой АЧХ:** `ChannelEq::magnitudeDbAt(freqHz)` совпадает с реальным установившимся
  усилением синусоиды через `processStereoInPlace` в пределах ±0.5 dB на нескольких частотах.
* **MasterLimiter:**
  * сигнал ниже `ceilingDb` проходит без изменений (`lastGainReductionDb() == 0.0f`);
  * перегруженный сигнал (+6 dBFS / `2.0f`) жёстко ограничен в пределах `ceilingLinear` (+1e-5),
    `lastGainReductionDb() < -5.0f`;
  * стерео-линк: перегрузка только в левом канале ослабляет правый канал на ту же величину
    (сохраняется соотношение R / L);
  * после окончания пика усиление плавно восстанавливается к 0 dB за время порядка `releaseMs`.
* **Стабильность:** отсутствие NaN/Inf при резких сменах параметров, нулевых буферах, `nullptr` и
  длинных прогонах тишины (защита от денормалов).
* **OfflineMixdown:** тест на экспорт с активным `ChannelEq` (HPF режет бас) и тест на экспорт двух
  громких дорожек с активным `MasterLimiter` (итоговый `peakLinear <= ceilingLinear`).
* Все тесты `core-dsp` проходят в Release (`-Werror`), ASan+UBSan и TSan (`setarch -R`).
* `clang-format --dry-run --Werror` проходит без ошибок.
