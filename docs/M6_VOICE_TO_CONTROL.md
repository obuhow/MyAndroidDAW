# M6 — Voice-to-Control Engine

> **Статус:** инженерная спецификация этапа M6 (планируется после M5)
>
> **Зависимости:** M1 (Audio Core), M2 (Timeline & Rhythm), M3 (Mixing & Presets), M4 (Smart Mixing, Vocal Assistant & Overdubbing), M5 (Adaptive Acoustics & Voice-Driven Arrangement)
>
> **Связанные документы:** [PRD](PRD.md), [Архитектура](ARCHITECTURE.md), [Стратегия тестирования](TEST_STRATEGY.md), [UI/UX](UI_DESIGN.md), [M4](M4_SMART_MIXING.md), [M5](M5_ADAPTIVE_ACOUSTICS.md)

---

## 1. Концепция и RT-контракт

### 1.1 Задача этапа

M6 — лёгкий real-time движок экспрессии («мини-Dubler»), который превращает сигнал с вокального микрофона в **три непрерывных управляющих потока** для дорожки синтезатора и эффектов M4/M5. Это не новый источник звука и не тяжёлый ML-анализатор: M6 извлекает из голоса управляющую информацию, нормирует её и маршрутизирует через матрицу модуляций, аналогично CV-сигналам в модульном синтезе или MIDI CC в DAW.

Три потока:

| Поток | Источник | Диапазон | Назначение |
|---|---|---|---|
| **Drone / Scale** | высота голоса ($f_0$) | нота лада + удержание | басовый дрон, настройка `SympatheticResonator`, опора `GhostHarmony` |
| **Vowel CC** | форманты $F_1/F_2$ | `0.0 … 1.0` | срез фильтра синтезатора, драйв `BreathGrooveAndGlue`, баланс `TimbralMirror` |
| **Breath / Unvoiced** | ZCR, spectral flatness, апериодичность YIN | `0.0 … 1.0` | тактильный/ASMR-слой, гранулярный «воздух», `Wet` реверберации |

M6 не заменяет M5. M5 отвечает за музыкальную связь вокала и синтезатора (микротюнинг, тембральное зеркало, резонанс, грув, призрачная гармония). M6 добавляет **управляемую экспрессию**: аккомпанемент следует не только за интонацией, но и за гласной и дыханием певца. Все четыре модуля M6 живут в `core-dsp`, собираются на Linux x86_64 и не зависят от Android SDK, JNI или Oboe.

### 1.2 Место в сигнальном пути

```text
 Vocal track (pre-M5 tap)
        │
        ├──▶ M4 PitchTracker (analysis worker) ────┐
        ├──▶ M4 FftAnalyzer  (analysis worker) ────┤
        │                                           ▼
        └──▶ M6 Control Extractors (audio tick) ──▶ VoiceControlFrame
              PitchToDroneFollower                  (POD, fixed-size)
              VowelFormantTracker                          │
              BreathUnvoicedDetector                       ▼
                                                    ModulationMatrix
                                                    16 preallocated slots
                                                           │
                                                           ▼
                                        Synth / FX parameter targets
                                        (cutoff, drive, wet, sends, …)
```

Поток данных внутри одного аудио-тика:

```text
Vocal Track → Control Extractors → ModulationMatrix → Synth/FX Parameters
```

M6 **не обрабатывает аудио** и не вставляется в audio path. Он читает вокальный сигнал как sidechain/analysis tap и публикует параметры для уже существующих DSP-модулей. Поэтому M6 не добавляет задержки аудиотракту и не требует PDC; задержка есть только у управляющего сигнала.

### 1.3 Переиспользование M4 и M5

| Источник | Данные | Использование в M6 |
|---|---|---|
| M4 `PitchTracker::Result` | `voiced`, `freqHz`, `midiNote`, `centsDeviation`, `confidence`, `frameIndex` | высота для `PitchToDroneFollower`, апериодичность для `BreathUnvoicedDetector` |
| M4 `FftAnalyzer` | спектр, spectral flatness, спектральный центроид | spectral flatness для `BreathUnvoicedDetector`; fallback-признаки тембра |
| M4 `EnvelopeFollower` | огибающая вокала | гейты экстракторов, `VocalEnvelope` как source матрицы |
| M5 `ModulationFrame` | свежий кадр анализа, `activeNotes`, `bpm`, `keyRoot`, `scale` | начальное состояние лада, активные ноты, синхронизация |
| M5 `SympatheticResonator` | API настройки банка | принимает drone/fifth reference, не мутируя активные ноты |
| M5 `GhostHarmony` | API опорной ноты | получает `ghostReferenceMidi` из drone-потока |
| M5 `TimbralMirror`, `BreathGrooveAndGlue` | параметры тембра/драйва | принимают `Vowel CC` и `Breath` как модуляционные цели |

M6 использует тот же принцип, что M5: анализ вокального сигнала не возвращается в вокал. Выход M6 влияет только на синтезатор, эффекты и sends.

### 1.4 Жёсткие real-time требования

Все четыре модуля M6 подчиняются контракту M1–M5 без исключений:

1. `process()` / `update()` не вызывают `new`, `malloc`, `std::vector::push_back`, `std::function`, не создают исключений и не логируют.
2. Внутри audio tick запрещены `std::mutex`, `condition_variable`, spin-wait, `future`, файловый/сетевой I/O, JNI и вызовы Compose/Kotlin.
3. Все фильтры, линии задержки, окна, банки формант, слоты матрицы и scratch-буферы выделяются в `prepare()` или конструкторе до старта аудиопотока.
4. Все циклы ограничены `frames`, `maxSlots`, фиксированным числом формантных полос и размером окна. Циклов «пока не закончится сигнал» нет.
5. Параметры из Kotlin/UI приходят только через атомики или lock-free SPSC-очередь команд; audio thread применяет их на границе блока.
6. Конфигурация матрицы публикуется snapshot'ом (double-buffer + atomic index) или командами фиксированного размера; изменяемая struct UI никогда не читается в `process()`.
7. Любое переполнение очереди команд или потеря analysis-кадра не блокирует callback: выставляется диагностический счётчик, модуль продолжает работу с предыдущим валидным состоянием.
8. Выход каждого модуля ограничен документированным диапазоном; при `NaN`/`Inf` модуль возвращает предыдущее валидное значение и инкрементирует `nonFiniteCount`.
9. `core-dsp` не включает Android/Oboe/JNI headers и собирается с `-Wall -Wextra -Wpedantic -Werror`.
10. M6 не читает диск, не запускает FFT и не вызывает `PitchTracker`/`FftAnalyzer` из `process()`; он только потребляет уже опубликованные результаты.

### 1.5 Управление из UI и частота обновления

- **Analysis hop M4:** 512 frames @ 48 кГц ≈ 10.7 мс. `PitchTracker`/`FftAnalyzer` работают в analysis worker и публикуют результат через `SpscRingBuffer<ModulationFrame>` (см. [архитектуру, §2.3](ARCHITECTURE.md)).
- **Control hop M6:** 128–256 frames @ 48 кГц ≈ 2.7–5.3 мс (по умолчанию 256). Формантные фильтры обрабатывают каждый sample, но управляющие значения и матрица пересчитываются на control hop.
- **UI:** читает snapshot 30–60 Гц, не из audio callback. Запись конфигурации — SPSC-команды, не прямая запись полей.
- **Бюджет задержки управления:** 10–30 мс суммарно (analysis + smoothing). Это допустимо для медленной экспрессии; M6 не позиционируется как sample-accurate pitch follower для live-мониторинга.

---

## 2. Подсистемы и DSP-алгоритмы

### 2.1 `PitchToDroneFollower` — Pitch → Drone / Scale Follower

#### 2.1.1 Идея

Модуль превращает поток высоты голоса в устойчивую ноту басового дрона и опорную ноту для M5. Главная задача — не реагировать на естественное вибрато, подъезды и дребезг оценки, но быстро и предсказуемо переключаться на новую устойчивую ноту.

Вход — `PitchTracker::Result` из M4. Выход:

- `droneMidiNote` — текущая нота баса в выбранном ладу и басовом диапазоне;
- `droneFreqHz` — целевая частота ноты (ET; опционально с поправкой строя);
- `fifthMidiNote` / `fifthFreqHz` — квинта или ближайшая ступень лада;
- `droneGate` — нота активна и удерживается;
- `droneCents` — отклонение голоса от центра текущей ноты (`-50…+50 ¢`);
- `holdProgress` / `heldFrames` — для индикатора удержания в UI.

#### 2.1.2 Квантование в лад

Пользователь задаёт корень (`keyRoot`, 0 = C) и лад: `major`, `minor`, `dorian`, `phrygian`, `lydian`, `mixolydian`, `harmonic_minor`, `pentatonic_minor`, `pentatonic_major`. Лад задаётся фиксированным массивом semitone offsets, например для натурального минора: `{0, 2, 3, 5, 7, 8, 10}`.

1. Высота переводится в центы относительно A4 = 440 Гц:

$$ p = 6900 + 1200 \cdot \log_2(f_0 / 440) $$

2. Для каждого кандидата лада в басовом диапазоне (по умолчанию MIDI 28…52, E1–E3) вычисляется расстояние в центах:

$$ d(n) = \left| p - 100 \cdot n \right| $$

где `n` — MIDI-нота кандидата. Выбирается ближайшая ступень лада. Если голос выше/ниже басового диапазона, нота сворачивается на октаву внутрь диапазона, а не отбрасывается.

3. Квинта выбирается как ближайшая ступень лада к `root + 7` полутонов. Если в ладу нет чистой квинты (например, diminished fifth), используется `root + 7` как chromatic reference и помечается флагом `fifthIsPerfect = false`; `SympatheticResonator` в этом случае не обязан следовать за квинтой.

4. При смене лада или корня модуль не прыгает: текущая нота переквантовывается на ближайшую ступень нового лада с portamento.

#### 2.1.3 Двойной гистерезис: deadband + hold time

Ложные переключения — главный риск M6: вибрато 5–7 Гц и подъезд к ноте легко превращают дрон в «дребезжащий» аккомпанемент. Защита состоит из двух независимых механизмов.

**А. Deadband ±35 центов.** Пока голос находится в пределах `deadbandCents = 35` от центра удерживаемой ноты, кандидат не оценивается вообще:

```text
center(held) ──35¢──┃──35¢── center(held)
                    │
          зона удержания: переключение запрещено
```

Если |`p - center(held)`| ≤ 35 ¢, таймер кандидата сбрасывается, нота остаётся прежней. Это подавляет вибрато с амплитудой до ±30 ¢: при 6 Гц и ±30 ¢ оценка вообще не выходит из мёртвой зоны.

**Б. Минимальное время удержания 60–100 мс.** Если голос вышел за deadband и ближайшая ступень отличается от удерживаемой, запускается таймер кандидата. Переключение происходит только после непрерывного удержания кандидата в течение `holdMs` (по умолчанию 80 мс, диапазон 60–100 мс). Смена кандидата, возврат в deadband, потеря voiced/confidence или пауза сбрасывают таймер.

Итоговое правило:

```text
if !voiced or confidence < confidenceThreshold or rms < gate:
    candidate = none; candidateFrames = 0; hold drone for pitchTimeoutMs
else if |p - center(held)| <= deadbandCents:
    candidate = none; candidateFrames = 0
else:
    n = nearestScaleNote(p, bassRange)
    if n == held:
        candidate = none; candidateFrames = 0
    else if n != candidate:
        candidate = n; candidateFrames = 1
    else:
        candidateFrames += hopFrames
        if candidateFrames >= holdMs * sampleRate / 1000:
            commit(n)
```

**В. Portamento вместо ступеньки.** При commit целевая частота не прыгает: `droneFreqHz` плавно переходит к новой ноте за `portamentoMs` (20–60 мс, по умолчанию 35 мс) через one-pole/slew limiter. Это защищает `SympatheticResonator` от щелчков перестройки и не создаёт «глиссандо» на длинной ноте.

**Г. Потеря анализа.** Если свежий `PitchTracker`-кадр не приходил дольше `pitchTimeoutMs` (200 мс), `droneGate` закрывается, а частота плавно затухает к последнему значению. Возврат анализа открывает гейт с мягкой атакой 20 мс. Зависшая нота после остановки вокала исключена.

#### 2.1.4 Цели модуляции

| Цель | Что передаётся | Правило |
|---|---|---|
| Басовый дрон | `droneMidiNote`, `droneFreqHz`, `droneGate` | основной выход; гейт управляет огибающей дрона |
| `SympatheticResonator` (M5) | `droneFreqHz`, `fifthFreqHz`, октавы | используется как low-priority tuning source, если активных нот клавиш нет; активные ноты M5 имеют приоритет |
| `GhostHarmony` (M5) | `ghostReferenceMidi` | опорная нота для выбора терции/сексты; при закрытом droneGate M5 использует последнюю валидную ноту с decay |
| `ModulationMatrix` | `DroneGate`, `DronePitchNorm`, `DroneCents`, `PitchConfidence` | источники для дополнительных маршрутов |

#### 2.1.5 API

```cpp
// core-dsp/include/dsp/PitchToDroneFollower.h
namespace dsp::m6 {

enum class ScaleMode : uint8_t {
    Major, Minor, Dorian, Phrygian, Lydian, Mixolydian,
    HarmonicMinor, PentatonicMinor, PentatonicMajor
};

struct PitchToDroneConfig {
    int32_t sampleRate = 48000;
    uint8_t keyRoot = 0;                  // 0 = C
    ScaleMode scale = ScaleMode::Minor;
    uint8_t bassMinMidi = 28;             // E1
    uint8_t bassMaxMidi = 52;             // E3
    float deadbandCents = 35.0f;          // 20..50
    int32_t holdMs = 80;                  // 60..100
    float portamentoMs = 35.0f;           // 20..60
    float confidenceThreshold = 0.6f;
    float minRmsDb = -50.0f;
    int32_t pitchTimeoutMs = 200;
    bool fifthEnabled = true;
};

class PitchToDroneFollower {
public:
    explicit PitchToDroneFollower(const PitchToDroneConfig& cfg);
    void prepare(int32_t maxBlockFrames);
    void setConfig(const PitchToDroneConfig& cfg);  // control thread snapshot
    void reset() noexcept;                           // audio stopped only

    // Real-time, called once per control hop. No allocation, no locks.
    void update(const dsp::PitchTracker::Result& pitch,
                int32_t hopFrames,
                float vocalRmsDb) noexcept;

    uint8_t droneMidiNote() const noexcept;
    float droneFreqHz() const noexcept;
    uint8_t fifthMidiNote() const noexcept;
    float fifthFreqHz() const noexcept;
    bool droneGate() const noexcept;
    float droneCents() const noexcept;
    float holdProgress01() const noexcept;   // для UI
    uint32_t noteSwitchCount() const noexcept;
};

} // namespace dsp::m6
```

#### 2.1.6 Краевые случаи

- **Вибрато ±30 ¢ / 6 Гц:** не выходит за deadband 35 ¢ → 0 переключений.
- **Портаменто/глиссандо:** кандидат не удерживается 80 мс → нота не меняется до стабилизации.
- **Короткая нота < 80 мс:** игнорируется, дрон сохраняет предыдущую ноту.
- **Октавная ошибка PitchTracker:** кандидат сворачивается в басовый диапазон; если ошибка устойчива, дрон переключается на октаву, но не «уплывает» за пределы диапазона.
- **Хроматический пассаж вне лада:** нота квантуется к ближайшей ступени лада; при равном расстоянии выбирается нижняя ступень (детерминированно).
- **Смена лада на лету:** ближайшая ступень нового лада, portamento, без скачка гейта.
- **Потеря voiced/confidence:** таймер сбрасывается, гейт закрывается через `pitchTimeoutMs`.

---

### 2.2 `VowelFormantTracker` — Vowel Formants → Timbre CC

#### 2.2.1 Идея

Модуль оценивает положение гласной в непрерывном пространстве «У → О → А → И» и выдаёт нормированные `vowelOpenness01`, `vowelBrightness01` и общий `vowelCc01` в `[0, 1]`. Эти значения управляют срезом фильтра синтезатора, драйвом `BreathGrooveAndGlue` и балансом `TimbralMirror`.

Физическая основа: гласная различается первыми двумя формантами $F_1$ и $F_2$. $F_1$ коррелирует с открытостью рта, $F_2$ — с передне-задним положением языка и яркостью. Ориентиры:

| Гласная | $F_1$ | $F_2$ | `openness01` | `brightness01` | `vowelCc01` |
|---|---:|---:|---:|---:|---:|
| **У** | ≈300 Гц | ≈800 Гц | 0.10 | 0.00 | 0.00 |
| **О** | ≈450 Гц | ≈900 Гц | 0.35 | 0.20 | 0.33 |
| **А** | ≈750 Гц | ≈1200 Гц | 1.00 | 0.50 | 0.66 |
| **И** | ≈300 Гц | ≈2200 Гц | 0.20 | 1.00 | 1.00 |

`vowelCc01` — не физическая величина, а удобная монотонная шкала UI/матрицы вдоль пути У → О → А → И. `openness01` и `brightness01` остаются независимыми источниками для более точной маршрутизации.

#### 2.2.2 Основной RT-метод: банк из 5 полосовых Biquad-фильтров

В audio tick работает фиксированный банк из пяти band-pass biquad-фильтров (TDF-II) с центрами:

```text
F1-зона:  300 Гц · 450 Гц · 750 Гц
F2-зона:  1200 Гц · 2200 Гц
```

Полосы перекрываются по Q ≈ 3–6, чтобы гласная не «проваливалась» между центрами. Для каждой полосы считается энергия через one-pole RMS с окном 10–20 мс:

$$ E_k[n] = (1-\alpha)E_k[n-1] + \alpha x_k^2[n] $$

где $\alpha = 1 - e^{-1/(\tau f_s)}$, $\tau$ — 10–20 мс. Банк обрабатывает каждый sample, но признаки и классификация обновляются на control hop (128–256 frames).

**Нормировка относительно $f_0$.** Чтобы громкость и высота голоса не сдвигали классификацию:

1. Энергия полос делится на опорную энергию источника. Опорная энергия берётся из tracking-полосы вокруг $f_0$ (коэффициенты обновляются на control hop по свежему `PitchTracker`) либо, если питч недоступен, из общей RMS вокала.
2. Дополнительно компенсируется наклон гармонического источника: высокие форманты получают меньше энергии от голосовых связок, поэтому перед сравнением с шаблонами применяется поправка `+6 dB/окт` относительно $f_0$.
3. Получается нормированный 5-мерный вектор `p_k` с суммой 1. Вектор сравнивается с фиксированными прототипами У/О/А/И по косинусной близости; веса прототипов нормируются.

Классификация не использует нейросети, FFT или динамическую память. Максимум — 5 biquad-полос и 4 прототипа, то есть фиксированный bounded workload.

#### 2.2.3 Альтернатива: LPC 10–12 по Левинсону–Дарбину

Опционально (`VowelMethod::Lpc12`) допускается более точная оценка формант:

- даунсэмплинг вокального потока до 12 кГц (децимация factor 4 при 48 кГц) с предварительным anti-alias LPF;
- окно 240 samples (20 мс), Hamming;
- автокорреляция и Levinson–Durbin порядка 10–12;
- поиск пиков LPC-спектра в зонах $F_1$ (200–1000 Гц) и $F_2$ (800–3000 Гц);
- результат проходит те же сглаживание и sample-and-hold, что и biquad-метод.

LPC-путь выполняется **только в analysis worker**, не в audio callback. В audio tick остаётся лёгкий biquad-банк; переключение метода — crossfade выходов за 50 мс, чтобы не было скачка параметра.

#### 2.2.4 Сглаживание и Sample-and-Hold

- **One-pole smoother** на `openness01` и `brightness01`, время 30–80 мс (по умолчанию 45 мс). Это убирает дрожание классификации и не даёт фильтру синтезатора «дрожать» на согласных.
- **Sample-and-Hold (S&H):** в моменты глухих согласных, взрывных (*п/т/к*) и пауз модуль **замораживает последнее валидное значение** и не пропускает шумовой выброс в модуляцию. Причина: взрывные согласные дают широкополосный всплеск, который классификатор может принять за «И» или «А», а резкий скачок cutoff слышен как щелчок/хлопок.
- Условия заморозки: `voiced == false`, `vocalRmsDb < gateDb`, `plosiveDetected == true` или `confidence < 0.5`. Заморозка действует `maxHoldMs` (по умолчанию 500 мс). Если пауза длится дольше, выход плавно уходит в нейтральное значение (`neutralOpenness/neutralBrightness`, по умолчанию 0.5) за 120 мс — фильтр не остаётся навсегда на последней гласной.
- **Plosive hold:** при обнаружении взрывного согласного дополнительно удерживается 40–80 мс, чтобы переждать атаку и ранний decay.
- S&H не блокирует обновление внутренних фильтров; замораживается только публикуемое управляющее значение. После паузы сглаживание продолжается с замороженного значения, без ступеньки.

#### 2.2.5 Цели модуляции

| Цель | Что передаётся | Маппинг по умолчанию |
|---|---|---|
| Срез фильтра синтезатора | `vowelCc01` | логарифмически 300 Гц → 9 кГц; глубина из матрицы |
| Драйв `BreathGrooveAndGlue` (M5) | `vowelOpenness01` | 0 → 6 дБ drive; ограничение модуля M5 |
| Баланс `TimbralMirror` (M5) | `vowelBrightness01` | `-1…+1` к lower-mid/air балансу |
| Дополнительные маршруты | `VowelOpenness`, `VowelBrightness`, `VowelCc` | через `ModulationMatrix` |

#### 2.2.6 API

```cpp
// core-dsp/include/dsp/VowelFormantTracker.h
namespace dsp::m6 {

enum class VowelMethod : uint8_t { BiquadBank, Lpc12 };

struct VowelFormantConfig {
    int32_t sampleRate = 48000;
    VowelMethod method = VowelMethod::BiquadBank;
    float smoothingMs = 45.0f;          // 30..80
    int32_t controlHopFrames = 256;
    float gateDb = -50.0f;
    int32_t maxHoldMs = 500;
    int32_t plosiveHoldMs = 60;         // 40..80
    float neutralOpenness = 0.5f;
    float neutralBrightness = 0.5f;
    float f0NormalizationStrength = 1.0f; // 0..1
};

struct VowelEstimate {
    float openness01 = 0.5f;
    float brightness01 = 0.5f;
    float vowelCc01 = 0.5f;
    bool held = false;
    bool valid = false;
    float confidence = 0.0f;
};

class VowelFormantTracker {
public:
    explicit VowelFormantTracker(const VowelFormantConfig& cfg);
    void prepare(int32_t maxBlockFrames);
    void setConfig(const VowelFormantConfig& cfg);
    void reset() noexcept;

    // Real-time: vocal mono sidechain. Biquad bank, no FFT, no allocation.
    VowelEstimate process(const float* vocalMono,
                          int32_t frames,
                          const dsp::PitchTracker::Result& pitch,
                          bool plosiveDetected,
                          float vocalRmsDb,
                          int32_t hopFrames) noexcept;

    // Analysis worker only: optional LPC path.
    VowelEstimate processLpc(const float* vocalMono, int32_t frames) noexcept;

    uint32_t freezeCount() const noexcept;
};

} // namespace dsp::m6
```

---

### 2.3 `BreathUnvoicedDetector` — Breath & Unvoiced Detector

#### 2.3.1 Идея

Модуль вычисляет индекс придыхания/шёпота `breathAmount` в `[0, 1]` и флаг `breathGate`. Он отличает дыхание/шёпот/сибилянты от тонального вокала и низкочастотного гула комнаты. Выход управляет тактильным/ASMR-слоем, гранулярным «воздухом» и `Wet` реверберации на выдохах.

#### 2.3.2 Признаки

1. **Zero-Crossing Rate (ZCR).** На окне 256–512 samples (5–10 мс) считается число смен знака. Нормируется к `[0, 1]`:

$$ \text{zcr01} = \min\left(1, \frac{\text{crossings}}{\text{frames} - 1}\right) $$

Белый шум и шёпот дают высокий ZCR; тональный вокал — низкий. ZCR вычисляется в audio tick, без аллокаций.

2. **Spectral Flatness (SFM).** Берётся из M4 `FftAnalyzer` как отношение геометрического среднего спектральной мощности к арифметическому:

$$ \text{SFM} = \frac{\exp\left(\frac{1}{N}\sum \ln P_k\right)}{\frac{1}{N}\sum P_k} $$

Для белого шума → 1, для синуса → 0. Кадр считается свежим ≤ 100 мс; при устаревании используется `zcr01` как fallback, а флаг `flatnessValid = false`.

3. **YIN aperiodicity.** Из M4 `PitchTracker` берётся `1 - confidence` (или нормированный CMNDF-минимум). Тональный голос → 0, шум/дыхание → 1. При отсутствии валидного питча признак считается высоким только если ZCR тоже высокий, чтобы не открывать гейт на тишине.

#### 2.3.3 HPF и мягкий гейт

Перед вычислением признаков вокальный сигнал проходит **HPF выше 2.5 кГц** (два каскадных biquad high-pass, 24 дБ/окт, Q ≈ 0.707). Это отсекает низкочастотный гул комнаты, рокот и наводки, которые иначе могли бы дать ложный «breath» через ZCR/апериодичность.

Комбинация:

$$ \text{raw} = \operatorname{clamp}(0.35 \cdot \text{zcr01} + 0.35 \cdot \text{SFM} + 0.30 \cdot \text{aperiodicity01},\ 0, 1) $$

Веса фиксированы и валидируются; при недоступном SFM его вес перераспределяется на ZCR и aperiodicity, чтобы сумма оставалась 1. Дополнительно требуется энергия после HPF выше порога: тишина и гул 80 Гц не открывают гейт, даже если ZCR-окно шумное.

Гейт с гистерезисом:

- `openThreshold = 0.45`, `closeThreshold = 0.35`;
- attack 20–40 мс (по умолчанию 25 мс), release 80–150 мс (по умолчанию 120 мс);
- `breathGate` — булев флаг с гистерезисом;
- `breathAmount` — сглаженный `raw`, умноженный на огибающую гейта; в закрытом состоянии плавно уходит к 0, без ступеньки.

**Plosive detection.** Взрывной согласный (*п/т/к*) определяется как резкий рост энергии после HPF (> +12 дБ за 10 мс) с последующим быстрым спадом и низкой периодичностью. Флаг `plosiveDetected` на 40–80 мс передаётся в `VowelFormantTracker` для S&H. Он не открывает breath gate сам по себе, чтобы кашель/щелчок не превращались в «дыхание».

#### 2.3.4 Цели модуляции

| Цель | Что передаётся | Поведение |
|---|---|---|
| Тактильный/ASMR-слой | `BreathGate`, `BreathAmount` | посыл на отдельный слой; гейт с мягкой атакой |
| Гранулярный воздух | `BreathAmount` | плотность/размер гранул; ограничение глубины |
| `Wet` реверберации | `BreathAmount` | wet растёт на выдохах, возвращается на релизе |
| Дополнительные маршруты | `BreathAmount`, `BreathGate` | через `ModulationMatrix` |

#### 2.3.5 API

```cpp
// core-dsp/include/dsp/BreathUnvoicedDetector.h
namespace dsp::m6 {

struct BreathDetectorConfig {
    int32_t sampleRate = 48000;
    float hpfHz = 2500.0f;
    float openThreshold = 0.45f;
    float closeThreshold = 0.35f;
    float attackMs = 25.0f;             // 20..40
    float releaseMs = 120.0f;           // 80..150
    float minHfEnergyDb = -55.0f;
    int32_t zcrWindowFrames = 512;
    int32_t flatnessMaxAgeMs = 100;
    float wZcr = 0.35f;
    float wFlatness = 0.35f;
    float wAperiodicity = 0.30f;
    int32_t plosiveHoldMs = 60;
};

struct BreathEstimate {
    float breathAmount = 0.0f;          // 0..1
    bool breathGate = false;
    bool plosiveDetected = false;
    bool unvoiced = false;
    float zcr01 = 0.0f;
    float flatness01 = 0.0f;
    float aperiodicity01 = 0.0f;
    bool flatnessValid = false;
};

class BreathUnvoicedDetector {
public:
    explicit BreathUnvoicedDetector(const BreathDetectorConfig& cfg);
    void prepare(int32_t maxBlockFrames);
    void setConfig(const BreathDetectorConfig& cfg);
    void reset() noexcept;

    // Real-time: vocal mono sidechain + M4 analysis frame. No allocation.
    BreathEstimate process(const float* vocalMono,
                           int32_t frames,
                           const dsp::PitchTracker::Result& pitch,
                           const dsp::m5::ModulationFrame& analysis,
                           int32_t hopFrames) noexcept;

    uint32_t gateOpenCount() const noexcept;
};

} // namespace dsp::m6
```

---

### 2.4 `ModulationMatrix` — матрица маршрутизации модуляций

#### 2.4.1 Модель слота

Матрица — фиксированный массив из **16 предвыделенных слотов**. Слот не создаётся и не удаляется в audio thread: UI меняет поля через команды, audio thread применяет их на границе блока.

```cpp
struct ModulationSlot {
    bool enabled = false;
    ModulationSource source = ModulationSource::None;
    ModulationTarget target = ModulationTarget::None;
    float depth = 0.0f;          // -1.0 .. +1.0
    ModulationCurve curve = ModulationCurve::Linear;
    float slewRateMs = 20.0f;    // 0..500, 0 = мгновенно
    uint32_t revision = 0;       // для диагностики/отложенного apply
};
```

`depth` — доля полного диапазона цели, а не абсолютное значение. `depth = +1` означает «довести параметр до максимума цели от базы», `depth = -1` — до минимума. Несколько слотов на одну цель суммируются, затем результат жёстко ограничивается допустимым диапазоном цели.

#### 2.4.2 Источники и цели

| Источник (`ModulationSource`) | Диапазон | Примечание |
|---|---|---|
| `DroneGate` | `0…1` | открыт, пока дрон удерживается |
| `DronePitchNorm` | `0…1` | положение ноты в басовом диапазоне |
| `DroneCents` | `-1…+1` | отклонение от центра ноты, нормировано ±50 ¢ |
| `PitchConfidence` | `0…1` | уверенность M4-питча |
| `VowelOpenness` | `0…1` | `openness01` |
| `VowelBrightness` | `0…1` | `brightness01` |
| `VowelCc` | `0…1` | общая шкала У → И |
| `BreathAmount` | `0…1` | индекс придыхания |
| `BreathGate` | `0…1` | гейт дыхания |
| `VocalEnvelope` | `0…1` | огибающая вокала |
| `VoicePresent` | `0…1` | голос есть: `1` при `vocalRmsDb > gate`, `0` в паузе; attack 20 мс, release 150 мс |

| Цель (`ModulationTarget`) | Диапазон | Маппинг |
|---|---|---|
| `SynthFilterCutoff` | 200…12000 Гц | логарифмический |
| `SynthDrive` | 0…12 дБ | линейный |
| `TimbralMirrorBalance` | `-1…+1` | линейный |
| `ResonatorWet` | -30…-6 дБ | линейный в dB |
| `GhostHarmonyLevel` | -36…-12 дБ | линейный в dB |
| `BreathGrooveDrive` | 0…12 дБ | линейный |
| `ReverbWet` | 0…1 | линейный |
| `GranularAir` | 0…1 | линейный |
| `TactileSend` | 0…1 | линейный |
| `MasterGlue` | 0…1 | линейный |
| `KeysRiffGainDb` | -12…0 дБ | линейный в dB; приглушение рисунка клавиш под голосом (M5 §2.7.2) |
| `KeysTailFollow01` | 0…1 | линейный; `followAmount01` хвоста клавиш (M5 §2.6) |
| `NearFieldDistance` | 10…200 см | логарифмический; цель M7 §5.1 |

Список целей фиксирован в `constexpr`-таблице с `min`, `max`, `defaultValue`, `mapping` и `unit`. Добавление цели требует новой версии preset schema и тестов; произвольные строковые имена в RT-путь не попадают. Источник `VoicePresent` и три новые цели входят в schema v6 (§5.2).

#### 2.4.3 Кривые

Для нормированного источника $x \in [0,1]$ (для bipolar-источников применяется знак):

- **Linear:** $y = x$.
- **Exponential:** $y = \dfrac{e^{k x} - 1}{e^{k} - 1}$, $k = 4$. Даёт медленный старт и быстрый рост к концу — удобно для cutoff/drive.
- **SCurve:** $y = 3x^2 - 2x^3$ (smoothstep). Симметрична, мягко входит и выходит, подходит для баланса/timbre.

Для bipolar-значения $x \in [-1,1]$: $y = \operatorname{sign}(x) \cdot f(|x|)$, затем результат возвращается в `[-1,1]`. Кривые детерминированы, не используют таблиц с плавающей точкой и не зависят от sample rate.

#### 2.4.4 Slew rate, clamp и защита от NaN/Inf

**Расчёт цели:**

$$ t_{\text{norm}} = \operatorname{clamp}\left(b_{\text{norm}} + \sum_{i=1}^{16} \text{depth}_i \cdot y_i(x_i),\ 0,\ 1\right) $$

где $b_{\text{norm}}$ — текущее пользовательское значение цели, нормированное в `[0,1]`. Затем целевое значение переводится в единицы параметра через `min/max` и mapping.

**Slew limiter:**

$$ \Delta_{\max} = \frac{\Delta t_{\text{ms}}}{\text{slewRateMs}} $$

За один control tick изменение нормированного значения не превышает $\Delta_{\max}$; при `slewRateMs = 0` изменение применяется сразу. Slew применяется после суммирования, но до финального clamp, поэтому даже сумма нескольких слотов не даёт ступеньки. Между control tick'ами итоговое значение линейно рампуется по samples, чтобы DSP-параметры не «зипперили».

**Clamp:** итоговое значение жёстко ограничивается диапазоном цели. Это последняя линия защиты: даже при ошибке в UI или повреждённом пресете фильтр не уходит за Nyquist, gain — в бесконечность, wet — за `[0,1]`.

**NaN/Inf guard:** каждый входной source санитизируется (`std::isfinite`); нефинитный source заменяется на 0, нефинитный результат — на предыдущее валидное значение, счётчик `nonFiniteCount` инкрементируется. Выход матрицы всегда конечен.

#### 2.4.5 Обновление конфигурации без блокировок

- **Одиночные изменения** (enable, depth, curve, slew, source/target) идут через `SpscRingBuffer<ModulationCommand, 32>`. Producer — один control-поток Kotlin/JNI; consumer — audio thread. Команда имеет фиксированный размер и `slotIndex`; payload — POD.
- **Массовая загрузка пресета** публикуется через double-buffered snapshot: control thread заполняет неактивный буфер, затем атомарно переключает `activeIndex` с `release`; audio thread читает с `acquire` на границе блока. Оба буфера предвыделены.
- **Переполнение очереди:** команда отклоняется, `commandDropCount` инкрементируется; UI повторяет отправку. Audio thread не ждёт.
- **Версии/revision:** слот содержит `revision`; snapshot применяется только если revision новее, чтобы поздняя команда не перезаписала свежий пресет.
- **UI никогда не пишет** в массив слотов напрямую и не читает его во время `process()`.

#### 2.4.6 API

```cpp
// core-dsp/include/dsp/ModulationMatrix.h
namespace dsp::m6 {

enum class ModulationSource : uint8_t { /* ... */ };
enum class ModulationTarget : uint8_t { /* ... */ };
enum class ModulationCurve : uint8_t { Linear, Exponential, SCurve };

struct ModulationSlot {
    bool enabled = false;
    ModulationSource source = ModulationSource::None;
    ModulationTarget target = ModulationTarget::None;
    float depth = 0.0f;
    ModulationCurve curve = ModulationCurve::Linear;
    float slewRateMs = 20.0f;
    uint32_t revision = 0;
};

struct ModulationCommand {
    enum class Type : uint8_t { SetSlot, SetEnabled, ClearSlot, LoadSnapshot };
    Type type = Type::SetSlot;
    uint8_t slotIndex = 0;
    ModulationSlot slot{};
};

struct TargetValues {
    float synthFilterCutoffHz = 1200.0f;
    float synthDriveDb = 0.0f;
    float timbralMirrorBalance = 0.0f;
    float resonatorWetDb = -18.0f;
    float ghostHarmonyLevelDb = -27.0f;
    float breathGrooveDriveDb = 0.0f;
    float reverbWet = 0.0f;
    float granularAir = 0.0f;
    float tactileSend = 0.0f;
    float masterGlue = 0.0f;
    float keysRiffGainDb = 0.0f;        // -12..0
    float keysTailFollow01 = 0.0f;       // 0..1
    float nearFieldDistanceCm = 60.0f;   // 10..200
};

class ModulationMatrix {
public:
    static constexpr int kMaxSlots = 16;

    explicit ModulationMatrix(const ModulationMatrixConfig& cfg);
    void prepare(int32_t maxBlockFrames);
    void setBaseTargets(const TargetValues& base);   // control thread
    void reset() noexcept;

    // Called at block start; drains bounded commands. No allocation/locks.
    void applyCommands(dsp::SpscRingBuffer<ModulationCommand, 32>& queue) noexcept;

    // Real-time control-rate evaluation. 16 slots max, bounded.
    TargetValues process(const VoiceControlFrame& control,
                         int32_t hopFrames) noexcept;

    uint32_t commandDropCount() const noexcept;
    uint32_t nonFiniteCount() const noexcept;
};

} // namespace dsp::m6
```

#### 2.4.7 Простой режим: три готовых маршрута

В простом режиме таблица из 16 слотов не показывается. Вместо неё есть три переключателя с готовыми маршрутами; каждый включает один слот с заранее подобранными значениями:

| Переключатель | Маршрут | Что слышно |
|---|---|---|
| «Дыхание → реверб» | `BreathAmount → ReverbWet`, depth `+0.55`, Linear, slew 80 мс | вздохи и шёпот получают больше реверба |
| «Гласная → фильтр» | `VowelCc → SynthFilterCutoff`, depth `+0.5`, S-curve, slew 40 мс | клавиши открываются на открытых гласных |
| «Голос → рисунок» | `VoicePresent → KeysRiffGainDb`, depth `-1`, S-curve, slew 60 мс | арпеджио уступает под голосом и возвращается в паузе |

Правила:

- Переключение между простым и расширенным режимом не меняет активные слоты, а только показывает или скрывает их.
- Простой режим не добавляет DSP: те же слоты, те же значения, тот же `ModulationMatrix::process`.
- Значения по умолчанию подобраны так, чтобы эффект был слышен, но не раздражал; при желании пользователь переходит в расширенный режим и правит глубину.

---

## 3. Интеграция в один аудио-тик

### 3.1 `VoiceControlFrame`

Все управляющие данные M6 — фиксированная POD-структура, trivially copyable, без указателей и динамических контейнеров:

```cpp
// core-dsp/include/dsp/M6Control.h
namespace dsp::m6 {

struct VoiceControlFrame {
    int64_t frameIndex = 0;

    // Pitch → Drone
    bool pitchValid = false;
    bool droneGate = false;
    uint8_t droneMidiNote = 0;
    uint8_t fifthMidiNote = 0;
    float droneFreqHz = 0.0f;
    float fifthFreqHz = 0.0f;
    float droneCents = 0.0f;
    float holdProgress01 = 0.0f;
    float pitchConfidence = 0.0f;

    // Vowel
    bool vowelHeld = false;
    float vowelOpenness01 = 0.5f;
    float vowelBrightness01 = 0.5f;
    float vowelCc01 = 0.5f;
    float vowelConfidence = 0.0f;

    // Breath
    bool breathGate = false;
    bool plosiveDetected = false;
    bool unvoiced = false;
    float breathAmount01 = 0.0f;

    // Shared
    float vocalEnvelope = 0.0f;
    float vocalRmsDb = -120.0f;
    float voicePresent01 = 0.0f;   // 0..1, источник VoicePresent (§2.4.2)
    uint32_t validFlags = 0;   // pitch/vowel/breath/analysis-age
};

} // namespace dsp::m6
```

`validFlags` позволяет отличать «честный ноль» от отсутствующих данных. Например, при устаревшем питче `droneGate` закрывается, а `vowelHeld` может оставаться true в пределах `maxHoldMs`.

### 3.2 `M6Chain`: порядок обработки

```cpp
class M6Chain {
public:
    void prepare(int32_t maxBlockFrames);
    void setConfig(const M6Config& cfg);
    void reset() noexcept;

    // Один вызов на audio tick. 0 allocations, 0 locks, 0 I/O.
    const VoiceControlFrame& process(const float* vocalMono,
                                     int32_t frames,
                                     const dsp::PitchTracker::Result& pitch,
                                     const dsp::m5::ModulationFrame& m5Control,
                                     int32_t hopFrames) noexcept;

    const dsp::m6::TargetValues& targets() const noexcept;
};
```

Порядок внутри одного вызова фиксирован:

1. **`applyCommands`** — вычитать до 8 команд матрицы (bounded), применить на границе блока.
2. **`PitchToDroneFollower::update`** — обновить ноту/гейт по свежему `PitchTracker::Result`.
3. **`BreathUnvoicedDetector::process`** — обновить ZCR/HPF/гейт; выдать `plosiveDetected`.
4. **`VowelFormantTracker::process`** — обновить формантные фильтры, сглаживание и S&H с учётом `plosiveDetected`.
5. **Сборка `VoiceControlFrame`** — один POD, без ветвлений по числу дорожек.
6. **`ModulationMatrix::process`** — вычислить `TargetValues` из 16 слотов.
7. **Публикация целей** — synth/FX забирают значения на границе блока; между control tick'ами действует ramp.

Порядок нельзя менять без тестов на суммарное поведение: breath-детектор влияет на S&H гласной, а матрица должна видеть уже замороженные значения.

### 3.3 Поток данных и тайминг

```text
                    analysis worker (non-RT)
 Vocal tap ──▶ PitchTracker ──┐
            └▶ FftAnalyzer ───┤
                               ▼
                    ModulationFrame @ hop 512
                               │
                     SpscRingBuffer (capacity 64)
                               │
 Oboe output callback ─────────┼───────────────┐
   │                           ▼               │
   │                  M6Chain::process         │
   │                  ├─ PitchToDroneFollower  │
   │                  ├─ VowelFormantTracker   │
   │                  ├─ BreathUnvoicedDetector│
   │                  └─ ModulationMatrix      │
   │                           │               │
   │                           ▼               │
   └──▶ Synth/FX parameters ◀─┘               │
```

- Audio thread вычитывает все доступные `ModulationFrame`, оставляет самый свежий и проверяет возраст:
  - ≤ 100 мс — использовать;
  - 100–250 мс — плавно снижать confidence/веса;
  - > 250 мс — нейтральные значения, `droneGate` закрыт, vowel уходит в neutral, breath → 0.
- Vowel/breath используют локальный вокальный tap, поэтому их задержка < 10 мс; pitch-часть зависит от analysis worker (10–25 мс).
- `frameIndex` позволяет сопоставить control frame с текущей позицией playback и не использовать кадр «из будущего».
- Никаких обращений к `PitchTracker`/`FftAnalyzer` из `process()`; только чтение опубликованного результата.

### 3.4 Отсутствие блокировок и обратных связей

- M6 tap берётся **до** M5-модуляций и не включает выходы `SympatheticResonator`/`GhostHarmony`. Это исключает цикл «вокал → M6 → синтезатор → резонатор → вокал».
- Выходы M6 идут только в synth/FX parameters; вокал не обрабатывается и не модулируется.
- Все модули получают `const` входы и не мутируют общий `VoiceControlFrame`/`ModulationFrame`; внутренние состояния независимы.
- Snapshot конфигурации применяется на границе блока; `process()` не читает изменяемую UI-struct.
- Command queue имеет одного producer (control thread) и одного consumer (audio thread); несколько UI-экранов не создают несколько producers.

### 3.5 Задержка

| Компонент | Задержка | Компенсация |
|---|---:|---|
| `PitchToDroneFollower` | analysis hop + hold 80 мс (управляющая) | не требуется для аудио; UI показывает hold |
| `VowelFormantTracker` | < 10 мс + smoothing 45 мс | не требуется |
| `BreathUnvoicedDetector` | < 10 мс + attack 25 мс | не требуется |
| `ModulationMatrix` | 1 control hop + ramp | не требуется |
| Аудиотракт | **0** (M6 не обрабатывает audio) | PDC не меняется |

M6 не добавляет latency к аудио и не влияет на PDC M5. Задержка управления 10–30 мс маскируется медленной природой экспрессии и сглаживанием.

### 3.6 Bypass и отказоустойчивость

- Bypass M6: матрица возвращает базовые значения целей, droneGate закрыт, breath/vowel не публикуются. Аудио не меняется, latency не появляется.
- Потеря analysis-кадра: hold/decay по таймаутам; никаких «зависших» нот и бесконечного wet.
- Переполнение command queue: команда отклоняется, счётчик растёт, UI повторяет; audio thread не блокируется.
- Нефинитные значения: guard + предыдущее валидное значение; при повторных сбоях модуль уходит в bypass и выставляет диагностический флаг.
- Отключение M6 во время работы: параметры плавно возвращаются к базовым за 50 мс, без щелчков.

---

## 4. UI/UX на планшете (Jetpack Compose)

### 4.1 Компактная студийная панель

Панель M6 — часть экрана Mixer/Studio, а не отдельный «волшебный экран». Эстетика — [Studio Minimalism](UI_DESIGN.md): фон `#121316`, поверхности `#1B1D22`/`#252830`, границы `#2E323C`, основной текст `#E8EAED`, вторичный `#8E94A0`. Акцентные цвета используются **только** для активных функциональных состояний: удерживаемая нота, открытый breath gate, включённый слот матрицы, выход параметра за clamp. Декоративных градиентов нет.

```text
┌──────────────────────────────────────────────────────────────────────────┐
│  M6 · VOICE TO CONTROL                                      [ON]   [⋯]  │
├──────────────────────────────────────────────────────────────────────────┤
│  DRONE        E2 · 82.4 Hz      ◀──●────▶      HOLD ███████░░░  0.8 s   │
│               fifth B2 · 123.5 Hz · confidence 0.93                     │
│                                                                          │
│  VOWEL CC     У ────── О ────── А ────── И                               │
│               [██████████████░░░░░░░░░░]  0.64   open 0.78  bright 0.41 │
│                                                                          │
│  BREATH       [████████░░░░░░░░░░░░]  0.42      GATE ● OPEN             │
├──────────────────────────────────────────────────────────────────────────┤
│  MODULATION MATRIX                                           [+ SLOT]   │
│  ON  SOURCE            →  TARGET                 DEPTH    CURVE   SLEW  │
│  [x] Vowel CC          →  Synth Filter Cutoff    ▓▓▓▓░    S      40 ms │
│  [x] Breath Amount     →  Reverb Wet            ▓▓░░░    Lin    80 ms │
│  [ ] Drone Gate        →  Resonator Wet         ▓▓▓░░    Exp    25 ms │
│  … до 16 слотов, вертикальный скролл внутри таблицы                     │
└──────────────────────────────────────────────────────────────────────────┘
```

### 4.2 Элементы управления

| Элемент | Тип | Диапазон | По умолчанию | `testTag` |
|---|---|---|---|---|
| M6 enable | switch | on/off | off | `m6_enable` |
| Drone note | read-only indicator | E1–E3 | — | `m6_drone_note` |
| Drone hold | progress ring + текст | 0–100% | — | `m6_drone_hold` |
| Drone cents | bipolar meter | `-50…+50 ¢` | — | `m6_drone_cents` |
| Vowel CC | 4-точки + slider-индикатор | `0…1` | 0.5 | `m6_vowel_cc` |
| Breath meter | level + gate LED | `0…1` | 0 | `m6_breath_meter` |
| Matrix add | button | до 16 слотов | — | `m6_matrix_add` |
| Slot enable | checkbox | on/off | off | `m6_matrix_slot_{i}_enable` |
| Slot source | dropdown | фиксированный список | — | `m6_matrix_slot_{i}_source` |
| Slot target | dropdown | фиксированный список | — | `m6_matrix_slot_{i}_target` |
| Slot depth | slider | `-1.0…+1.0` | 0 | `m6_matrix_slot_{i}_depth` |
| Slot curve | segmented control | Linear/Exp/SCurve | Linear | `m6_matrix_slot_{i}_curve` |
| Slot slew | numeric/slider | `0…500 мс` | 20 мс | `m6_matrix_slot_{i}_slew` |
| Slot delete | icon button | — | — | `m6_matrix_slot_{i}_delete` |
| Save preset | button | — | — | `m6_save_preset` |
| Простой режим | switch | on/off | on | `m6_simple_mode` |
| Дыхание → реверб | switch | on/off | off | `m6_simple_breath_reverb` |
| Гласная → фильтр | switch | on/off | off | `m6_simple_vowel_filter` |
| Голос → рисунок | switch | on/off | off | `m6_simple_voice_riff` |
| Мои пресеты | список + кнопки | — | — | `m6_user_presets` |

### 4.3 Поведение и доступность

- Индикаторы обновляются с частотой 30–60 Гц из snapshot, а не из audio callback. Значения сглаживаются для отображения; «сырые» значения доступны в диагностике.
- Drone-индикатор показывает имя ноты и октаву, cents-стрелку и прогресс удержания. При `confidence < 0.5` — приглушённый вид и подпись «—»; при закрытом гейте hold-кольцо не мигает.
- Vowel CC — шкала `У — О — А — И` с маркером и числом; рядом два мини-бара `openness`/`brightness`. Значение `vowelCc` не округляется до категории: это непрерывный CC.
- Breath — уровень + явный `GATE OPEN/CLOSED`; при `breathAmount > 0.8` акцент только на уровне, без анимации, отвлекающей от записи.
- Матрица: строки высотой ≥ 48 dp; dropdown'ы открываются вне audio thread; слайдер depth имеет центральный «ноль» с магнитом; при depth = 0 слот визуально неактивен, но остаётся в списке.
- Добавление 17-го слота блокируется с сообщением «Maximum 16 slots»; удаление слота не сдвигает остальные индексы в UI до применения команды.
- Все изменения уходят через control layer; UI не пишет в native-массив напрямую. При отклонении команды показывается неблокирующее предупреждение.
- Touch-target ≥ 48 dp; панель не требует горизонтального скролла на 11–13" планшете в альбомной ориентации; таблица скроллится только вертикально внутри своей области.
- Простой режим (§2.4.7) включён по умолчанию: три переключателя вместо таблицы. Расширенный режим открывается тумблером «Расширенно» и показывает те же слоты.
- Кнопки `Сохранить как…`, `Переименовать`, `Удалить`, `Экспорт JSON`, `Импорт JSON` работают по правилам M5 §4.5 и §5.4: M6-конфигурация сохраняется внутри того же файла пресета.

### 4.4 Диагностика

В панели или в Audio Diagnostics отображаются:

- текущая нота дрона, квинта, cents и `holdProgress`;
- `noteSwitchCount` за сессию (аномально высокое значение — сигнал о дребезге);
- `vowelOpenness/Brightness/Cc`, `vowelHeld`, `freezeCount`;
- `breathAmount`, `breathGate`, `plosiveDetected`, `flatnessValid`;
- для каждого слота: source/target, depth, curve, slew, текущий вклад и clamp-флаг;
- `commandDropCount`, `nonFiniteCount`, возраст analysis-кадра.

Это позволяет отличать музыкальное поведение от бага без прослушивания каждого параметра.

---

## 5. Составной JSON-пресет (schema v6)

### 5.1 Формат

M6 расширяет Author Style Preset из M4/M5 (schema v5) объектом `voiceToControl`. Пресет остаётся единым JSON стиля: M3-эффекты, M4-анализ/реверб, M5-адаптивная акустика и M6-матрица сохраняются и загружаются вместе.

```json
{
  "schemaVersion": 6,
  "presetName": "Whisper Drone",
  "author": "User Name",
  "description": "Бас-дрон и воздух, управляемые гласной и дыханием",
  "createdAt": "2026-12-03T12:00:00Z",
  "style": {
    "vocalDynamicEq": { "bands": [] },
    "synthUnmasking": { "mode": "sidechain_dynamic", "bands": [] },
    "smartReverb": { "wetHpfFreqHz": 500, "wetLpfFreqHz": 6000, "wetGainDb": -14 },
    "adaptiveAcoustics": { "enabled": true },
    "voiceToControl": {
      "enabled": true,
      "simpleMode": true,
      "pitchFollower": {
        "enabled": true,
        "rootNote": 0,
        "scale": "minor",
        "bassMinMidi": 28,
        "bassMaxMidi": 52,
        "deadbandCents": 35.0,
        "holdMs": 80,
        "portamentoMs": 35.0,
        "confidenceThreshold": 0.6,
        "pitchTimeoutMs": 200,
        "fifthEnabled": true
      },
      "vowel": {
        "enabled": true,
        "method": "biquad_bank",
        "smoothingMs": 45.0,
        "maxHoldMs": 500,
        "plosiveHoldMs": 60,
        "neutralOpenness": 0.5,
        "neutralBrightness": 0.5
      },
      "breath": {
        "enabled": true,
        "hpfHz": 2500.0,
        "openThreshold": 0.45,
        "closeThreshold": 0.35,
        "attackMs": 25.0,
        "releaseMs": 120.0
      },
      "matrix": {
        "maxSlots": 16,
        "slots": [
          {
            "enabled": true,
            "source": "vowel_cc",
            "target": "synth_filter_cutoff",
            "depth": 0.75,
            "curve": "s_curve",
            "slewRateMs": 40
          },
          {
            "enabled": true,
            "source": "breath_amount",
            "target": "reverb_wet",
            "depth": 0.55,
            "curve": "linear",
            "slewRateMs": 80
          },
          {
            "enabled": true,
            "source": "voice_present",
            "target": "keys_riff_gain_db",
            "depth": -1.0,
            "curve": "s_curve",
            "slewRateMs": 60
          }
        ]
      }
    },
    "presetOrigin": "user"
  }
}
```

### 5.2 Валидация и миграция

- `schemaVersion` — целое; v6 обязателен для `voiceToControl`. Пресеты v3/v4/v5 читаются с `voiceToControl.enabled = false` и значениями по умолчанию; неизвестные поля игнорируются с предупреждением, но не ломают валидный пресет.
- `deadbandCents` — `20…50`; `holdMs` — `60…100`; `portamentoMs` — `20…60`; `pitchTimeoutMs` — `50…500`.
- `smoothingMs` — `30…80`; `maxHoldMs` — `100…2000`; `plosiveHoldMs` — `40…80`.
- `hpfHz` — `1500…4000`; `openThreshold`/`closeThreshold` — `0…1` и `open > close`; `attackMs` — `5…100`; `releaseMs` — `30…500`.
- `matrix.slots` — не более 16; `depth` — `-1…+1`; `slewRateMs` — `0…500`; `curve` — из `linear|exponential|s_curve`; `source`/`target` — из фиксированных enum-списков, включая `voice_present`, `keys_riff_gain_db`, `keys_tail_follow01`, `near_field_distance`.
- `simpleMode` — булево; при `true` UI показывает три готовых маршрута (§2.4.7), но слоты в файле остаются полными.
- `presetOrigin` — `factory|user|measured` (M5 §5.4).
- Невалидный M6-объект отклоняется целиком или заменяется дефолтным с явным предупреждением; активный engine state не остаётся частично обновлённым.
- Пресет не содержит аудиоданных, абсолютных путей и указателей; все поля POD/JSON-friendly.

### 5.4 Пользовательские пресеты

M6-конфигурация не сохраняется отдельным файлом: она входит в тот же пользовательский пресет, что и M3/M4/M5. Хранение, `presetId`, экспорт/импорт и правила валидации — как в M5 §5.4.

### 5.3 Factory presets

| Название | Drone | Vowel | Breath | Сценарий |
|---|---|---|---|---|
| **Whisper Drone** | минор, E1–E3, hold 80 мс | cutoff + S-curve | reverb wet 55% | тихий бас-дрон с дыханием |
| **Open Choir** | мажор, октавный дрон | openness → drive, brightness → air | тактильный слой 30% | широкое «хоровое» открытие |
| **Closed Room** | пентатоника, hold 100 мс | мягкий S-curve, малая глубина | только ASMR-посыл | камерный шёпот, минимум движения |
| **Bass Anchor** | только бас + квинта | cutoff 40% | reverb wet 20% | стабильная опора для живой игры |

---

## 6. Definition of Done (DoD) для M6

### 6.1 `PitchToDroneFollower`

- [ ] Синус с вибрато 6 Гц / ±30 ¢ вокруг устойчивой ноты не вызывает ни одного ложного переключения (0 `noteSwitchCount` за 10 с).
- [ ] Устойчивый шаг > ±35 ¢ (например, +100 ¢ на соседнюю ступень лада), удерживаемый > 100 мс, переключает `droneMidiNote` ровно один раз; при удержании 60–100 мс дребезга нет.
- [ ] Квантование в лад корректно для всех поддерживаемых ладов; нота всегда остаётся в `bassMinMidi…bassMaxMidi`.
- [ ] Квинта выбирается детерминированно; при отсутствии чистой квинты флаг `fifthIsPerfect = false`, и M5 не обязан следовать за ней.
- [ ] Потеря voiced/confidence дольше `pitchTimeoutMs` закрывает `droneGate` без щелчка; возврат открывает гейт с атакой 20 мс.
- [ ] Portamento 20–60 мс не даёт ступеньки в `droneFreqHz`; `SympatheticResonator` не «щёлкает» при смене ноты.
- [ ] `process()`/`update()` не аллоцирует и не блокирует; состояние конечно, без NaN/Inf.

### 6.2 `VowelFormantTracker`

- [ ] Синтетические гласные `/u/` (резонансы ≈300/800 Гц) и `/a/` (≈750/1200 Гц) стабильно разводят `vowelOpenness01` к разным концам `[0, 1]`; разница ≥ 0.4 после сглаживания.
- [ ] `vowelBrightness01` для `/i/` (≈300/2200 Гц) выше, чем для `/u/`, не менее чем на 0.4.
- [ ] Глухой согласный/пауза замораживает выход (Sample-and-Hold); максимальный sample-to-sample выброс после разморозки ≤ 0.02 нормированного значения, без резких скачков cutoff.
- [ ] Взрывной согласный (*п/т/к*) не классифицируется как гласная: `plosiveDetected` удерживает S&H 40–80 мс.
- [ ] Нормировка относительно $f_0$: одна и та же гласная на 110/220/440 Гц даёт `vowelOpenness` в пределах ±0.1.
- [ ] One-pole smoothing 30–80 мс достигает 95% за заданное время; bypass/переключение метода — crossfade 50 мс.
- [ ] LPC-альтернатива (если включена) работает только в analysis worker; `process()` в audio tick не вызывает FFT/LPC и не аллоцирует.

### 6.3 `BreathUnvoicedDetector`

- [ ] Белый шум после HPF 2.5 кГц даёт `breathAmount > 0.8` и `breathGate = true`.
- [ ] Чистый синус (220/440/1000 Гц) даёт `breathAmount < 0.1` и `breathGate = false`.
- [ ] Низкочастотный гул 80 Гц не открывает гейт (`breathAmount < 0.1`) даже при высокой амплитуде.
- [ ] HPF ослабляет 80 Гц не менее чем на 24 дБ относительно 3 кГц (два каскада).
- [ ] Attack 20–40 мс и release 80–150 мс соблюдаются; при закрытии гейта нет ступеньки.
- [ ] Взрывной согласный даёт `plosiveDetected`, но не открывает breath gate сам по себе.
- [ ] При недоступном spectral flatness fallback не открывает гейт на тишине; `flatnessValid` корректен.

### 6.4 `ModulationMatrix`

- [ ] Все три кривые проверены на монотонность и граничные значения: `Linear(0)=0`, `Linear(1)=1`; `Exponential(0)=0`, `Exponential(1)=1`; `SCurve(0)=0`, `SCurve(1)=1`, `SCurve(0.5)=0.5`.
- [ ] `depth = -1` и `+1` дают нижнюю/верхнюю границу цели; несколько слотов на одну цель суммируются и жёстко clamp'ятся.
- [ ] `slewRateMs` ограничивает скорость изменения; при 0 — мгновенно, при 500 мс — полный диапазон не быстрее 500 мс; ступенек и «зиппера» нет.
- [ ] 16 слотов обрабатываются за bounded время; 17-й слот отклоняется, `commandDropCount` не растёт при нормальной работе.
- [ ] `VoicePresent` не открывается на тишине и на низкочастотном гуле; в паузе `KeysRiffGainDb` возвращается к 0 дБ за `slewRateMs` + release без ступеньки.
- [ ] Новые цели (`KeysRiffGainDb`, `KeysTailFollow01`, `NearFieldDistance`) и источник `VoicePresent` проходят те же clamp/NaN-тесты, что и остальные.
- [ ] Простой режим: три готовых маршрута дают те же значения `TargetValues`, что и эквивалентные слоты расширенной таблицы; переключение режима не меняет звук.
- [ ] NaN/Inf на любом source не попадает в выход; `nonFiniteCount` инкрементируется, цель остаётся в допустимом диапазоне.
- [ ] Clamp соблюдается для всех целей: cutoff ≤ Nyquist и ≥ 200 Гц, wet/granular/tactile ∈ `[0,1]`, dB-цели в документированных границах.
- [ ] Массовая загрузка snapshot и одиночные команды не блокируют audio thread; revision защищает от поздних команд.
- [ ] `process()` не аллоцирует, не блокирует, не читает UI-struct, не использует строки.

### 6.5 Общие критерии и приёмка

- [ ] Все четыре модуля M6 живут в `core-dsp`, собираются на Linux x86_64 с `-Wall -Wextra -Wpedantic -Werror`, не включают Android SDK/Oboe/JNI.
- [ ] 100% математических функций и расчётных ветвей M6 покрыты детерминированными GoogleTest; coverage не имеет непокрытых math-ветвей, кроме документированных guard'ов.
- [ ] GoogleTest/CTest: полный набор M6 зелёный; тесты используют reference-векторы, а не только «не упало».
- [ ] ASan/UBSan и TSan: полный прогон M6-тестов зелёный; ни одного отчёта sanitizer.
- [ ] AI Real-Time Audio Gate: в diff C++ нет аллокаций, мьютексов, I/O, JNI, исключений и неограниченных циклов в `process()`; ложные срабатывания проверены.
- [ ] HIL на Xiaomi Pad 7 + Focusrite Scarlett Solo 3rd Gen: 48 кГц, buffer 256 frames, 30 минут непрерывной работы с одновременно включёнными M4 + M5 + M6 — **0 xruns/underruns**, CPU headroom ≥ 30%.
- [ ] Стресс 48 кГц / 128 frames (10 минут) с M4+M5+M6 не даёт xruns; при нехватке CPU M6 деградирует предсказуемо (bypass матрицы/экстракторов), а не ломает поток.
- [ ] HIL-прослушивание: дрон не «дребезжит» на вибрато; гласная управляет cutoff без хлопков на *п/т/к*; дыхание открывает воздух/реверб только на выдохах, гул комнаты не открывает гейт.
- [ ] JSON-пресет schema v6 сохраняется/загружается, проходит range/schema validation, мигрирует v5 → v6; невалидный пресет не меняет активный engine state. Пресеты M3–M5 читаются без потери данных.
- [ ] Пользовательский пресет с M6-блоком проходит round-trip `Сохранить как…` → `Экспорт` → `Импорт` (M5 §5.4); `presetId` в проекте не ломается при переименовании.
- [ ] **Экспорт:** результат M6-модуляции полностью попадает в экспортированный WAV; live и export совпадают в пределах допусков.
- [ ] Compose-панель M6 проходит L4: альбомная вёрстка, три живых индикатора, таблица до 16 слотов, touch-target ≥ 48 dp, состояния confidence/low-signal, сохранение/восстановление пресета.
- [ ] Offline render проекта с M6-модуляцией совпадает с real-time по параметрам/уровням в пределах допусков; M6 не добавляет latency и не меняет PDC.

---

## 7. Зависимости и последовательность реализации

| Порядок | Компонент | Зависит от | Примечание |
|---:|---|---|---|
| 1 | `M6Control.h` / `VoiceControlFrame` | M5 `ModulationFrame`, `SpscRingBuffer` | Сначала фиксируем контракт управления |
| 2 | `PitchToDroneFollower` | M4 `PitchTracker`, M2 `TempoGrid` (лад/нота) | Deadband + hold + portamento |
| 3 | `VowelFormantTracker` (biquad bank) | M3 biquad primitives, M4 pitch | 5 полос, нормировка по $f_0$, S&H |
| 4 | `BreathUnvoicedDetector` | M4 `FftAnalyzer`, `PitchTracker`, M3 biquad HPF | ZCR + flatness + aperiodicity |
| 5 | `VowelFormantTracker` (LPC12, optional) | п.3, analysis worker | Только non-RT, crossfade |
| 6 | `ModulationMatrix` | п.1; target descriptors | 16 слотов, кривые, slew, clamp |
| 7 | `M6Chain` | п.2–6 | Единый порядок и публикация целей |
| 8 | Интеграция с M5 | `SympatheticResonator`, `GhostHarmony`, `TimbralMirror`, `BreathGrooveAndGlue` | Low-priority tuning source и параметры |
| 9 | Compose-панель + JSON v6 | п.7–8, Domain/State | UI, пресеты, миграция |
| 9a | Простой режим (три маршрута) | п.6 | Только UI: те же слоты, другие значения по умолчанию |
| 9b | Пользовательские пресеты (общие с M5) | п.9, M5 §5.4 | `presetId`, экспорт/импорт, round-trip |
| 10 | HIL + performance tuning | всё выше | Xiaomi Pad 7 + Scarlett Solo |

M6 не начинается, пока M4 не стабилизировал `PitchTracker::Result`/`FftAnalyzer`, а M5 — интерфейсы `SympatheticResonator`/`GhostHarmony`/`TimbralMirror`/`BreathGrooveAndGlue`. Иначе контракт управления придётся переписывать одновременно с DSP.

---

## 8. Риски и митигации

| Риск | Вероятность | Влияние | Митигация |
|---|---|---|---|
| Вибрато/подъезды вызывают дребезг дрона | Высокая | Высокое | Deadband 35 ¢ + hold 80 мс + portamento; медианный фильтр; HIL на живом вокале |
| Октавные ошибки PitchTracker уводят дрон | Средняя | Среднее | Сворачивание в басовый диапазон, confidence-гейт, hold-таймаут, диагностика `noteSwitchCount` |
| Формантный банк путает гласные на высоком/низком регистре | Средняя | Среднее | Нормировка по $f_0$, прототипы, сглаживание, LPC-альтернатива в worker |
| Взрывные согласные дают щелчок cutoff | Высокая | Высокое | Sample-and-Hold + plosive hold 40–80 мс; slew в матрице; тест на *п/т/к* |
| Дыхание/гул комнаты ложно открывают reverb/ASMR | Средняя | Среднее | HPF 2.5 кГц, энергетический порог, ZCR+flatness+aperiodicity, гистерезис гейта |
| Матрица с несколькими слотами уходит в NaN/clamp | Низкая | Высокое | Финитный guard, clamp, предыдущее валидное значение, тесты границ |
| 16 слотов и обновления UI создают нагрузку/гонки | Низкая | Среднее | Fixed array, SPSC-команды, snapshot/revision, bounded apply 8 команд/блок |
| Управляющая задержка ощущается как «запаздывание» | Средняя | Среднее | Slow-модуляция 10–30 мс, сглаживание, не использовать для live-мониторинга; UI показывает hold |
| Пресет v6 ломает совместимость с M3–M5 | Средняя | Среднее | Строгая миграция, `enabled=false` по умолчанию, неизвестные поля игнорируются, round-trip тесты |
| M6 + M5 не влезают в CPU на Pad 7 | Средняя | Высокое | Biquad-банк вместо FFT, 16 слотов, LPC только в worker, профилирование, graceful bypass |
| Простой режим скрывает неожиданно активный слот | Средняя | Низкое | Простой режим показывает только свои три маршрута; в расширенном режиме видны все слоты и их фактический вклад |
| Новичок включает все три маршрута сразу и получает «жижу» | Средняя | Среднее | Значения по умолчанию консервативны; в UI подсказка «включай по одному» |

---

*Спецификация M6 v1.0 — 2026-12-03*
