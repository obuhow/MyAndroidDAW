# M5 — Adaptive Acoustics & Voice-Driven Arrangement

> **Статус:** инженерная спецификация этапа M5 (планируемый после M4)
>
> **Зависимости:** M1 (Audio Core), M2 (Timeline & Rhythm), M3 (Mixing & Presets), M4 (Smart Mixing, Vocal Assistant & Overdubbing)
>
> **Связанные документы:** [PRD](PRD.md), [Архитектура](ARCHITECTURE.md), [Стратегия тестирования](TEST_STRATEGY.md), [UI/UX](UI_DESIGN.md)

---

## 1. Концепция и переиспользование M4

### 1.1 Музыкальный фокус

M5 — это не «ещё один набор эффектов», а аранжировочный слой для минималистичного состава:

- **вокал** с широким регистром: от плотных грудных низов до лёгкого фальцета;
- **клавишный аккомпанемент** без густой полифонии: басовая нота, квинта, октавные и обертоновые подпорки;
- **никаких ударных** как обязательного элемента грува — пульсация и склейка создаются дыханием вокала, резонансом инструмента и микродинамикой.

Задача M5 — заставить синтезатор и мастер-шину *следовать за голосом*, а не конкурировать с ним. Вокал остаётся главным источником интонации, регистра, фразировки и тембрального баланса; клавиши получают управляемые микроотклонения, комплементарный тембр и призрачные гармонические оттенки.

### 1.2 Поток сигнала

```text
                         ┌──────────────────────────────┐
  Vocal track (playback) │ M4 analysis tap              │
  ──────────────────────▶│ PitchTracker · FftAnalyzer   │
                         │ (analysis worker, non-RT)    │
                         └──────────────┬───────────────┘
                                        │ ModulationFrame (fixed-size, SPSC)
                                        ▼
┌──────────────────────────────────────────────────────────────────────────────┐
│                         Oboe output callback (one tick)                       │
│                                                                              │
│  Vocal ───────────────┬───────────────┬──────────────────┬──────────────┐    │
│                       │               │                  │              │    │
│                       ▼               ▼                  ▼              ▼    │
│              SympatheticResonator  GhostHarmony   Breath envelope   analysis│
│                       │               │                  │              │    │
│                       │               │                  ▼              │    │
│  Synth ──▶ TimbralMirror ──▶ VoiceMasterMicroTuner ──▶ BreathGroove  │    │
│                       │               │                  │              │    │
│                       └───────────────┴──────────────────┘              │    │
│                                       │                                 │    │
│                                       ▼                                 │    │
│                          Sum (vocal + synth + returns)                  │    │
│                                       │                                 │    │
│                                       ▼                                 │    │
│                          Shared Non-Linear Glue (2× OS)                 │    │
│                                       │                                 │    │
│                                       ▼                                 │    │
│                                  Master bus                              │    │
└──────────────────────────────────────────────────────────────────────────────┘
```

Порядок обработки внутри одного аудио-тика фиксирован и детерминирован. Все модули получают один и тот же immutable `ModulationFrame`; ни один модуль не запускает анализ, не читает диск и не ждёт другой поток.

### 1.3 Что именно берётся из M4

M5 не дублирует анализ. Он использует уже определённые в M4 интерфейсы:

| Источник M4 | Поле | Использование в M5 |
|---|---|---|
| `PitchTracker::Result` | `voiced`, `freqHz`, `midiNote`, `centsDeviation`, `confidence`, `frameIndex` | тональный центр вокала, выбор регистра, интервал для `GhostHarmony`, гейт достоверности |
| `FftAnalyzer` | спектр / LTAS, спектральный центроид, spectral flatness | яркость и придыхание для `TimbralMirror`, выбор «воздуха» и нижней середины |
| `PitchTracker` periodicity / HNR | `hnrDb` (или `1 - aperiodicity`) | различение чистого тона и придыхания |
| `EnvelopeFollower` (M4 sidechain) | огибающая вокала | `BreathGrooveAndGlue`, гейт `GhostHarmony`, возбуждение `SympatheticResonator` |
| `TempoGrid` (M2) | BPM, фаза доли | синхронизация `Binaural / Harmonic Tremolo` |

Анализ выполняется в **analysis worker** (не в Oboe callback): `PitchTracker` и `FftAnalyzer` работают на копии/токе вокальной дорожки, а результат публикуется в audio thread фиксированными записями. Это сохраняет M4-контракт «FFT — оффлайн/фоново» и одновременно даёт M5 управляющие сигналы, достаточно свежие для slow-модуляции. Допустимая задержка управления — **20–40 мс**; она маскируется сглаживанием параметров и не влияет на sample-accurate playback.

### 1.4 Real-time contract

Все пять DSP-модулей M5 находятся в `core-dsp`, не включают Android SDK/Oboe/JNI и подчиняются тем же правилам, что M1–M4:

1. `process()` не вызывает `new`, `malloc`, `std::vector::push_back`, `std::function`, не создаёт исключений, не логирует, не делает файлового/сетевого I/O и не вызывает JNI.
2. В `process()` нет `std::mutex`, `condition_variable`, spin-wait, `future` или иных блокирующих примитивов.
3. Все линии задержки, резонаторы, фильтры, half-band буферы и scratch-буферы выделяются в `prepare()`/конструкторе до старта аудиопотока.
4. Все циклы ограничены `frames`, `maxVoices`, `maxBlockFrames` или фиксированным размером банка; циклов «пока не закончится сигнал» нет.
5. Параметры и коэффициенты рассчитываются на control thread и публикуются snapshot'ом/атомиком; audio thread применяет их на границе блока или плавно интерполирует.
6. Выход ограничен документированными диапазонами; при переполнении/NaN модуль сбрасывает состояние в безопасную тишину и выставляет диагностический счётчик, не блокируя callback.

---

## 2. Подсистемы и DSP-алгоритмы

Уточнения по авторским настройкам, приоритетам и границе v5: [нормативная поправка M5](specs/M5-AUTHORED-CONFIGURATION-AMENDMENT.md).

### 2.1 `VoiceMasterMicroTuner` — «обратный автотюн» и ручка Fusion ↔ Friction

#### 2.1.1 Идея

Обычный автотюн двигает **вокал** к сетке. M5 делает наоборот: **синтезатор** микроскопически подстраивается к интонационному центру вокала. Вокал не обрабатывается и не «исправляется»; он остаётся естественным, а клавиши подстраиваются так, чтобы унисон, квинта или обертоны не расползались.

#### 2.1.2 Оценка устойчивого тонального центра

Вход — поток `PitchTracker::Result` с hop 512 @ 48 кГц (≈10.7 мс). Обработка ведётся в центах:

$$ p = 6900 + 1200 \cdot \log_2\left(\frac{f_0}{440}\right) \quad [\text{cents относительно A4=440 Гц}] $$

Алгоритм:

1. **Отбор кадров:** учитываются только `voiced == true`, `confidence ≥ 0.7` и `vocalRmsDb ≥ -45 dBFS`. Unvoiced/тихие кадры не двигают центр.
2. **Медианный фильтр:** скользящее окно 9–15 кадров (≈100–160 мс). Медиана подавляет вибрато 4–7 Гц и короткие формантные выбросы, но сохраняет устойчивое смещение фразы.
3. **Slew-rate limiter:** скорость изменения центра ограничена `slewCentsPerSec` (по умолчанию 40 ¢/с). Быстрый подъезд к ноте (портаменто) и глиссандо не успевают утащить за собой синтезатор.
4. **Гистерезис и note-change hold:** при смене `midiNote` на устойчивом кадре центр удерживается 120 мс, затем плавно переустанавливается на новую ноту. Это игнорирует «слайд» между нотами, но не мешает долгой ноте.
5. **Deadband:** изменения меньше 1.5 ¢ не применяются (защита от дрожания оценки).

Итоговая целевая поправка:

$$ \Delta_{\text{target}} = \operatorname{clamp}\left(\Delta_{\text{center}} + f_{\text{fusion}} + \Delta_{\text{JI}},\ -50,\ +50\right) \quad [\text{cents}] $$

где `Δ_center` — сглаженное отклонение вокала от равномерной темперации, `f_fusion` — пользовательский параметр Fusion ↔ Friction, `Δ_JI` — поправка чистого строя (опционально).

#### 2.1.3 Параметр Fusion ↔ Friction

| Значение | Название | Поведение |
|---:|---|---|
| `0 ¢` | **Fusion** | синтезатор точно следует интонационному центру вокала; унисон/октавы максимально слитны |
| `+6 ¢` | мягкий Friction | появляются медленные акустические биения в общих обертонах, «аналоговый» объём |
| `+12 ¢` | Friction | заметные биения и лёгкая расстроенность; аккомпанемент перестаёт быть стерильным |

UI-диапазон — `0…+12 ¢`; внутренний clamp — `±50 ¢` (с учётом JI и будущих режимов). При изменении параметра применяется линейный переход 100 мс, чтобы перетаскивание слайдера не давало zipper-noise.

#### 2.1.4 Микро-сдвиг высоты: двухголовая дробная линия задержки

FFT-фазовый вокодер размывает атаки пианино и даёт pre-echo. M5 использует time-domain pitch shifter:

- Две читающие головы на одной предвыделенной линии задержки.
- Головы движутся по пилообразному (точнее, треугольному) закону задержки в противоположных фазах; когда одна голова подходит к границе диапазона, вторая уже в середине.
- **Кубическая интерполяция Эрмита** по четырём соседним сэмплам:

$$ y[n] = h_{00}(t)x[i] + h_{10}(t)x[i+1] + h_{01}(t)x[i+2] + h_{11}(t)x[i+3] $$

где `t` — дробная часть задержки, `h_ij` — базисные полиномы Эрмита.

- **Equal-power crossfade** между головами (5–10 мс) в момент смены; кроссфейд запускается только после прохождения головой 80–90% диапазона.
- **Transient hold:** при обнаружении атаки (быстрый рост огибающей) скорость изменения задержки замораживается на 2–3 мс, чтобы не «жевать» атаку пианино. Это не FFT-smearing: сигнал остаётся во временной области, атака не размазывается по всему блоку.
- Диапазон задержки: `D_min = 15 мс`, `D_max = 35 мс`, базовая задержка `D_0 = 20 мс`; для `+50 ¢` (`r = 1.0293`) одной голове хватает ≈0.68 с, затем кроссфейд.
- Стерео: L/R обрабатываются одинаковым управляющим сигналом, но независимыми линиями; стереообраз не «плывёт».

Сдвиг в центах и коэффициент:

$$ r = 2^{\Delta/1200}, \qquad \text{delay slope} = 1 - r \quad [\text{samples/sample}] $$

Отрицательный сдвиг реализуется обратным наклоном; ограничение `|Δ| ≤ 50 ¢`.

#### 2.1.5 Just Intonation (опционально)

Режим чистого строя работает в двух областях:

- **`TrackGlobal`** (по умолчанию для уже сведённой аудиодорожки): опора — валидная басовая нота, иначе валидная тоника, иначе JI-поправка равна нулю. Опора согласуется с вокальным центром общим сдвигом; внутренние интервалы дорожки сохраняются.
- **`NoteEvent`** зарезервирован в M5 (Spec 021 §5). В понотном режиме поправка применялась бы к каждой ступени до суммирования. Целевые отношения:

| Интервал | Равномерная темперация | Чистый строй | Поправка к верхней ноте |
|---|---:|---:|---:|
| малая терция | 300 ¢ | `6/5` = 315.64 ¢ | `+15.64 ¢` |
| большая терция | 400 ¢ | `5/4` = 386.31 ¢ | `-13.69 ¢` |
| чистая квинта | 700 ¢ | `3/2` = 701.96 ¢ | `+1.96 ¢` |
| малая секста | 800 ¢ | `8/5` = 813.69 ¢ | `+13.69 ¢` |
| большая секста | 900 ¢ | `5/3` = 884.36 ¢ | `-15.64 ¢` |

Поправки складываются с `Δ_center` и `f_fusion`, затем clamp до `±50 ¢`.

#### 2.1.6 API

```cpp
// core-dsp/include/dsp/VoiceMasterMicroTuner.h
namespace dsp::m5 {

struct MicroTunerConfig {
    int32_t sampleRate = 48000;
    int32_t medianWindow = 9;             // 9..15, нечётное
    float confidenceThreshold = 0.7f;
    float minRmsDb = -45.0f;
    float slewCentsPerSec = 40.0f;
    float deadbandCents = 1.5f;
    int32_t noteChangeHoldMs = 120;
    float followAmount01 = 1.0f;          // 0 = слежение выключено, 1 = полное (§2.1.7)
    float fusionFrictionCents = 0.0f;     // UI 0..12, расширенная настройка
    float maxShiftCents = 50.0f;
    float baseDelayMs = 20.0f;
    float minDelayMs = 15.0f;
    float maxDelayMs = 35.0f;
    float crossfadeMs = 8.0f;
    bool justIntonation = false;
    enum class JiScope { TrackGlobal, NoteEvent } jiScope = JiScope::TrackGlobal;
};

class VoiceMasterMicroTuner {
public:
    explicit VoiceMasterMicroTuner(const MicroTunerConfig& cfg);
    ~VoiceMasterMicroTuner();

    void prepare(int32_t maxBlockFrames);         // control thread
    void setConfig(const MicroTunerConfig& cfg);  // control thread, snapshot
    void reset() noexcept;                        // только при остановленном audio thread

    // Real-time: stereo synth insert. 0 allocations, 0 locks.
    void process(float* left, float* right, int32_t frames,
                 const ModulationFrame& control) noexcept;

    int32_t latencySamples() const noexcept;      // базовая задержка линии
    float currentShiftCents() const noexcept;     // для UI/диагностики
    float estimatedCenterCents() const noexcept;
};

} // namespace dsp::m5
```

#### 2.1.7 Простой режим: одна ручка «Слежение голоса»

`fusionFrictionCents = 0 ¢` — это Fusion, то есть **полное** следование за голосом, а не «эффект выключен». Для начинающего музыканта это неочевидно, поэтому в конфиг и UI вводится одна ручка:

- `followAmount01` (`0…1`, по умолчанию `1`) — доля сдвига, которая применяется к синтезатору;
- `followAmount01 = 0` — модуль ничего не меняет: линия задержки не используется, `latencySamples()` возвращает `0`;
- `followAmount01 = 1` — поведение §2.1.2 как есть.

Итоговая формула:

$$ \Delta_{\text{applied}} = \text{followAmount01} \cdot \operatorname{clamp}\left(\Delta_{\text{center}} + f_{\text{fusion}} + \Delta_{\text{JI}},\ -\text{maxShiftCents},\ +\text{maxShiftCents}\right) $$

`Fusion ↔ Friction` остаётся расширенной настройкой и в простом режиме не показывается (§4.5).

---

### 2.2 `TimbralMirror` — регистровое зеркало тембра

#### 2.2.1 Принцип комплементарности

Вокал и клавиши не должны занимать одни и те же частоты и одну и ту же «плотность». M5 строит обратную связь по регистру:

- **Фальцет** (высокий, часто придыхательный): у вокала мало энергии внизу и много «воздуха» сверху. Клавишам открываются **глубокий низ** и **верхний воздух**, чтобы ансамбль не стал тонким.
- **Грудные низы** (плотный, тёмный, с сильной нижней серединой): у вокала много тела в 150–500 Гц. У синтезатора автоматически **прореживается нижняя середина** и слегка усиливается **артикуляция** в 1.5–3 кГц, чтобы вокал оставался разборчивым.

Это не статический EQ: баланс непрерывно следует за текущим регистром и тембром вокала.

#### 2.2.2 Признаки

Из M4 `PitchTracker` и `FftAnalyzer` формируются нормализованные признаки `0…1`:

| Признак | Формула/источник | Смысл |
|---|---|---|
| `register01` | `clamp(log2(f0/98) / log2(1046.5/98), 0, 1)` | 0 — грудной низ (G2), 1 — высокий фальцет (C6) |
| `brightness01` | `clamp(log2(centroidHz/200) / log2(8000/200), 0, 1)` | спектральный центроид, яркость |
| `breathiness01` | `clamp((flatness - 0.05) / 0.55, 0, 1)` или `1 - clamp(hnrDb/30, 0, 1)` | придыхание vs чистый тон |
| `confidence` | `PitchTracker::confidence` | достоверность кадра |

Если кадр unvoiced или confidence ниже порога, используются последние сглаженные значения с плавным затуханием к нейтральному балансу (не к нулю), чтобы не было резкого «схлопывания» тембра.

#### 2.2.3 Маппинг в EQ

Веса регистров:

$$ w_{\text{falsetto}} = \operatorname{smoothstep}(0.55, 0.85, r) \cdot c $$
$$ w_{\text{chest}} = (1 - \operatorname{smoothstep}(0.15, 0.45, r)) \cdot c $$

где `r = register01`, `c = confidence`.

| Полоса | Частота | Форма | Гейн | Управление |
|---|---:|---|---:|---|
| Deep low | 90–120 Гц | low shelf | `0…+3.0 dB` | `w_falsetto` (+ немного `breathiness`) |
| Air | 6.5–8 кГц | high shelf | `0…+2.5 dB` | `w_falsetto` + `breathiness` |
| Lower mid carve | 250–400 Гц | peaking, Q≈0.8 | `0…-3.5 dB` | `w_chest` |
| Articulation | 1.8–2.8 кГц | peaking, Q≈0.9 | `0…+2.0 dB` | `w_chest` |

Суммарный гейн любой полосы ограничен `±4 dB`; при `confidence < 0.5` веса плавно уменьшаются.

#### 2.2.4 Отсутствие кликов при модуляции

Резкое переключение коэффициентов biquad — источник щелчков. Поэтому:

1. Все гейны и частоты сглаживаются one-pole с `τ = 10–20 мс` (по умолчанию 15 мс).
2. Коэффициенты пересчитываются не каждый сэмпл, а на control-границе (каждые 16–32 сэмпла) и **линейно интерполируются** к новым значениям на протяжении 10–20 мс.
3. Состояние фильтра (`z1`, `z2`) сохраняется; при смене структуры/байпаса используется equal-power crossfade 10–20 мс между старой и новой цепочкой.
4. Включение/выключение модуля — crossfade, а не мгновенный bypass.

#### 2.2.5 API

```cpp
// core-dsp/include/dsp/TimbralMirror.h
namespace dsp::m5 {

struct TimbralMirrorConfig {
    int32_t sampleRate = 48000;
    float deepLowHz = 110.0f;
    float deepLowMaxDb = 3.0f;
    float airHz = 7500.0f;
    float airMaxDb = 2.5f;
    float lowerMidHz = 320.0f;
    float lowerMidMaxCutDb = 3.5f;
    float lowerMidQ = 0.8f;
    float articulationHz = 2200.0f;
    float articulationMaxDb = 2.0f;
    float articulationQ = 0.9f;
    float smoothingMs = 15.0f;
    int32_t coefficientUpdateInterval = 32;
};

class TimbralMirror {
public:
    explicit TimbralMirror(const TimbralMirrorConfig& cfg);
    ~TimbralMirror();

    void prepare(int32_t maxBlockFrames);
    void setConfig(const TimbralMirrorConfig& cfg);
    void reset() noexcept;

    // Real-time: stereo synth insert.
    void process(float* left, float* right, int32_t frames,
                 const TimbralFeatures& features) noexcept;

    float currentDeepLowDb() const noexcept;   // для UI
    float currentAirDb() const noexcept;
    float currentLowerMidDb() const noexcept;
    float currentArticulationDb() const noexcept;
};

} // namespace dsp::m5
```

---

### 2.3 `SympatheticResonator` — «живая дека»

#### 2.3.1 Идея

Акустическое пианино отвечает на голос: его дека и струны резонируют на частотах, близких к сыгранным нотам. M5 имитирует этот эффект: вокальный сигнал возбуждает банк высокодобротных резонаторов, настроенных на **активные ноты клавишной партии, их октавы и квинты**. В результате клавиши звучат не как сухой сэмпл, а как инструмент, который «живёт» в одной комнате с голосом.

#### 2.3.2 Банк резонаторов

- **4–8 голосов** (по умолчанию 8). Каждый голос — 2nd-order bandpass/resonator с TDF-II или прямой формой, устойчивой при высоком Q.
- **Q = 80–300** (по умолчанию 160); полоса `BW = f0/Q`, коэффициент затухания `r = exp(-π·BW/sr)`, полюса внутри единичной окружности (`r < 0.9995`).
- На каждую активную ноту назначаются приоритетные голоса:
  1. основной тон;
  2. квинта (+7 полутонов);
  3. октава (+12);
  4. дуодецима (+19);
  5. остальные обертоны/октавы — по доступным слотам.
- Гейны голосов убывают с удалением от основного тона; суммарный wet ограничен.

Допустимая альтернатива для «щипкового» характера — **линии Карплуса–Стронга** с демпфированием и fractional delay. Они используют тот же API и тот же банк настроек; выбор режима фиксируется в конфиге. Базовая реализация M5 — модальный банк biquad-резонаторов, так как он детерминированнее и проще тестируется.

#### 2.3.3 Источник настройки

Настройка не должна зависеть от FFT в audio thread. Используются:

- **Основной путь:** `ActiveNote[]` из аранжировочного слоя (нотные события/партитура) — MIDI-нота, velocity, start/end frame. Максимум 8 записей в `ModulationFrame`.
- **Fallback:** если партия существует только как аудио, фоновый `FftAnalyzer` (M4) извлекает низкие устойчивые пики и заполняет те же `ActiveNote`; это происходит вне callback.
- Если активных нот нет, резонатор плавно затухает и не шумит.

#### 2.3.4 Возбуждение и выход

- Вход — вокальный сигнал после M4-обработки, но **до** M5 (dry vocal tap).
- Перед банком: high-pass 100–150 Гц (убирает рокот), опциональный band-pass 200–4000 Гц и мягкий drive.
- Огибающая вокала управляет уровнем возбуждения; при паузах резонаторы не получают энергии и затухают естественно.
- Выход банка суммируется **в шину синтезатора** (не в вокал) на уровне `-18 dB` по умолчанию, максимум `-12 dB`.
- DC blocker и soft limiter (`tanh` только на wet, не на сухом сигнале) защищают от накопления энергии.
- Обратной связи «выход резонатора → вход резонатора → вокал» нет: это параллельный return, а не insert с рециркуляцией.

#### 2.3.5 Перестройка без щелчков

При смене аккорда слоты не перезаписываются мгновенно:

1. Новый голос стартует с gain 0 и плавно открывается за 15–30 мс.
2. Старый голос закрывается за 30–50 мс, сохраняя хвост.
3. Частота резонатора глайдом переходит к новой (10–20 мс), если слот переиспользуется.
4. Note-off запускает демпфирование с `releaseMs = 50–200 мс`.

Всё это — bounded-арифметика без аллокаций; максимум голосов фиксирован.

#### 2.3.6 API

```cpp
// core-dsp/include/dsp/SympatheticResonator.h
namespace dsp::m5 {

enum class ResonatorMode { ModalBiquad, KarplusStrong };

struct SympatheticResonatorConfig {
    int32_t sampleRate = 48000;
    int32_t maxVoices = 8;              // 4..8
    ResonatorMode mode = ResonatorMode::ModalBiquad;
    float q = 160.0f;                   // 80..300
    float inputHpfHz = 120.0f;
    float inputLpfHz = 4500.0f;
    float wetGainDb = -18.0f;
    float attackMs = 20.0f;
    float releaseMs = 120.0f;
    float retuneMs = 18.0f;
    float maxWetGainDb = -12.0f;
};

class SympatheticResonator {
public:
    explicit SympatheticResonator(const SympatheticResonatorConfig& cfg);
    ~SympatheticResonator();

    void prepare(int32_t maxBlockFrames);
    void setConfig(const SympatheticResonatorConfig& cfg);
    void reset() noexcept;

    // Real-time: vocal возбуждает банк, wet добавляется в synth L/R.
    void process(const float* vocalMono,
                 float* synthLeft, float* synthRight,
                 int32_t frames,
                 const ModulationFrame& control) noexcept;

    int32_t latencySamples() const noexcept { return 0; }
    int32_t activeVoiceCount() const noexcept;
};

} // namespace dsp::m5
```

---

### 2.4 `BreathGrooveAndGlue` — пульсация без ударных и нелинейная склейка

Модуль объединяет три связанные функции, но имеет один предвыделенный state и один `prepare()`.

#### 2.4.1 Inverse Sidechain — «эффект мехов»

Обычный sidechain прижимает музыку под вокал и даёт «качание», которое быстро надоедает. M5 использует мягкую инверсную огибающую:

- Из вокала считается RMS/peak-огибающая с attack 10–20 мс и release 120–250 мс.
- Огибающая управляет **громкостью** и **срезом фильтра** синтезатора:
  - на пике фразы синтезатор мягко отступает на `0…-2.5 dB` и чуть темнеет (или, в режиме `Bellows`, наоборот, приоткрывается — polarity переключается);
  - в паузе возвращается к исходному уровню и открывается.
- Это не компрессор с жёстким threshold: используется soft-knee кривая и глубина не более 2.5 dB, поэтому нет «pumping» и провалов аккомпанемента.
- Сглаживание параметров — 20–50 мс; для фильтра — state-variable/one-pole с плавным cutoff.

#### 2.4.2 Binaural / Harmonic Tremolo

Лёгкая стереомодуляция без ударных:

- **Rate:** либо BPM-синхронизация (`rateHz = bpm/60 × division`, например 1/8 = 2×, 1/8T = 3×), либо частота вибрато вокала `vibratoRateHz` (4–7 Гц) с fallback на BPM.
- **Stereo phase:** 0°, 90° или 180° между L/R; по умолчанию 90° — ширина без явного «качания» в моно.
- **Depth:** 0–100%, но фактическая амплитуда громкости ограничена `±1.5 dB`.
- **Micro-detune (опционально):** дробная задержка на одном канале модулируется на `0.05–0.2 мс` (не более ≈4 ¢ пикового отклонения), с кубической интерполяцией. Это даёт лёгкий хорус/бинауральный объём, не превращаясь в «detune-эффект».
- LFO фаза непрерывна; при смене rate phase не сбрасывается в ноль, а плавно догоняет новую частоту.
- При `vibratoRateHz` с низким confidence используется BPM-синхронизация; переключение — crossfade 100 мс.

#### 2.4.3 Shared Non-Linear Glue

Финальная склейка вокала и клавиш на мастер-шине:

- Одна общая нелинейность на сумме `vocal + synth + returns`, не на каждой дорожке.
- Кривая — мягкий `tanh` с асимметричным bias (ламповый чётный гармонический окрас):

$$ y = \frac{\tanh(kx + b) - \tanh(b)}{1 - \tanh(b)} $$

где `k` — drive, `b` — bias (`0…0.3`). Вычитание `tanh(b)` убирает DC; после нелинейности стоит DC blocker 20 Гц.
- **2× oversampling** обязательно для защиты от алиасинга: preallocated polyphase half-band FIR (63 taps, stopband ≤ -90 дБ), upsample → nonlinearity → downsample. Latency half-band учитывается в `latencySamples()` и PDC.
- Dry/wet — equal-power; bypass выравнивается по задержке.
- Выход ограничен мягким пределом `±0.99`; мастер-limiter M3 стоит **после** glue.

#### 2.4.4 API

```cpp
// core-dsp/include/dsp/BreathGrooveAndGlue.h
namespace dsp::m5 {

struct BreathGrooveConfig {
    int32_t sampleRate = 48000;
    float attackMs = 15.0f;
    float releaseMs = 180.0f;
    float maxDuckDb = 2.5f;             // 0..2.5
    float filterMinHz = 800.0f;
    float filterMaxHz = 12000.0f;
    float filterDepth = 0.35f;          // 0..1
    bool bellowsPolarity = false;
    float tremoloDepth = 0.35f;         // 0..1
    float tremoloRateHz = 0.0f;         // 0 = BPM sync
    int32_t tremoloDivision = 2;        // 1/8 = 2
    float stereoPhaseDeg = 90.0f;
    float microDetuneMs = 0.10f;        // 0..0.2
};

struct GlueConfig {
    int32_t sampleRate = 48000;
    float driveDb = 6.0f;               // 0..12
    float bias = 0.08f;                 // 0..0.3
    float mix = 1.0f;                   // 0..1
    bool oversample2x = true;
};

class BreathGrooveAndGlue {
public:
    BreathGrooveAndGlue(const BreathGrooveConfig& breath,
                        const GlueConfig& glue);
    ~BreathGrooveAndGlue();

    void prepare(int32_t maxBlockFrames);
    void setConfig(const BreathGrooveConfig& breath,
                   const GlueConfig& glue);
    void reset() noexcept;

    // Real-time: модуляция synth-шины огибающей вокала.
    void processSynth(const float* vocalMono,
                      float* synthLeft, float* synthRight,
                      int32_t frames,
                      const ModulationFrame& control) noexcept;

    // Real-time: glue на master-шине (vocal + synth + returns).
    void processGlue(float* masterLeft, float* masterRight,
                     int32_t frames) noexcept;

    int32_t latencySamples() const noexcept;  // half-band group delay
    float currentDuckDb() const noexcept;
    float currentTremoloHz() const noexcept;
};

} // namespace dsp::m5
```

---

### 2.5 `GhostHarmony` — призрачная гармония для аранжировки и развития слуха

#### 2.5.1 Идея

`GhostHarmony` добавляет очень тихий гармонический отзвук (терцию или сексту) к вокалу, согласованный с басовой нотой клавиш. Это не полноценный второй голос и не «авто-гармония»: уровень `-24…-30 дБ`, мягкий LPF и плавный гейт на тянущихся нотах. Слушатель ощущает гармоническую перспективу, но не слышит явного дубля.

#### 2.5.2 Выбор интервала

Входы:

- `bassMidiNote` — текущая басовая нота клавиш (из `ActiveNote`, приоритет — самая низкая активная нота);
- `vocalMidiNote`, `vocalCents`, `confidence` — из M4 `PitchTracker`;
- опционально `keyRoot`/`scale` (major/minor) из проекта.

Кандидаты — интервалы **выше вокала**: малая терция (+3), большая терция (+4), малая секста (+8), большая секста (+9). Для каждого кандидата считается score:

1. **Консонанс с басом:** интервал между кандидатом и басом не должен образовывать малую секунду/тритон/большую септиму; терции и сексты получают максимальный вес.
2. **Диатоника:** если тональность известна, нота в гамме получает `+2`, вне гаммы — `-3`.
3. **Предпочтение терции:** терция выше сексты по весу (1.2 vs 1.0), чтобы отзвук был деликатным.
4. **Избегание дубля:** если кандидат совпадает по классу с басом или квинтой, штраф `-1`.
5. **Диапазон:** итоговая нота в `C3…C6`; иначе переносится на октаву.

Выбирается максимальный score; при равенстве — более низкий интервал. Гистерезис: предыдущий кандидат удерживается, пока его score не хуже лучшего более чем на 0.5, и пока не сменилась нота вокала/баса. Это предотвращает «дрожание» гармонии на границах нот.

Если:
- `confidence < 0.8`;
- длительность текущей ноты < `minSustainMs` (150 мс);
- бас и вокал образуют явный хроматический конфликт (малая секунда/тритон) и тональность неизвестна;

гейт `GhostHarmony` закрывается. По умолчанию модуль **консервативен**: лучше промолчать, чем добавить неверную ноту.

#### 2.5.3 Генерация отзвука

Вместо агрессивного pitch-shift вокала (который на +9 полутонов даёт артефакты) используется **phase-continuous additive voice**:

- Частота: `f_ghost = f_vocal × 2^(interval/12)`; в режиме Just Intonation — точное отношение (`6/5`, `5/4`, `8/5`, `5/3`).
- Тембр: 1-я гармоника 1.0, 2-я 0.35, 3-я 0.15; уровни фиксированы, чтобы отзвук не был «синтетическим синусом».
- Лёгкое вибрато копируется с вокала (глубина 3–8 ¢) или добавляется фиксированное 5 Гц/±4 ¢; параметр сглаживается.
- **Мягкий LPF** 2.5–4 кГц (12 дБ/окт) и HPF 180–250 Гц; никаких резких формант.
- Амплитудный гейт: `attack 150 мс`, `release 400–800 мс`, порог по огибающей вокала, гистерезис. Гейт открывается только после `minSustainMs` устойчивой ноты; на быстрых пассажах и согласных отзвук не появляется.
- При смене интервала — crossfade 30–50 мс между старым и новым генератором; фаза нового голоса стартует с текущей фазы, чтобы не было щелчка.
- Панорама: центр (или ±5% для ширины); уровень `-24…-30 дБ` (по умолчанию `-27 дБ`).

#### 2.5.4 API

```cpp
// core-dsp/include/dsp/GhostHarmony.h
namespace dsp::m5 {

struct GhostHarmonyConfig {
    int32_t sampleRate = 48000;
    float levelDb = -27.0f;             // -30..-24
    float lpfHz = 3000.0f;              // 2500..4000
    float hpfHz = 220.0f;               // 180..250
    int32_t minSustainMs = 150;
    float gateAttackMs = 150.0f;
    float gateReleaseMs = 600.0f;
    float crossfadeMs = 40.0f;
    float vibratoDepthCents = 5.0f;
    bool justIntonation = false;         // отсутствие поля в legacy-настройках означает ET
    bool allowSixths = true;
};

class GhostHarmony {
public:
    explicit GhostHarmony(const GhostHarmonyConfig& cfg);
    ~GhostHarmony();

    void prepare(int32_t maxBlockFrames);
    void setConfig(const GhostHarmonyConfig& cfg);
    void reset() noexcept;

    // Real-time: vocal → ghost return в master L/R.
    void process(const float* vocalMono,
                 float* masterLeft, float* masterRight,
                 int32_t frames,
                 const ModulationFrame& control) noexcept;

    int32_t latencySamples() const noexcept { return 0; }
    int8_t currentGhostMidiNote() const noexcept;  // для UI/диагностики
    bool gateOpen() const noexcept;
};

} // namespace dsp::m5
```

---

### 2.6 `KeysTailReturn` — отдельный хвост реверба клавиш с микротюнингом

#### 2.6.1 Идея

Прямая нота клавиш и её поздний реверб играют разные роли: атака держит строй и является опорой, а хвост может следовать за голосом. Поэтому хвост клавиш отделяется от общего реверба и обрабатывается **после** ревербератора собственным экземпляром `VoiceMasterMicroTuner`.

```text
Keys bus ──┬──────────────────────────────▶ dry в микс
           └─▶ send ─▶ reverb ─▶ tail EQ ─▶ VoiceMasterMicroTuner ─▶ tail return в микс
```

#### 2.6.2 Что именно обрабатывается

- **Вход:** только wet-сигнал клавиш (после ревербератора, до суммирования с вокальным wet). Dry-сигнал клавиш не затрагивается.
- **Настройка:** отдельный `MicroTunerConfig` — собственные `followAmount01`, `maxShiftCents`, `slewCentsPerSec`, `medianWindow`.
- **Удержание:** при `voiced == false`, низком `confidence` или паузе хвост удерживает последний валидный центр `holdMs` (по умолчанию 400 мс), затем плавно возвращается к `0 ¢` по мере затухания.
- **Смена баса:** если `bassMidiNote` сменился, старый хвост гасится за `releaseMs` (по умолчанию 120 мс), чтобы он не «переобувался» под новый аккорд.
- **Анализ:** тот же `ModulationFrame`, что и для §2.1; отдельного анализа модуль не запускает.

#### 2.6.3 API

```cpp
// core-dsp/include/dsp/KeysTailReturn.h
namespace dsp::m5 {

struct KeysTailReturnConfig {
    bool enabled = false;
    MicroTunerConfig tuner{};          // followAmount01, maxShiftCents, slew…
    float returnLevelDb = -6.0f;       // -24..0
    float tailHpfHz = 250.0f;          // 120..500
    float tailLpfHz = 6000.0f;         // 3000..12000
    int32_t holdMs = 400;              // 100..1500
    float releaseMs = 120.0f;          // 30..400
};

class KeysTailReturn {
public:
    explicit KeysTailReturn(const KeysTailReturnConfig& cfg);
    void prepare(int32_t maxBlockFrames);
    void setConfig(const KeysTailReturnConfig& cfg);  // control thread, snapshot
    void reset() noexcept;

    // Real-time: tailLeft/Right — wet-сигнал клавиш на месте (in-place).
    void process(float* tailLeft, float* tailRight, int32_t frames,
                 const ModulationFrame& control) noexcept;

    int32_t latencySamples() const noexcept;   // 0 при followAmount01 == 0
    float currentShiftCents() const noexcept;
    bool holding() const noexcept;             // удержание центра в паузе
};

} // namespace dsp::m5
```

#### 2.6.4 Задержка

Хвост — параллельный возврат, поэтому его задержка не влияет на выравнивание сухих дорожек: PDC не требуется. При `followAmount01 = 0` модуль не вносит задержки вовсе.

---

### 2.7 `VoiceProfile` и роли клипов клавиш — данные без DSP

Раздел не добавляет обработки. Он описывает, какие данные нужны пресету, чтобы «пресет по моему голосу» был простым в использовании.

#### 2.7.1 Профиль голоса

Профиль — измерение одного тембра: `chest` (грудной) или `falsetto`. Источник данных — уже существующий офлайн-анализатор `dsp::VoiceAnalyzer` (Spec 014): он отдаёт `formants`, флаги `boom/resonance/sibilance` и стартовые полосы `dynamicBands`, `staticCarveBands`, `sidechainBands`. M5 не дублирует анализ, а сохраняет его результат в пресете.

```cpp
struct VoiceProfile {
    uint8_t profileId = 0;          // 0 = chest, 1 = falsetto
    char name[32] = {};             // «Грудной», «Фальцет»
    uint8_t formantCount = 0;       // 0..3
    float formantsHz[3] = {};
    bool boom = false;
    bool resonance = false;
    bool sibilance = false;
    // Стартовые полосы из анализатора; пользователь может их поправить.
    uint8_t vocalBandCount = 0;     // 0..3
    DynamicBandConfig vocalBands[3]{};
    uint8_t keysBandCount = 0;      // 0..3
    SidechainBandConfig keysBands[3]{};
};
```

Правила:

- Профиль создаётся **только** из клипа, выбранного пользователем. Для калибровки нужен отдельный дубль с протяжными гласными; «первый клип дорожки» как источник не подходит.
- В пресете хранится не больше двух профилей. Активный выбирается вручную по секциям или автоматически по `register01` (§2.2.2) с гистерезисом 150 мс.
- Если профиль не задан, используются полосы factory-пресета как есть.
- `presetOrigin: measured` (§5.4) означает, что полосы взяты из анализатора и ещё не правились пользователем.

#### 2.7.2 Роли клипов клавиш

Дорожка клавиш остаётся одна, но у клипа появляется флаг роли:

| Роль | Что это | Как обрабатывается |
|---|---|---|
| `bass` | басовая нота в сильную долю | вырезы и приглушение под голос не применяются; микротюнинг — с `followAmount01` профиля |
| `riff` | арпеджио, рифф, мелодия, квинты | полные вырезы и приглушение под голос; в паузе возврат к полному спектру |

Правила:

- Роль задаётся на клипе (`Split` + переключатель в инспекторе клипа). Значение по умолчанию — `riff`.
- Это **данные проекта** (clip metadata), а не DSP-параметр: они читаются на границе блока и не требуют перезапуска движка.
- Если роли не размечены, поведение совпадает с M4 §3.2: вся шина клавиш обрабатывается одинаково.
- Если роли размечены, клавиши делятся на две подшины: `bass` и `riff`. Шаги 1–4 цепочки (§3.3) применяются к подшине `riff`; подшина `bass` проходит только микротюнинг.

---

## 3. Cross-track modulation внутри одного аудио-тика

### 3.1 `ModulationFrame`

Все управляющие данные — фиксированная POD-структура, trivially copyable, без указателей и динамических контейнеров:

```cpp
// core-dsp/include/dsp/M5Control.h
namespace dsp::m5 {

struct VocalTone {
    bool voiced = false;
    float f0Hz = 0.0f;
    uint8_t midiNote = 0;
    float centsDeviation = 0.0f;   // -50..+50 относительно ближайшей ET-ноты
    float confidence = 0.0f;
    int64_t frameIndex = 0;        // центр окна анализа
};

struct TimbralFeatures {
    bool voiced = false;
    float register01 = 0.0f;
    float brightness01 = 0.0f;
    float breathiness01 = 0.0f;
    float confidence = 0.0f;
    int64_t frameIndex = 0;
};

struct ActiveNote {
    uint8_t midiNote = 0;
    uint8_t velocity = 0;
    int64_t startFrame = 0;
    int64_t endFrame = 0;
};

struct ModulationFrame {
    int64_t frameIndex = 0;
    VocalTone vocal{};
    TimbralFeatures timbre{};

    float vocalEnvelope = 0.0f;      // 0..1, RMS/peak
    float vocalRmsDb = -120.0f;
    float spectralCentroidHz = 0.0f;
    float spectralFlatness = 0.0f;
    float hnrDb = 0.0f;

    uint8_t bassMidiNote = 0;
    uint8_t activeNoteCount = 0;
    ActiveNote activeNotes[8]{};

    float bpm = 120.0f;
    float beatPhase = 0.0f;
    float vibratoRateHz = 0.0f;

    uint8_t keyRoot = 0;             // 0 = C
    uint8_t scale = 0;               // 0 = unknown, 1 = major, 2 = minor
    uint32_t validFlags = 0;         // pitch/timbre/notes/tempo/key
};

} // namespace dsp::m5
```

`validFlags` позволяет модулям отличить «честный ноль» от отсутствующих данных. Например, `TimbralMirror` при отсутствии `timbre` плавно уходит в нейтральный баланс, а `GhostHarmony` закрывает гейт.

### 3.2 Путь данных

```text
Vocal playback buffer
        │
        ├──▶ analysis tap (pre-M5, post-M4) ──▶ PitchTracker / FftAnalyzer
        │                                            │
        │                                            ▼
        │                                   ModulationFrame @ hop 512
        │                                            │
        │                                   SpscRingBuffer<ModulationFrame>
        │                                            │
        ▼                                            ▼
Oboe output callback ──▶ M5Chain::process(vocal, synth, master, control)
```

- Analysis worker пишет `ModulationFrame` в `SpscRingBuffer` (capacity 64–128, power-of-two) и никогда не блокирует audio thread.
- Audio thread в начале блока вычитывает все доступные кадры, оставляет самый свежий и проверяет возраст:
  - возраст ≤ 100 мс — использовать;
  - 100–250 мс — плавно снижать `confidence`/веса;
  - > 250 мс — нейтральные значения, модули не «залипают» на устаревшей ноте.
- `frameIndex` используется для выбора кадра, ближайшего к текущей позиции с учётом `controlLatencyFrames`. Если свежий кадр ещё не пришёл, сохраняется предыдущий (hold), а не экстраполируется питч.
- Никаких обращений к `PitchTracker`/`FftAnalyzer` из `process()`.

### 3.3 Порядок обработки `M5Chain`

```cpp
class M5Chain {
public:
    void prepare(int32_t maxBlockFrames);
    void setConfig(const M5Config& cfg);
    void reset() noexcept;

    void process(const float* vocalMono,
                 float* synthLeft, float* synthRight,
                 float* masterLeft, float* masterRight,
                 int32_t frames,
                 const ModulationFrame& control) noexcept;
};
```

Внутри одного вызова:

1. `TimbralMirror` — EQ синтезатора по регистру вокала.
2. `VoiceMasterMicroTuner` — микро-сдвиг синтезатора к центру вокала.
3. `SympatheticResonator` — vocal → wet return в синтезатор.
4. `BreathGrooveAndGlue::processSynth` — inverse sidechain + tremolo на синтезаторе.
5. `KeysTailReturn` — микротюнинг хвоста реверба клавиш (параллельный возврат, §2.6).
6. `GhostHarmony` — vocal → ghost return в мастер.
7. `BreathGrooveAndGlue::processGlue` — общая нелинейность на сумме.

Порядок фиксирован: EQ → pitch → resonance → breath/tremolo → tail → ghost → glue. Менять его можно только вместе с тестами на суммарный тембр и стабильность.

Если у клипов клавиш заданы роли (§2.7.2), шаги 1–4 применяются к подшине `riff`, а подшина `bass` проходит только шаг 2 со своим `followAmount01`. Шаг 5 обрабатывает хвост обеих подшин, но с разными настройками.

### 3.4 Отсутствие блокировок и обратных связей

- Вокальный анализ берётся **до** M5-модулей; выходы резонатора и ghost не попадают обратно в вокальный tap. Это исключает цикл «вокал → модуляция → вокал → модуляция».
- `SympatheticResonator` и `GhostHarmony` — параллельные returns; их выходы суммируются в synth/master, но не влияют на вход анализа.
- Все модули получают `const ModulationFrame&`; они не мутируют общий кадр. Внутренние состояния модулей независимы.
- Parameter snapshot применяется на границе блока; во время `process()` конфиг не читается из изменяемой структуры.

### 3.5 Задержка и PDC

| Модуль | Задержка | Компенсация |
|---|---:|---|
| `TimbralMirror` | 0 (biquad) | не требуется |
| `VoiceMasterMicroTuner` | `baseDelayMs` (≈20 мс) | `latencySamples()` → PDC |
| `SympatheticResonator` | 0 | не требуется |
| `BreathGrooveAndGlue` | half-band group delay (≈0.7 мс) | `latencySamples()` → PDC |
| `GhostHarmony` | 0 (additive oscillator) | не требуется |
| `KeysTailReturn` | 0 в dry; до `baseDelayMs` внутри хвоста | не требуется (параллельный возврат) |

`M5Chain::latencySamples()` возвращает максимум по параллельным путям; offline renderer и playback применяют одинаковое выравнивание, чтобы экспорт совпадал с real-time. При bypass задержка не исчезает мгновенно: PDC обновляется на границе блока, а crossfade маскирует переход.

---

## 4. UI/UX на планшете (Jetpack Compose)

### 4.1 Компактная студийная панель

Панель M5 — часть экрана Mixer/Studio, а не отдельный «волшебный экран». Эстетика — [Studio Minimalism](UI_DESIGN.md): фон `#121316`, поверхности `#1B1D22`/`#252830`, границы `#2E323C`, основной текст `#E8EAED`, вторичный `#8E94A0`. Акцентные цвета — только для функциональных состояний; M5 не вводит декоративных градиентов.

```text
┌──────────────────────────────────────────────────────────────────────┐
│  M5 · ADAPTIVE ACOUSTICS                              [ON]   [⋯]    │
├──────────────────────────────────────────────────────────────────────┤
│  FUSION ◀────────────────●──────────────────────────▶ FRICTION      │
│           0 ¢              +6 ¢                        +12 ¢          │
│                                                                      │
│  REGISTER   CHEST ██████████░░░░░░░░░░░░ FALSETTO                   │
│             A3 · 220 Hz · confidence 0.94                            │
│                                                                      │
│  [x] Sympathetic Resonance     Depth  -18 dB      Q 160              │
│  [x] Breath Groove             Depth  -1.5 dB     Sync 1/8           │
│  [x] Ghost Harmony             Level  -27 dB      m3 / M3 / m6       │
│  [x] Just Intonation                                                │
│                                                                      │
│  GLUE   Drive +6 dB    Bias 0.08    Mix 100%    2× OS               │
└──────────────────────────────────────────────────────────────────────┘
```

### 4.2 Элементы управления

| Элемент | Тип | Диапазон | По умолчанию | `testTag` |
|---|---|---|---:|---|
| Fusion ↔ Friction | slider с тиками 0/6/12 | `0…12 ¢` | `0 ¢` | `m5_fusion_friction` |
| Register balance | индикатор + текст | `Chest…Falsetto` | — | `m5_register_meter` |
| Sympathetic Resonance | switch + depth | `on/off`, `-24…-12 dB` | `on`, `-18 dB` | `m5_sympathetic` |
| Breath Groove | switch + depth | `on/off`, `0…2.5 dB` | `on`, `-1.5 dB` | `m5_breath_groove` |
| Ghost Harmony | switch + level | `on/off`, `-30…-24 dB` | `on`, `-27 dB` | `m5_ghost_harmony` |
| Just Intonation | switch | `on/off` | `off` | `m5_just_intonation` |
| Glue Drive | slider | `0…12 dB` | `+6 dB` | `m5_glue_drive` |
| Glue Mix | slider | `0…100%` | `100%` | `m5_glue_mix` |
| Save preset | button | — | — | `m5_save_preset` |
| Слежение голоса | slider | `0…100%` | `100%` | `m5_follow_amount` |
| Профиль голоса | segmented control | `Chest / Falsetto` | `Chest` | `m5_voice_profile` |
| Хвост клавиш | switch + level + follow | `on/off`, `-24…0 dB`, `0…100%` | `off` | `m5_keys_tail` |
| Мои пресеты | список + кнопки | — | — | `m5_user_presets` |

### 4.3 Поведение и доступность

- Слайдер Fusion ↔ Friction имеет «магнит» к 0, +6 и +12 ¢; значения отображаются моноширинным шрифтом (как dB/BPM в UI-системе).
- Индикатор регистра обновляется с частотой 30 Гц из `ModulationFrame`/snapshot, а не из audio callback. Показывать сглаженное значение и текущую ноту; при `confidence < 0.5` — приглушённый вид и подпись «—».
- Все переключатели M5 сохраняются в составной JSON-пресет (раздел 5) и восстанавливаются при загрузке проекта.
- Touch-target ≥ 48 dp; слайдеры не перекрываются с транспортом; панель не требует горизонтального скролла на 11–13" планшете в альбомной ориентации.
- Изменения параметров применяются с crossfade/сглаживанием; UI не отправляет параметры в audio thread напрямую, а публикует snapshot через control layer.

### 4.4 Диагностика

В панели (или в Audio Diagnostics) отображаются:

- текущий сдвиг `currentShiftCents` (например, `+7.8 ¢`);
- текущий регистр и confidence;
- активные голоса резонатора (`6/8`);
- текущий duck/tremolo rate;
- выбранный ghost-интервал (`m3`, `M3`, `m6`, `M6`) и нота;
- latency M5 и признак PDC.

Это помогает отличать «музыкальное поведение» от бага без прослушивания каждого параметра.

### 4.5 Простой режим и свои пресеты

**Простой режим** — вид панели M5 по умолчанию. В нём видны только пять ручек; остальные параметры скрыты в «Расширенно»:

| Ручка | Что делает | Диапазон |
|---|---|---|
| Слежение голоса | насколько клавиши подстраиваются по высоте | 0…100 % |
| Профиль голоса | какой тембр измеряли: грудной / фальцет | 2 значения |
| Бас | насколько басовая нота защищена от приглушения | 0…100 % |
| Рисунок | насколько арпеджио уступает под голосом | 0…100 % |
| Хвост клавиш | насколько хвост реверба следует за голосом | 0…100 % |

**Мои пресеты.** В диалоге `Стиль` рядом с factory-пресетами появляется список пользовательских пресетов и кнопки:

- `Сохранить как…` — M4/M5 и необязательные ролевые настройки M3 EQ и посылов сохраняются новым пресетом с именем. M6 относится к schema v6;
- `Переименовать`, `Удалить`;
- `Экспорт JSON` / `Импорт JSON` — перенос пресетов между устройствами;
- `Собрать по моему голосу` — создаёт пресет из результата `VoiceAnalyzer` (§2.7.1) для выбранного клипа.

Правила:

- имя пресета уникально в пределах списка;
- удаление применённого пресета переводит проект в «Без стиля»;
- импорт невалидного файла не меняет активное состояние движка (§5.2);
- проект хранит `presetId`, поэтому переименование пресета не ломает проект.

---

## 5. Составной JSON-пресет (schema v5)

### 5.1 Формат

M5 расширяет Author Style Preset из M4 (schema v4) объектом `adaptiveAcoustics`. Старые v4-пресеты загружаются с выключенными M5-модулями и значениями по умолчанию; неизвестные поля игнорируются с предупреждением, но не ломают валидные.

```json
{
  "schemaVersion": 5,
  "presetName": "Chest & Air",
  "author": "User Name",
  "description": "Минималистичный вокал с басом и квинтами; тёплая склейка без ударных",
  "createdAt": "2026-12-03T12:00:00Z",
  "style": {
    "vocalDynamicEq": { "bands": [] },
    "synthUnmasking": { "mode": "sidechain_dynamic", "bands": [] },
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
    },
    "adaptiveAcoustics": {
      "enabled": true,
      "microTuner": {
        "enabled": true,
        "followAmount01": 1.0,
        "fusionFrictionCents": 8.0,
        "maxShiftCents": 50.0,
        "slewCentsPerSec": 40.0,
        "justIntonation": false,
        "jiScope": "track_global"
      },
      "timbralMirror": {
        "enabled": true,
        "deepLowMaxDb": 3.0,
        "airMaxDb": 2.5,
        "lowerMidMaxCutDb": 3.5,
        "articulationMaxDb": 2.0,
        "smoothingMs": 15
      },
      "sympatheticResonator": {
        "enabled": true,
        "maxVoices": 8,
        "mode": "modal_biquad",
        "q": 160,
        "wetGainDb": -18.0
      },
      "breathGroove": {
        "enabled": true,
        "maxDuckDb": 1.5,
        "bellowsPolarity": false,
        "tremoloDepth": 0.35,
        "tremoloDivision": 2,
        "stereoPhaseDeg": 90,
        "microDetuneMs": 0.10
      },
      "glue": {
        "enabled": true,
        "driveDb": 6.0,
        "bias": 0.08,
        "mix": 1.0,
        "oversample2x": true
      },
      "ghostHarmony": {
        "enabled": true,
        "levelDb": -27.0,
        "lpfHz": 3000.0,
        "minSustainMs": 150,
        "justIntonation": true,
        "allowSixths": true
      }
    },
    "voiceProfile": {
      "active": "chest",
      "profiles": [
        {
          "id": "chest",
          "name": "Грудной",
          "formantsHz": [720, 1240, 2650],
          "boom": true,
          "resonance": false,
          "sibilance": true,
          "vocalBands": [],
          "keysBands": [],
          "measuredFromClipId": "clip-1"
        }
      ]
    },
    "keysRoles": {
      "enabled": true,
      "bassProtect01": 1.0,
      "riffMaxCutDb": 6.0,
      "riffDuckDb": 2.0,
      "defaultRole": "riff"
    },
    "keysTailReturn": {
      "enabled": true,
      "followAmount01": 0.8,
      "maxShiftCents": 30.0,
      "holdMs": 400,
      "returnLevelDb": -6.0
    },
    "presetOrigin": "measured"
  }
}
```

### 5.2 Валидация

- `schemaVersion` — целое; v5 обязателен для `adaptiveAcoustics`; v4 мигрируется с `enabled: false`.
- `followAmount01` — `0…1`; `fusionFrictionCents` — `0…12`; `maxShiftCents` — `0…50`; `levelDb` — `-30…-24`.
- `voiceProfile.profiles` — не более двух профилей с разными `id`; `formantsHz` — 0…3 значений в диапазоне `200…4000 Гц`; `active` — один из `id`.
- `keysRoles`: `bassProtect01` — `0…1`; `riffMaxCutDb` — `0…12`; `riffDuckDb` — `0…6`; `defaultRole` — `bass|riff`.
- `keysTailReturn`: `followAmount01` — `0…1`; `maxShiftCents` — `0…50`; `holdMs` — `100…1500`; `returnLevelDb` — `-24…0`.
- `presetOrigin` — `factory|user|measured`.
- `maxVoices` — `4…8`; `q` — `80…300`; `driveDb` — `0…12`; `bias` — `0…0.3`; `mix` — `0…1`.
- `tremoloDivision` — из фиксированного набора музыкальных делений; `stereoPhaseDeg` — `0/90/180`.
- Невалидный M5-объект отклоняется целиком (или заменяется дефолтным с явным предупреждением), но не оставляет chain в частично обновлённом состоянии.
- Пресет не содержит аудиоданных и ссылок на абсолютные пути.

### 5.3 Factory presets

| Название | Fusion/Friction | Timbral Mirror | Ghost Harmony | Сценарий |
|---|---:|---|---|---|
| **Chest & Felt** (`chest_felt`, base `dry_punchy`) | `+4 ¢` | `lowerMid=3.5 dB`, `articulation=2 dB` | m3 (`{3}`), `-30 dB` | тёплый низкий вокал с басом |
| **Falsetto Air** (`falsetto_air`, base `intimate_vocal`) | `+8 ¢` | `deepLow=3 dB`, `air=2.5 dB` | M3 (`{4}`), `-28 dB` | лёгкий верхний вокал |
| **Ghost Duet** (`ghost_duet`, base `vintage_warmth`) | `+10 ¢` | нейтральный: все четыре authored maxima `0 dB` | m6/M6 (`{8,9}`), `-27 dB` | развитие слуха, «второй голос» |
| **Bellows Room** (`bellows_room`, base `wide_ambient`) | `+6 ¢` | `air=2.5 dB` | выключен | дыхание аккомпанемента без гармонии |

### 5.4 Пользовательские пресеты: хранение и происхождение

- Существующие четыре factory v4-пресета остаются в `app/src/main/assets/presets/style/*.json` неизменными; четыре v5 recipe assets добавлены отдельными IDs.
- Пользовательские пресеты хранятся в `filesDir/presets/style/<presetId>.json`; `presetId` — стабильный идентификатор, имя может меняться.
- Проект хранит `presetId` применённого пресета (не только имя), поэтому переименование пресета не ломает проект.
- `presetOrigin: measured` означает, что полосы созданы из `VoiceAnalyzer` и пользователь их ещё не правил. После первой правки происхождение становится `user`.
- Экспорт/импорт — обычный JSON-файл; импорт проходит ту же валидацию, что и factory-пресет, и при ошибке не меняет активное состояние движка.
- Пресет по-прежнему не содержит аудиоданных и абсолютных путей.

---

## 6. Definition of Done (DoD) для M5

### 6.1 `VoiceMasterMicroTuner`

- [ ] Оценка центра устойчива к вибрато 5.5 Гц / ±30 ¢: отклонение оценённого центра от истинного ≤ 1.5 ¢.
- [ ] Портаменто 200 ¢ за 120–150 мс игнорируется: выходной сдвиг во время слайда меняется не более чем на 5 ¢; после стабилизации новой ноты — догоняет за ≤ 400 мс.
- [ ] Статический сдвиг `+10 ¢` на синусах 110/220/440/880 Гц измеряется с точностью ≤ 0.5 ¢ (FFT/zero-crossing + parabolic interpolation).
- [ ] Диапазон `±50 ¢` соблюдается; `fusionFrictionCents` 0/6/12 даёт ожидаемые биения и не превышает clamp.
- [ ] Двухголовая линия задержки не даёт слышимых щелчков: crossfade-артефакты ≤ -80 dBFS; атака пианино не размазывается (transient hold работает).
- [ ] Just Intonation: квинта `3/2` = 701.96 ¢, большая терция `5/4` = 386.31 ¢, малая терция `6/5` = 315.64 ¢ с точностью ≤ 0.2 ¢ в режиме `NoteEvent`.
- [ ] `process()` не аллоцирует, не блокирует, не вызывает FFT; latency соответствует `baseDelayMs` и компенсируется PDC.

### 6.2 `TimbralMirror`

- [ ] Переход регистра `0 → 1` и `1 → 0` не даёт кликов: максимальный sample-to-sample скачок ниже порога -60 dBFS; параметры достигают 95% за 15–30 мс.
- [ ] Фальцет: low shelf +3 dB на 100 Гц и air +2.5 dB на 7.5 кГц (в пределах ±0.5 dB от расчётной АЧХ).
- [ ] Грудной низ: lower-mid -3.5 dB на 320 Гц и articulation +2 dB на 2.2 кГц (в пределах ±0.5 dB).
- [ ] При `confidence < 0.5` модуль плавно уходит в нейтральный баланс, без резкого bypass.
- [ ] Bypass бит-прозрачен (в пределах -120 dBFS); включение/выключение — crossfade.
- [ ] `process()` не аллоцирует и не блокирует; коэффициенты не пересчитываются в audio thread.

### 6.3 `SympatheticResonator`

- [ ] Резонансный пик попадает в настроенную ноту с точностью ≤ 1%; добротность Q в пределах ±10% от заданной.
- [ ] Избирательность: сигнал на частоте соседней ноты (полутон) подавляется ≥ 20 dB относительно резонансного пика.
- [ ] Затухание при note-off соответствует `releaseMs` (±20%); хвост не «звенит» бесконечно.
- [ ] Банк 4–8 голосов стабилен: нет NaN/Inf, нет накопления энергии, нет обратной связи в вокал.
- [ ] Перестройка на новый аккорд без щелчков; старый голос затухает, новый открывается crossfade.
- [ ] `process()` не аллоцирует; максимум голосов фиксирован; latency = 0.

### 6.4 `BreathGrooveAndGlue`

- [ ] Inverse sidechain: при подаче вокала synth gain снижается на заданную глубину (0…2.5 dB), в паузе возвращается; ошибка глубины ≤ 0.25 dB.
- [ ] Tremolo: BPM-синхронизация укладывается в ≤ 0.1% по частоте; L/R phase 0/90/180 соблюдается; при смене rate нет щелчка.
- [ ] Micro-detune ≤ 4 ¢ пикового отклонения; при depth 0 — бит-прозрачный путь.
- [ ] Glue: THD соответствует кривой `tanh` с bias в пределах ±10% на тестовых уровнях; DC на выходе ≤ -80 dBFS.
- [ ] 2× oversampling: алиасинг-продукты ≤ -80 dBFS на номинальном уровне (-12 dBFS, 1 кГц) и ≤ -60 dBFS на максимальном drive; half-band latency компенсируется.
- [ ] Выход не превышает ±0.99; нет NaN/Inf; `process()` не аллоцирует.

### 6.5 `GhostHarmony`

- [ ] Выбор интервала детерминирован и стабилен: одинаковый вход → одинаковый `currentGhostMidiNote`; гистерезис не даёт «дрожания» на границах.
- [ ] Уровень отзвука `-24…-30 дБ` (по умолчанию -27 дБ), LPF 2.5–4 кГц даёт ≥ 12 dB/окт спад выше cutoff.
- [ ] Гейт: нота короче 150 мс не даёт отзвука; на тянущейся ноте — плавный fade in/out без щелчков.
- [ ] При `confidence < 0.8`, хроматическом конфликте без тональности или отсутствии баса гейт закрыт.
- [ ] Just Intonation: интервалы `6/5`, `5/4`, `8/5`, `5/3` воспроизводятся с точностью ≤ 0.2 ¢; при выключенном JI — равномерная темперация.
- [ ] `process()` не аллоцирует; latency = 0; additive voice не даёт alias выше -80 dBFS на номинальном уровне.

### 6.6 Общие критерии и приёмка

- [ ] Все пять модулей живут в `core-dsp`, собираются на Linux x86_64 с `-Wall -Wextra -Wpedantic -Werror`, не включают Android SDK/Oboe/JNI.
- [ ] 100% математических функций и расчётных ветвей M5 покрыты детерминированными GoogleTest; coverage report (gcov/llvm-cov) не имеет непокрытых math-ветвей, кроме документированных платформенных guard'ов.
- [ ] GoogleTest/CTest: полный набор M5 зелёный; тесты используют reference-векторы, а не только «не упало».
- [ ] ASan/UBSan и TSan: полный прогон M5-тестов зелёный; ни одного отчёта sanitizer.
- [ ] Real-time review: в `process()` нет аллокаций, мьютексов, I/O, JNI, исключений и неограниченных циклов; проверка подтверждена инструментами/ревью.
- [ ] HIL на Xiaomi Pad 7 + Focusrite Scarlett Solo 3rd Gen: 48 кГц, buffer 256 frames, 30 минут непрерывного воспроизведения с включёнными всеми пятью модулями — **0 xruns/underruns**, CPU headroom ≥ 30%.
- [ ] Стресс 48 кГц / 128 frames (10 минут) не даёт xruns; при нехватке CPU модули деградируют предсказуемо (bypass/disable), а не ломают поток.
- [ ] HIL-прослушивание: вокал от грудных низов до фальцета не «утолщается» и не теряет разборчивость; клавиши дышат, но не качаются; ghost-гармония не создаёт ощущения фальшивой ноты.
- [ ] JSON-пресет v5 сохраняется/загружается, проходит range/schema validation, мигрирует v4 → v5; невалидный пресет не меняет активный engine state.
- [ ] Offline render с M5 совпадает с real-time по уровням/задержке в пределах допусков; PDC применяется одинаково.
- [ ] Compose-панель M5 проходит L4: альбомная вёрстка, touch-target ≥ 48 dp, состояния confidence/low-signal, сохранение/восстановление пресета.

### 6.7 Профиль голоса, роли клавиш, хвост и свои пресеты

- [ ] `followAmount01 = 0` даёт бит-прозрачный тракт и `latencySamples() == 0`; `followAmount01 = 1` воспроизводит поведение §2.1.2.
- [ ] `KeysTailReturn`: на устойчивой ноте хвост следует за центром голоса с точностью ≤ 0.5 ¢; в паузе удерживает центр `holdMs` и возвращается к `0 ¢` без ступеньки; при смене `bassMidiNote` старый хвост гасится за `releaseMs` (±20 %).
- [ ] `KeysTailReturn` не меняет dry-сигнал клавиш и не влияет на PDC сухих дорожек.
- [ ] Роли клипов: клип `bass` не получает вырезов и приглушения под голос, клип `riff` получает полные; при отсутствии разметки поведение совпадает с M4 §3.2.
- [ ] Профиль голоса: `VoiceProfile` собирается из `VoiceAnalyzer` для выбранного клипа; два профиля в одном пресете не конфликтуют; автоматический выбор по `register01` не «дребезжит» на границе (гистерезис 150 мс).
- [ ] Пользовательский пресет: `Сохранить как…` → `Переименовать` → `Экспорт` → `Импорт` → round-trip без потери полей; невалидный импорт не меняет активный engine state; удаление применённого пресета переводит проект в «Без стиля».
- [ ] Проект хранит `presetId`; переименование пресета не ломает проект.
- [ ] **Экспорт:** применённые настройки пресета M5 полностью учитываются при рендере; Live и Export совпадают в пределах допусков. Для M6 действуют отдельные требования FR-M6-06.

---

## 7. Зависимости и последовательность реализации

| Порядок | Компонент | Зависит от | Примечание |
|---:|---|---|---|
| 1 | `M5Control.h` / `ModulationFrame` / SPSC-шина | M4 `PitchTracker`, `FftAnalyzer`, `SpscRingBuffer` | Сначала фиксируем контракт управления |
| 2 | `FractionalDelayLine` + Hermite interpolation | — | Общий примитив для microtuner/tremolo |
| 3 | `VoiceMasterMicroTuner` | п.1–2 | Ядро интонационной связи |
| 4 | `TimbralMirror` | п.1, M3 `Biquad` | EQ с плавной модуляцией |
| 5 | `SympatheticResonator` | п.1, M3 filter primitives | Банк резонаторов, active notes |
| 6 | `BreathGrooveAndGlue` | п.1, envelope follower, half-band FIR | Модуляция + 2× OS glue |
| 7 | `GhostHarmony` | п.1, `PitchTracker`/`TempoGrid` | Additive ghost + JI |
| 8 | `M5Chain` + PDC | п.3–7 | Единый порядок обработки |
| 9 | Compose-панель + JSON schema v5 | п.8, Domain/State | UI и пресеты |
| 10 | HIL + performance tuning | всё выше | Xiaomi Pad 7 + Scarlett Solo |
| 11 | `VoiceProfile` + роли клипов клавиш (данные) | M4 `VoiceAnalyzer`, Spec 014 | Без DSP: хранение, применение, две подшины клавиш |
| 12 | `KeysTailReturn` | п.2–3, M3 reverb | Отдельный возврат хвоста клавиш |
| 13 | Пользовательские пресеты + простой режим UI | п.8–12 | JSON, список, экспорт/импорт, пять ручек |

M5 не начинается, пока M4 не стабилизировал `PitchTracker::Result` и `FftAnalyzer`-фичи: иначе контракт управления будет переписываться вместе с DSP.

---

## 8. Риски и митигации

| Риск | Вероятность | Влияние | Митигация |
|---|---|---|---|
| Медиана/ slew ошибаются на широком вибрато или придыхательном вокале | Средняя | Среднее | Confidence-гейт, median 9–15, deadband, HIL на реальном вокале; при сомнении — hold, а не рывок |
| Дробная линия задержки «жуёт» атаки пианино | Средняя | Высокое | Transient hold, crossfade 8 мс, time-domain Hermite без FFT; тест на атаках |
| Полифонический Just Intonation на смешанной аудиодорожке невозможен | Высокая | Среднее | Честно разделить `TrackGlobal` и `NoteEvent`; в UI не обещать понотную подстройку для аудио-трека |
| Резонаторы на высоком Q накапливают энергию/шумят | Средняя | Высокое | Q ≤ 300, r < 0.9995, wet limiter, DC blocker, maxVoices, тесты стабильности |
| GhostHarmony добавляет неверную ноту | Средняя | Высокое | Консервативный score, диатоника при известной тональности, гейт по confidence/длительности, уровень -27 dB |
| 2× oversampling + резонаторы не влезают в CPU на Pad 7 | Средняя | Высокое | Half-band 63 taps, maxVoices 8, профилирование; graceful bypass при перегрузке |
| Control latency 20–40 мс ощущается как «запаздывание» | Низкая | Среднее | Slow-модуляция и сглаживание; тест на фразировке; не использовать M5 для live-мониторинга |
| Задержка microtuner ломает фазовое совпадение с вокалом | Средняя | Среднее | PDC, одинаковый latency в offline/real-time, тест sum-совпадения |
| UI перегружен | Низкая | Среднее | Компактная панель, пресеты, скрытые advanced-параметры |
| Новичок путает `Fusion 0 ¢` с «выключено» | Высокая | Среднее | `followAmount01` в простом режиме (§2.1.7); подпись «0 % = выключено» |
| Разметка ролей клавиш забыта или сделана неверно | Среднее | Среднее | Роль по умолчанию `riff`; UI показывает, сколько клипов размечено |
| Хвост клавиш «переобувается» под новый аккорд | Средняя | Среднее | Гашение хвоста при смене `bassMidiNote`, `releaseMs`, тест на смене баса |
| Пользовательский пресет разошёлся с проектом | Низкая | Среднее | `presetId` в проекте, валидация при импорте, round-trip тесты |
| Профиль голоса измерен по «неправильному» клипу | Среднее | Среднее | Явный выбор клипа для калибровки, `measuredFromClipId` в пресете |

---

*Спецификация M5 v1.0 — 2026-12-03*
