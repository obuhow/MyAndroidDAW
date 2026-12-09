# M4 — Smart Mixing, Vocal Assistant & Overdubbing

> **Статус:** реализация M4 завершена; кандидат `0.4.0-m4-rc1`. Go/No-Go из пяти комплексных проверок разрешает начать разработку M5, но не означает полного принятия релиза. Расширенная Android JNI/SAF/MediaStore E2E и физическая HIL-приёмка остаются открытыми и выполняются параллельно M5. См. [Go/No-Go](qa/runs/test-run-m4-go-no-go.md), [расширенный план](qa/runs/test-run-m4-rc1.md) и [E2E-сессии](E2E_SESSIONS.md). Результаты host/JVM и сборки Android APK — в [FIX-7](reports/M4-FINAL-FIX-7.md).
>
> **Зависимости:** M1 (Audio Core), M2 (Timeline & Rhythm), M3 (Mixing & Presets)  
> **Связанные документы:** [PRD](PRD.md), [Архитектура](ARCHITECTURE.md), [Стратегия тестирования](TEST_STRATEGY.md)

---

## 1. Full-Duplex Overdubbing & Recording Metronome

### 1.1 Цели
- Одновременное воспроизведение существующих дорожек (минус, синтезатор, ранее записанные дубли) **во время** записи новой дорожки.
- Сэмпл-точный метроном, слышимый **только в выходном миксе** (наушники/мониторы), **без просачивания** в записываемый WAV-файл.
- Автоматическая компенсация round-trip latency + ручная поправка в мс, сдвигающая записанный клип точно в сетку.

### 1.2 Архитектура Full-Duplex потока

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                         Oboe Duplex Engine (M1)                             │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  INPUT CALLBACK (capture)                              OUTPUT CALLBACK      │
│  ─────────────────────────                             ─────────────────    │
│  • Получает interleaved stereo от USB                • Собирает playback   │
│  • InputRouter → выбранный канал (Mono1/2, Stereo)   • Mixer: существующие│
│  • Записывает в capture SPSC queue                   •   клипы + метроном │
│  • НЕ делает file I/O                                • DSP цепь (EQ/Comp/  │
│                                                      •   Reverb/Limiter)    │
│                                                      • Метроном: генериру- │
│                                                      •   ется в C++ на     │
│                                                      •   точных sample    │
│                                                      •   frames (M2)      │
│                                                      • Только в output!   │
└─────────────────────────────────────────────────────────────────────────────┘
```

**Ключевое правило:** метроном и существующие дорожки микшируются **только в output callback**. Capture callback получает «чистый» вход без метронома.

### 1.3 Latency Compensation (Round-Trip)

#### Автоматическая оценка
- Control/latency service периодически вызывает `AudioStream::getTimestamp(CLOCK_MONOTONIC, &framePosition, &timeNanoseconds)` вне audio callback.
- Валидная пара `(framePosition, timeNanoseconds)` задаёт отображение capture frame clock → monotonic time.
- В момент capture-блока timestamp snapshot сопоставляется с engine/project frame clock → автоматическое смещение захвата в **frames**.
- Результат хранится в `int64_t autoOffsetFrames`. При discontinuity / error / sample-rate change — инвалидируется, флаг `autoAvailable = false`.

#### Ручная поправка
- UI хранит `float manualOffsetMs` (положительное = сдвиг материала **раньше**, отрицательное = **позже**).
- При коммите take: `totalOffsetFrames = autoOffsetFrames + round(manualOffsetMs * sampleRate / 1000)`.
- Позиция записи клипа вычисляется целыми frames: `clipStartFrame = engineFrameAtRecordStart - totalOffsetFrames`.
- Изменение `manualOffsetMs` не меняет исходный WAV; поправка хранится в take/clip metadata.

#### Валидация на железе
- Loopback-тест: генерация click → захват → измерение фазового смещения → калибровка `manualOffsetMs` под конкретную связку Pad 7 + Scarlett Solo.
- Значения привязываются к `deviceId + route + sampleRate` и сбрасываются при смене конфигурации.

### 1.4 API (native, C++20)

```cpp
// core-dsp/include/dsp/OverdubEngine.h
struct OverdubConfig {
    int32_t sampleRate = 48000;
    int32_t framesPerBlock = 256;
    int32_t metronomeClickFrames = 4800; // длительность клика ~100 мс
    float metronomeGainDb = -6.0f;
};

struct LatencyState {
    int64_t autoOffsetFrames = 0;
    bool autoAvailable = false;
    float manualOffsetMs = 0.0f;
    int64_t totalOffsetFrames() const {
        return autoOffsetFrames + (autoAvailable ? static_cast<int64_t>(std::llround(manualOffsetMs * sampleRate / 1000.0)) : 0);
    }
    int32_t sampleRate = 48000;
};

class OverdubEngine {
public:
    explicit OverdubEngine(const OverdubConfig& cfg);
    ~OverdubEngine();

    // Вызывается из Oboe input callback
    void processCapture(const float* inputInterleaved, int32_t frames, int64_t captureFramePosition);

    // Вызывается из Oboe output callback
    // playbackBuffers: уже подготовленные микшированные существующие дорожки (in/out)
    // metronomePhase: вход/выход — фаза метронома в sample frames
    void processPlayback(float* outputInterleaved, int32_t frames,
                         const float* const* playbackTrackBuffers, int32_t numTracks,
                         int64_t& metronomePhase, int64_t engineFramePosition);

    // Control thread
    void updateLatencyState(const LatencyState& state);
    void setMetronomeEnabled(bool enabled);
    void setMetronomeGainDb(float gainDb);
    void setClickSound(const float* samples, int32_t numFrames); // предзагруженный клик

    // Для commit take
    int64_t computeClipStartFrame(int64_t engineFrameAtRecordStart) const;

private:
    // SPSC queues, preallocated buffers, click ring buffer, state atomics
};
```

---

## 2. Spectral Analysis (FFT / LTAS) & Dynamic EQ

### 2.1 Radix-2 FFT в `core-dsp`
- Реализация: итеративный Radix-2 Cooley-Tukey (in-place, bit-reversal), **без рекурсии**, **без аллокаций** в процесссинге.
- Размеры: 2048, 4096 точек (конфигурируемы при инициализации; буферы выделяются один раз).
- Оконная функция: Hann (или Blackman-Harris для лучшего динамического диапазона).
- Работает в **оффлайн/фоновом режиме** (worker thread), не в real-time callback.

```cpp
// core-dsp/include/dsp/FftAnalyzer.h
class FftAnalyzer {
public:
    enum class WindowType { Hann, BlackmanHarris };
    struct Config {
        int32_t fftSize = 4096;        // степень двойки: 2048 или 4096
        int32_t hopSize = 1024;        // перекрытие 75%
        WindowType window = WindowType::Hann;
        int32_t sampleRate = 48000;
    };

    explicit FftAnalyzer(const Config& cfg);
    ~FftAnalyzer();

    // Оффлайн: обрабатывает весь буфер, накапливает LTAS (Long-Term Average Spectrum)
    // Возвращает magnitude spectrum в dB (size = fftSize/2 + 1)
    std::vector<float> computeLtas(const float* input, int64_t numFrames);

    // Доступ к промежуточным кадрам для визуализации спектрограммы
    const std::vector<std::vector<float>>& getSpectrogramFrames() const;

    // Детекция проблемных зон на LTAS
    struct ProblemZones {
        bool boom_150_300 = false;       // бубнёж 150–300 Гц
        bool resonance_500_1000 = false; // резонансы 500–1000 Гц
        bool sibilance_6k_9k = false;    // сибилянты 6–9 кГц
        std::vector<std::pair<float,float>> formantPeaks; // (freq Hz, magnitude dB)
    };
    ProblemZones detectProblemZones(const float* ltasDb) const;

private:
    Config cfg_;
    std::vector<float> window_;
    std::vector<float> realBuf_, imagBuf_;
    std::vector<std::vector<float>> spectrogram_; // для UI
    void bitReverseReorder(float* real, float* imag) const;
    void radix2Fft(float* real, float* imag) const; // in-place
};
```

### 2.2 DynamicBiquadEQ
Комбинация **Biquad-фильтра** (TDF-II) + **детектора огибающей** (peak/RMS) для частотно-селективной компрессии/экспансии.

```cpp
// core-dsp/include/dsp/DynamicBiquadEQ.h
struct DynamicBandConfig {
    float frequencyHz = 1000.0f;   // центральная частота
    float q = 1.0f;                // Q-фактор
    float thresholdDb = -20.0f;    // порог срабатывания детектора
    float ratio = 2.0f;            // ratio > 1 = компрессия, < 1 = экспансия
    float attackMs = 10.0f;
    float releaseMs = 100.0f;
    float depthDb = -6.0f;         // макс. ослабление (отрицательное) или усиление
    bool isActive = true;
};

struct DynamicBiquadState {
    float z1 = 0.0f, z2 = 0.0f;    // TDF-II state
    float env = 0.0f;              // envelope detector state
    float coeffs[5] = {};          // b0,b1,b2,a1,a2 (a0=1)
    float attackCoeff = 0.0f;
    float releaseCoeff = 0.0f;
};

class DynamicBiquadEQ {
public:
    explicit DynamicBiquadEQ(int32_t sampleRate, int32_t maxChannels = 2);
    ~DynamicBiquadEQ();

    void setBands(const std::vector<DynamicBandConfig>& bands);
    void prepare(int32_t maxBlockFrames); // выделяет временные буферы

    // Real-time safe: только bounded arithmetic
    void process(float** channelBuffers, int32_t numChannels, int32_t frames);

    // Для UI/анализа
    std::vector<float> getFrequencyResponse(int32_t numPoints = 512) const;

private:
    int32_t sampleRate_;
    int32_t maxChannels_;
    std::vector<DynamicBandConfig> bands_;
    std::vector<DynamicBiquadState> states_; // [band][channel]
    std::vector<float> tempBuffer_;
};
```

**Параметризация под вокальные проблемы:**
| Проблема | Частота | Q | Threshold | Ratio | Depth | Назначение |
|---|---|---|---|---|---|---|
| Бубнёж | 200 Гц | 1.5 | -24 дБ | 3:1 | -4 дБ | Убираем гулкость |
| Резонанс | 600 Гц | 2.5 | -20 дБ | 4:1 | -5 дБ | Коробчатость |
| Сибилянты | 7.5 кГц | 1.8 | -18 дБ | 5:1 | -6 дБ | Де-эссер |

---

## 3. Vocal–Synth Unmasking (Взаимная эквализация голоса и клавиш)

Две стратегии, работающие **параллельно** или **по выбору пользователя**.

### 3.1 Режим Static Carve (статические зеркальные вырезы)
1. `FftAnalyzer::computeLtas(vocalTrack)` → LTAS вокала.
2. `detectProblemZones()` + извлечение **основных формант** (пики в 500–4000 Гц).
3. На дорожке синтезатора создаются **статические Biquad-вырезы** (Parametric EQ полосы):
   - Центр = форманта вокала ± небольшое смещение
   - Gain = -2…-4 дБ (настраиваемо)
   - Q = 2–4 (узкие вырезы для читаемости)
4. Пресет сохраняется в JSON вместе с EQ-пресетом синтезатора.

```json
// Пример фрагмента пресета Static Carve
{
  "unmasking": {
    "mode": "static_carve",
    "vocalFormants": [720, 1240, 2650],
    "synthCuts": [
      { "freq": 720, "gainDb": -3.0, "q": 3.0 },
      { "freq": 1240, "gainDb": -2.5, "q": 2.5 },
      { "freq": 2650, "gainDb": -3.5, "q": 3.5 }
    ]
  }
}
```

### 3.2 Режим Sidechain Dynamic EQ (динамическое прижатие по огибающей вокала)
- **Source (key input):** вокальная дорожка → `EnvelopeFollower` (RMS/peak, attack 5 мс, release 50 мс).
- **Target:** дорожка синтезатора → `DynamicBiquadEQ` с полосами в зонах формант/читаемости.
- Детектор огибающей вокала управляет **gain reduction** динамических полос на синтезаторе:
  - Вокал звучит → синтезатор прижимается в конфликтующих частотах.
  - Пауза вокала → синтезатор возвращается к полному спектру.
- Параметры для каждой полосы: `threshold`, `ratio`, `attack`, `release`, `depth` (макс. ослабление).

```cpp
// core-dsp/include/dsp/SidechainUnmasker.h
struct SidechainBandConfig {
    float frequencyHz = 1000.0f;
    float q = 2.0f;
    float thresholdDb = -18.0f;  // порог огибающей вокала
    float ratio = 3.0f;          // насколько прижимать
    float attackMs = 5.0f;
    float releaseMs = 50.0f;
    float maxReductionDb = -6.0f; // предел прижатия
};

class SidechainUnmasker {
public:
    explicit SidechainUnmasker(int32_t sampleRate);
    ~SidechainUnmasker();

    void setBands(const std::vector<SidechainBandConfig>& bands);
    void prepare(int32_t maxBlockFrames);

    // Real-time: vocalBuffer = ключевой сигнал, synthBuffer = обрабатываемый
    // Оба stereo interleaved или mono (numChannels одинаков)
    void process(const float* vocalBuffer, float* synthBuffer,
                 int32_t numChannels, int32_t frames);

    // Для UI: текущие gain reduction по полосам (дB)
    std::vector<float> getCurrentReductionDb() const;

private:
    int32_t sampleRate_;
    std::vector<SidechainBandConfig> bands_;
    std::vector<DynamicBiquadState> dynEqStates_; // per band per channel
    std::vector<float> vocalEnvState_;            // envelope follower state
    std::vector<float> tempVocalMono_;            // downmix vocal to mono for detection
};
```

**Ключевой момент:** sidechain-сигнал (вокал) **не меняется**, меняется только целевой сигнал (синтезатор). Оба потока проходят через общий `process()` вызов в audio callback.

---

## 4. Vocal Pitch Tracker (MIDI + Cents)

### 4.1 Алгоритм: YIN / MPM (McLeod Pitch Method)
- Чистый C++20, **без ML**, **без тяжёлых зависимостей**.
- YIN — автокорреляционный метод с cumulative mean normalized difference function.
- MPM — Normalized Squared Difference Function (NSDF) + parabolic interpolation.
- Выбор алгоритма: конфигурируемый при инициализации (`PitchTracker::Algorithm::YIN` или `MPM`).
- Работает на **моно** сигнале (downmix stereo → mono).
- Блок: 2048 сэмплов @ 48 кГц (~43 мс), hop 512 сэмплов (~10.7 мс) → ~93 обновления/сек.

### 4.2 Конвертация в MIDI + Cents

$$ f_0 \text{ (Hz)} \rightarrow \text{MIDI} = 69 + 12 \cdot \log_2\left(\frac{f_0}{440}\right) $$
$$ \text{Cents} = 100 \cdot (\text{MIDI} - \lfloor \text{MIDI} \rceil) $$

- Ближайшая MIDI-нота: `round(MIDI)` → integer 0–127.
- Точное отклонение в центах: `(MIDI - nearestNote) * 100`.
- Confidence measure (YIN: 1 - minDifference; MPM: max NSDF) → фильтрация ложных срабатываний.

### 4.3 API

```cpp
// core-dsp/include/dsp/PitchTracker.h
class PitchTracker {
public:
    enum class Algorithm { YIN, MPM };

    struct Config {
        Algorithm algo = Algorithm::MPM;
        int32_t sampleRate = 48000;
        int32_t frameSize = 2048;
        int32_t hopSize = 512;
        float minFreqHz = 55.0f;   // A1
        float maxFreqHz = 1760.0f; // A6
        float confidenceThreshold = 0.7f;
    };

    struct Result {
        bool voiced = false;
        float freqHz = 0.0f;
        int32_t midiNote = -1;      // 0-127, -1 = unvoiced
        float centsDeviation = 0.0f; // -50...+50
        float confidence = 0.0f;     // 0-1
        int64_t frameIndex = 0;      // sample frame of this analysis frame
    };

    explicit PitchTracker(const Config& cfg);
    ~PitchTracker();

    // Оффлайн/фоновый: обрабатывает весь буфер, возвращает вектор результатов по hop
    std::vector<Result> processOffline(const float* input, int64_t numFrames);

    // Real-time (опционально): по одному hop-блоку
    // Возвращает true если есть новый результат
    bool processBlock(const float* input, int32_t frames, Result& outResult);

    // Для UI: получить все результаты последнего offline прогона
    const std::vector<Result>& getLastResults() const;

private:
    Config cfg_;
    std::vector<float> buffer_;
    std::vector<Result> lastResults_;
    // YIN/MPM working buffers
    std::vector<float> yinBuffer_;
    std::vector<float> nsdfBuffer_;
};
```

### 4.4 Compose UI: Piano Roll + Pitch Curve

```
┌─────────────────────────────────────────────────────────────────┐
│  Piano Roll (Canvas)                                            │
│  ┌───────────────────────────────────────────────────────────┐  │
│  │ C5 ───────────────────────────────────────────────────── │  │
│  │ B4 ──────────────────────╭────────────────────────────── │  │
│  │ A#4 ──────────────────── │ ╭──────────────────────────── │  │
│  │ A4  ────────────────────│──│──────────────────────────── │  │ ◄── Grid lines
│  │ G#4 ──────────────────── │  ╰─────────────────────────── │  │
│  │ G4  ─────────────────────╰────────────────────────────── │  │
│  │ ...                                                              │  │
│  └───────────────────────────────────────────────────────────┘  │
│  Time →                                                          │
│                                                                   │
│  Pitch Curve: нарисована поверх сетки нот:                       │
│  • Зелёный: |cents| ≤ 15  (в тоне)                               │
│  • Жёлтый:  15 < |cents| ≤ 35 (лёгкое отклонение)                │
│  • Красный: |cents| > 35 (промах)                                │
│  • Толщина линии ∝ confidence                                    │
│  • Точки = hop frames, интерполированы между хопами               │
└─────────────────────────────────────────────────────────────────┘
```

**Интерактивность:**
- Тап по нотной линии → воспроизведение reference синуса этой ноты.
- Долгое нажатие на сегменте кривой → показ точных значений (f0, MIDI, cents, confidence).
- Экспорт кривой в MIDI-файл (опционально, для авто-тюнинга).

---

## 5. Smart Reverb & Author Style Presets

### 5.1 Современная обработка Wet-сигнала реверберации

| Компонент | Параметры | Назначение |
|---|---|---|
| **Abbey Road Trick (EQ на Wet)** | HPF 400–600 Гц (12 дБ/окт), LPF 5–8 кГц (12 дБ/окт) | Убираем гулкость и жёсткость хвоста, фокус на вокальном диапазоне |
| **Pre-delay** | 15–40 мс | Разделение прямого звука и ранних отражений, читаемость вокала |
| **Ducking Reverb (Sidechain)** | Threshold, Ratio, Attack (~5 мс), Release (~100–200 мс) | Хвост прижимается во время пения, расцветает в паузах |
| **Reverb Core** | Freeverb topology: 8 comb + 4 allpass на канал, damping, stereo spread | Базовая реверберация (из M3, `StereoReverb`) |

```cpp
// core-dsp/include/dsp/SmartReverb.h
struct SmartReverbConfig {
    // Abbey Road EQ on wet
    float wetHpfFreqHz = 500.0f;
    float wetLpfFreqHz = 6000.0f;
    // Pre-delay
    float preDelayMs = 25.0f;
    // Ducking (sidechain from dry vocal)
    float duckThresholdDb = -20.0f;
    float duckRatio = 3.0f;
    float duckAttackMs = 5.0f;
    float duckReleaseMs = 150.0f;
    // Reverb params (inherited from M3 StereoReverb)
    float decayTime = 1.8f;
    float damping = 0.3f;
    float wetGainDb = -12.0f;
    float dryGainDb = 0.0f;
};

class SmartReverb {
public:
    explicit SmartReverb(int32_t sampleRate);
    ~SmartReverb();

    void setConfig(const SmartReverbConfig& cfg);
    void prepare(int32_t maxBlockFrames);

    // Real-time: dryInput = прямой вокал (sidechain key), wetInput/output = send/return
    // dryInput не меняется, wetInput обрабатывается и смешивается в вывод
    void process(const float* dryInput, float* wetInputOutput, int32_t numChannels, int32_t frames);

    // Для UI
    SmartReverbConfig getConfig() const;
    float getCurrentDuckReductionDb() const;

private:
    int32_t sampleRate_;
    SmartReverbConfig cfg_;
    // Reverb state (Freeverb comb/allpass delay lines)
    // Wet EQ: Biquad HPF + LPF (TDF-II)
    // Pre-delay: ring buffer
    // Ducking: envelope follower on dryInput → gain on wet path
    std::vector<float> preDelayLines_[2]; // stereo
    std::vector<BiquadState> wetEqStates_[2];
    float duckEnv_ = 0.0f;
};
```

### 5.2 Формат составного JSON-пресета стиля (Author Style Preset)

Объединяет:
- **Vocal Dynamic EQ** (проблемные зоны + форманты)
- **Synth Unmasking** (Static Carve ИЛИ Sidechain Dynamic EQ)
- **Smart Reverb** (Abbey Road EQ, Pre-delay, Ducking, FDN params)

```json
{
  "schemaVersion": 4,
  "presetName": "Intimate Vocal",
  "author": "User Name",
  "description": "Близкий, вкусный вокальный звук для chambre pop",
  "createdAt": "2026-12-02T14:30:00Z",
  "style": {
    "vocalDynamicEq": {
      "bands": [
        { "frequencyHz": 200, "q": 1.5, "thresholdDb": -24, "ratio": 3.0, "attackMs": 10, "releaseMs": 100, "depthDb": -4, "isActive": true },
        { "frequencyHz": 600, "q": 2.5, "thresholdDb": -20, "ratio": 4.0, "attackMs": 8, "releaseMs": 80, "depthDb": -5, "isActive": true },
        { "frequencyHz": 7500, "q": 1.8, "thresholdDb": -18, "ratio": 5.0, "attackMs": 2, "releaseMs": 50, "depthDb": -6, "isActive": true }
      ]
    },
    "synthUnmasking": {
      "mode": "sidechain_dynamic",
      "bands": [
        { "frequencyHz": 720, "q": 3.0, "thresholdDb": -18, "ratio": 3.0, "attackMs": 5, "releaseMs": 50, "maxReductionDb": -6 },
        { "frequencyHz": 1240, "q": 2.5, "thresholdDb": -18, "ratio": 2.5, "attackMs": 5, "releaseMs": 50, "maxReductionDb": -4 },
        { "frequencyHz": 2650, "q": 3.5, "thresholdDb": -20, "ratio": 3.0, "attackMs": 5, "releaseMs": 50, "maxReductionDb": -5 }
      ]
    },
    "smartReverb": {
      "wetHpfFreqHz": 500,
      "wetLpfFreqHz": 6000,
      "preDelayMs": 20,
      "duckThresholdDb": -18,
      "duckRatio": 3.0,
      "duckAttackMs": 5,
      "duckReleaseMs": 120,
      "decayTime": 1.6,
      "damping": 0.35,
      "wetGainDb": -14,
      "dryGainDb": 0
    }
  }
}
```

**Предустановленные стили (factory presets):**
| Название | Вокал | Синтезатор | Реверб | Сценарий |
|---|---|---|---|---|
| **Intimate Vocal** | лёгкий Dynamic EQ (де-эссер + легкость) | Sidechain на формантах | Короткий, сухой, Ducking | Песня близко к микрофону |
| **Wide Ambient** | мягкий HPF, лёгкий de-esser | Static Carve (широкие вырезы) | Длинный, Pre-delay 35мс, Ducking | Атмосферный бэк-вокал |
| **Dry Punchy** | агрессивный Dynamic EQ (плотность) | Sidechain (быстрый attack) | Очень короткий, без Ducking | Рэп / спокенворд |
| **Vintage Warmth** | HPF 400, LPF 8к, лёгкая компрессия | Static Carve (винтажные вырезы) | Плейт-подобный, без Ducking | Винтажный звук 70-х |

---

## 6. Definition of Done (DoD) для M4

Статус каждого критерия и ссылки на доказательства — в
[матрице M4-FINAL-AUDIT §3](reports/M4-FINAL-AUDIT.md#3-матрица-готовности-m4).
Открытые проверки кандидата — в [FIX-7](reports/M4-FINAL-FIX-7.md).

### 6.1 Full-Duplex Overdubbing & Metronome
- [ ] Oboe duplex engine поддерживает одновременный capture + playback с метрономом только в output.
- [ ] `OverdubEngine` корректно микширует существующие дорожки + метроном в output callback.
- [ ] Автоматическая latency compensation через `getTimestamp()` работает; флаг `autoAvailable` корректно управляется.
- [ ] Ручная поправка в мс (`manualOffsetMs`) применяется к позиции записи клипа в frames.
- [ ] Loopback-тест на Pad 7 + Scarlett Solo подтверждает сэмпл-точную синхронизацию записанного клипа с гридом.
- [ ] GoogleTest: проверка расчёта `clipStartFrame` при различных комбинациях auto/manual offset.

### 6.2 Spectral Analysis & Dynamic EQ
- [ ] `FftAnalyzer` (Radix-2, 2048/4096) выдаёт корректный LTAS на эталонных сигналах (синус, белый шум, вокальный сэмпл).
- [ ] `detectProblemZones()` находит бубнёж/резонанс/сибилянты на синтетических тестовых сигналах с известными пиками.
- [ ] `DynamicBiquadEQ` в real-time: срабатывает только при превышении threshold, attack/release соответствуют заданным времени (проверка на импульсе/ступеньке).
- [ ] GoogleTest: коэффициенты TDF-II, стабильность, envelope detector timing, bypass, граничные параметры.

### 6.3 Vocal–Synth Unmasking
- [ ] **Static Carve**: автоматическое создание зеркальных вырезов на синтезаторе из LTAS вокала; пресет сохраняется/загружается в JSON.
- [ ] **Sidechain Dynamic EQ**: огибающая вокала управляет gain reduction на синтезаторе; в паузах reduction → 0 дБ.
- [ ] Переключение режимов без артефактов (плавная смена параметров).
- [ ] GoogleTest: sidechain gain reduction соответствует огибающей ключевого сигнала; static carve коэффициенты совпадают с расчётными.

### 6.4 Vocal Pitch Tracker
- [ ] `PitchTracker` (MPM или YIN) на эталонных синусах:
  - 440.0 Гц → `A4 (69), 0¢, confidence > 0.95`
  - 436.5 Гц → `A4 (69), -14¢`
  - 466.16 Гц → `A#4 (70), 0¢`
- [ ] На вокальном сэмпле с известной мелодией: > 90% нот в пределах ±20 центов от эталона.
- [ ] Compose UI: Piano Roll сетка + кривая интонации с цветовой подсветкой (зелёный/жёлтый/красный) и толщиной по confidence.
- [ ] GoogleTest: детерминированные проверки на сгенерированных синусах, silence, шум.

### 6.5 Smart Reverb & Author Style Presets
- [ ] `SmartReverb`: Abbey Road HPF/LPF на wet, Pre-delay, Ducking (sidechain от dry) работают в real-time без артефактов.
- [ ] Ducking: при подаче вокала wet gain снижается на заданное dB; в паузе возвращается.
- [ ] JSON-пресет стиля (schemaVersion 4) включает все 3 подсистемы; валидация диапазонов, миграция v3→v4.
  > Миграция v3→v4 не требуется: пресеты стиля появились уже в v4, а Spec 014 §5 требует отклонять любую версию, отличную от 4. Пункт закрыт как устаревший; см. `docs/reports/M4-FINAL-AUDIT.md`.
- [ ] 4 factory presets загружаются и применяются корректно.
- [ ] GoogleTest: wet EQ response, pre-delay timing, ducking envelope, preset round-trip.

### 6.6 Общие критерии
- [ ] Все новые модули в `core-dsp` собираются на Linux x86_64, проходят GoogleTest, ASan/UBSan, TSan.
- [ ] Никаких аллокаций в real-time processing paths новых модулей.
- [ ] Параметры вычисляются на control thread, передаются snapshot'ами/атомиками.
- [ ] CI: `ctest --output-on-failure` зелёный для всего набора M4 тестов.
- [ ] HIL: запись вокала поверх минуса с метрономом, включение Smart Reverb + Unmasking, проверка pitch curve в UI на Pad 7.

---

## 7. Зависимости и последовательность реализации

| Порядок | Модуль | Зависит от | Примечание |
|---|---|---|---|
| 1 | `OverdubEngine` + метроном в output | M1, M2 | База для записи дублей |
| 2 | `FftAnalyzer` (Radix-2 FFT, LTAS) | — | Оффлайн, нет RT зависимостей |
| 3 | `DynamicBiquadEQ` | `Biquad` (M3) | TDF-II + envelope detector |
| 4 | `SidechainUnmasker` | `DynamicBiquadEQ`, `EnvelopeFollower` | Требует vocal + synth buffers |
| 5 | `PitchTracker` (MPM/YIN) | `FftAnalyzer` buffers | Может использовать FFT buffers |
| 6 | `SmartReverb` | M3 `Reverb` (FDN) + Biquad EQ | Расширение существующего реверба |
| 7 | Author Style Preset JSON (schema v4) | Все выше | Интеграция в preset system |
| 8 | Compose UI: Piano Roll + Pitch Curve | `PitchTracker` results | Визуализация |

---

## 8. Риски и митигации

| Риск | Вероятность | Влияние | Митигация |
|---|---|---|---|
| Round-trip latency слишком велика для комфортного overdubbing на Pad 7 | Среднее | Высокое | Оптимизация buffer size в M1; аппаратный Direct Monitor как fallback; документация ручной поправки |
| MPM/YIN ложные срабатывания на шум/консонанты | Высокая | Среднее | Confidence threshold + median smoothing по 3 кадрам; игнорирование unvoiced сегментов в UI |
| Sidechain ducking артефакты (пumping) при быстрых фразах | Среднее | Среднее | Lookahead 1–2 мс на sidechain ключе; adaptive release; тестирование на реальном вокале |
| JSON schema v4 миграция ломает старые пресеты | Низкая | Высокое | Обязательная валидация + fallback к дефолтам; versioned migration functions |
| Производительность: FFT + Pitch + DSP в одном блоке | Среднее | Высокое | FFT/Pitch — только оффлайн/фоново; RT только DynamicEQ/Sidechain/SmartReverb (лёгкие) |

---

*Спецификация M4 v1.0 — 2026-12-02*
