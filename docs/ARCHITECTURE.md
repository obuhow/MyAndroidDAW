# Техническая архитектура

- **Статус:** целевая архитектура; текущий репозиторий содержит документацию и минимальный Linux CI scaffold `core-dsp`.
- **Продукт:** нативная Android DAW для Xiaomi Pad 7 (Android 14+) и Focusrite Scarlett Solo 3rd Gen.
- **Связанный документ:** [PRD](PRD.md)

## 1. Слои системы

```text
┌─────────────────────────────────────────────────────────────┐
│ 1. UI — Kotlin / Jetpack Compose (landscape)                 │
│    Transport · tracks · timeline Canvas · waveform · mixer  │
└──────────────────────────────┬──────────────────────────────┘
                               │ UI events / StateFlow
┌──────────────────────────────▼──────────────────────────────┐
│ 2. Domain / State — Kotlin                                   │
│    Project/Track/Clip · timeline/sample math · persistence  │
│    validation · use cases · audio-engine state               │
└──────────────────────────────┬──────────────────────────────┘
                               │ JNI control API (non-RT only)
┌──────────────────────────────▼──────────────────────────────┐
│ 3. JNI Bridge                                                │
│    typed commands/results · lifecycle · error translation   │
└──────────────────────────────┬──────────────────────────────┘
                               │ native API / atomics / queues
┌──────────────────────────────▼──────────────────────────────┐
│ 4. Native Audio Engine & DSP                                 │
│    Oboe duplex engine · routing · transport · meters         │
│    core-dsp (portable C++20) · offline renderer              │
└─────────────────────────────────────────────────────────────┘
```

### 1.1 UI — Compose

Отображает transport, настройки аудио/входов, дорожки, timeline, waveform, tempo grid, effect controls и EQ response graph. Compose state получает подготовленные UI-модели, а не PCM-буферы. Canvas drawing не читает WAV, не вызывает JNI для каждого кадра и не сканирует медиа целиком.

### 1.2 Domain / State — Kotlin

Владеет UI-facing project/track/clip model, сериализацией и миграцией JSON проекта, валидацией пользовательских значений, редактированием timeline и передачей команд движку. State публикуется через `StateFlow`; команды и результаты обрабатываются на coroutine dispatcher, предназначенном для control/file work, а не в аудиопотоке. Сложные операции изменения project state проходят валидацию до отправки native-команды.

### 1.3 JNI Bridge

Узкий, типизированный управляющий API: открыть/закрыть устройство, start/stop transport, добавить/удалить дорожку, изменить маршрутизацию, передать immutable engine snapshot, получить диагностику/уровни. JNI запрещён в Oboe callback. Kotlin не передаёт временные ссылки на изменяемые объекты; строки/массивы копируются или преобразуются вне RT-потока. Нативный код не вызывает Kotlin callbacks из audio thread.

### 1.4 Native Audio Engine & DSP

- **Audio engine:** Oboe-managed input/output streams, routing, transport frame clock, заранее выделенные buffers и обработка ошибок устройств. Duplex реализуется управляемой парой input/output streams; callback ownership и clock alignment проверяются для фактического backend/устройства.
- **`core-dsp`:** платформенно-независимая библиотека C++20, не ссылающаяся на Android SDK, JNI или Oboe. Получает заранее созданные buffers, sample rate и DSP state; обрабатывает samples без heap allocation.
- **File services/offline renderer:** обычные worker threads вне callback. Читают/пишут WAV и проектные данные; renderer последовательно исполняет clip graph и DSP chain в файл.

## 2. Аудиопуть и многопоточность

### 2.1 Потоки и ответственность

| Поток | Ответственность | Запрещено/ограничения |
|---|---|---|
| Oboe Audio Thread(s) | Input callback: получить блок capture; output callback: собрать очередной playback mix/метроном и отдать устройству; выполнить заранее подготовленный realtime DSP | Никаких allocation, mutex, blocking, JNI, disk/network I/O, UI, строкового логирования или ожиданий |
| Disk I/O Worker | Drain capture queue в WAV; read-ahead playback; проект/медиа I/O и flush; offline rendering на отдельном worker при необходимости | Никогда не удерживает/блокирует audio thread; ошибки/переполнение передаются control layer |
| Control / JNI Thread | Открытие/закрытие Oboe streams, engine configuration, latency polling, подготовка DSP snapshots, преобразование Kotlin/native данных | Не выполняет тяжёлую работу в Compose main thread, не передаёт mutable payload без синхронизации |
| UI Thread | Compose rendering, пользовательский ввод и обработка лёгких state updates | Не читает WAV и не блокируется ожиданием audio/filesystem |

Audio callbacks входа и выхода могут обслуживаться разными callback threads/backend context. Архитектура не предполагает, что они синхронно вызываются одним потоком. Capture и playback имеют отдельные очереди/ownership и согласуются через frame/timestamp clock.

### 2.2 Реaltime contract

1. Память для PCM, per-track state, DSP delay lines, routing tables и очередей, а также неизменные DSP-коэффициенты подготавливаются вне callback.
2. В callback допускаются ограниченная DSP-обработка и lock-free атомарный обмен. Изменившиеся настройки применяются на границе блока с ограниченным пересчётом затронутых коэффициентов. Payload требует корректной SPSC ownership/atomic publication.
3. Запрещены выделение памяти в heap, рост контейнеров, mutex/condition variable, I/O, JNI, `getTimestamp`, системные вызовы и ожидания.
4. Коэффициенты Dynamic EQ и SidechainDynamic, зависящие от сигнала, рассчитываются в audio thread с периодичностью, заданной DSP-контрактом. Тождественные пересчёты исключаются без изменения состояния фильтров или реакции на сигнал.
5. Если SPSC capture buffer заполнен, callback не ждёт: фиксирует overrun атомиком и продолжает; запись помечается как содержащая gap/error. Если playback buffer пуст, выход заполняется нулями и увеличивается underrun counter.
6. Queue capacity определяется вне callback по sample rate, размеру блока и допустимому времени отставания; при конфигурации проверяется, что используемые индексы-атомики lock-free для ABI. Counters читаются control/UI thread.

RT-бюджет и xruns обязательно проверяются на целевом Android-устройстве. Host benchmark измеряет стоимость DSP и не подтверждает отсутствие xruns.

### 2.3 Cross-Track Modulation Bus (M5)

M5 связывает вокальную дорожку с дорожкой синтезатора и мастер-шиной, не нарушая real-time contract:

```text
Vocal playback ──▶ analysis tap (pre-M5) ──▶ PitchTracker / FftAnalyzer (worker)
                                                    │
                                                    ▼
                                        ModulationFrame @ hop 512
                                                    │
                                      SpscRingBuffer<ModulationFrame>
                                                    │
Oboe output callback ──▶ M5Chain::process(vocal, synth, master, control)
```

- **`ModulationFrame`** — фиксированная POD-запись без указателей: `VocalTone` (f0, MIDI, cents, confidence, frameIndex), `TimbralFeatures` (register, brightness, breathiness), огибающая вокала, `ActiveNote[8]`, BPM/beat phase и флаги валидности. Запись trivially copyable и передаётся через `SpscRingBuffer` без аллокаций.
- **Analysis worker** (не audio callback) запускает M4 `PitchTracker`/`FftAnalyzer` на копии вокального сигнала и публикует кадры с hop 512 @ 48 кГц (≈10.7 мс). FFT остаётся фоновым, как в M4.
- **Audio thread** в начале блока вычитывает доступные кадры, оставляет самый свежий и проверяет возраст по `frameIndex`: свежий — использовать, устаревший — плавно снижать confidence/веса, старше 250 мс — нейтральные значения. Ожидания новых кадров и блокировок нет.
- **Один аудио-тик:** `M5Chain::process()` получает `const ModulationFrame&` и обрабатывает все дорожки в фиксированном порядке: `TimbralMirror` → `VoiceMasterMicroTuner` → `SympatheticResonator` (vocal return в synth) → `BreathGrooveAndGlue::processSynth` → `GhostHarmony` (vocal return в master) → `BreathGrooveAndGlue::processGlue` (master).
- **Без обратных связей:** вокальный analysis tap берётся до M5; выходы резонатора и ghost-гармонии не возвращаются в вокальный вход. Модули не мутируют общий кадр, каждый имеет собственное предвыделенное состояние.
- **Задержка:** `VoiceMasterMicroTuner` сообщает latency дробной линии (≈20 мс), glue — group delay half-band (≈0.7 мс). `M5Chain::latencySamples()` возвращает максимум по параллельным путям, playback и offline render применяют одинаковый PDC.
- **Параметры:** конфиги M5 рассчитываются на control thread и публикуются snapshot'ом; audio thread применяет их на границе блока или плавно интерполирует. `process()` не содержит allocation, mutex, I/O, JNI и неограниченных циклов.

### 2.4 Voice-to-Control Bus (M6)

M6 превращает вокальный сигнал в три управляющих потока и маршрутизирует их в synth/FX parameters. Он не обрабатывает аудио и не добавляет задержки аудиотракту: это sidechain/analysis tap, который читает вокал и публикует параметры для модулей M4/M5.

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

Поток данных внутри одного аудио-тика: **`Vocal Track → Control Extractors → ModulationMatrix → Synth/FX Parameters`**. Порядок фиксирован: обновление pitch-фолловера → дыхание → форманты → сборка `VoiceControlFrame` → матрица → публикация целей. Breath-детектор сообщает `plosiveDetected`, который использует `VowelFormantTracker` для Sample-and-Hold, поэтому этот порядок нельзя менять без тестов.

- **`VoiceControlFrame`** — фиксированная POD-запись без указателей: нота/частота дрона и квинты, `droneGate`, cents, прогресс удержания, `vowelOpenness/Brightness/Cc`, `breathAmount`, `breathGate`, `plosiveDetected`, огибающая и `validFlags`. Запись trivially copyable и не требует аллокаций.
- **Analysis worker** (не audio callback) запускает M4 `PitchTracker`/`FftAnalyzer` и публикует `ModulationFrame` через `SpscRingBuffer`; M6 использует самый свежий кадр, а при возрасте > 100 мс плавно снижает confidence, > 250 мс — уходит в нейтральные значения.
- **Audio thread** выполняет `M6Chain::process()` на control hop 128–256 frames: 5 полосовых biquad-фильтров, HPF дыхания и до 16 слотов матрицы. FFT, LPC и аллокации в audio tick отсутствуют.
- **Один аудио-тик без блокировок:** конфигурация меняется через атомики/SPSC-команды и snapshot с `release/acquire`; audio thread применяет изменения на границе блока. UI читает snapshot 30–60 Гц и никогда не пишет в native-массив напрямую.
- **Без обратных связей:** M6 tap берётся до M5-модуляций; выходы `SympatheticResonator`/`GhostHarmony` не возвращаются в экстракторы. M6 управляет только синтезатором, эффектами и sends.
- **Задержка:** M6 не обрабатывает audio, поэтому PDC не меняется. Задержка управления 10–30 мс (analysis hop + smoothing/hold) допустима для медленной экспрессии; sample-accurate live-мониторинг не обещается.
- **Отказоустойчивость:** потеря analysis-кадра закрывает `droneGate`, уводит vowel в neutral и breath в 0 по таймаутам; переполнение command queue не блокирует callback; нефинитные значения заменяются предыдущими валидными.

## 3. Lock-free SPSC обмен

Для каждой направленной пары producer→consumer выделяется отдельный single-producer/single-consumer ring buffer с фиксированной ёмкостью (обычно power-of-two). Индексы/данные не требуют динамического роста.

```text
Oboe input callback ──SPSC capture PCM──▶ Disk worker ──▶ WAV
Disk read-ahead     ──SPSC playback PCM─▶ Oboe output callback
Control producer    ──SPSC commands─────▶ Engine/control consumer
Engine producer     ──SPSC meters/status▶ UI/control consumer
```

Правила публикации:

- Producer записывает payload в свободную ячейку, затем публикует write index с `release`; consumer читает опубликованный индекс через `acquire`.
- Consumer публикует read index после чтения; producer проверяет его соответствующим acquire/release порядком.
- Каждую очередь обслуживает строго один producer и один consumer. Для нескольких источников создаются отдельные очереди либо применяется неблокирующий arbiter вне callback.
- Реализованный `dsp::SpscRingBuffer<T>` находится в `core-dsp/include/dsp/RingBuffer.h`: ёмкость округляется вверх до степени двойки, payload хранится в заранее выделенном `std::vector<T>`, а индексы `std::atomic<std::size_t>` разделены `alignas(64)`. `write/read/push/pop` не выделяют память; для своего индекса используется `relaxed`, чужой индекс читается через `acquire`, новый индекс публикуется через `release`. `reset()` разрешён только при остановленных producer и consumer.
- Реализованный `dsp::InputRouter` (`core-dsp/include/dsp/InputRouter.h`) маршрутизирует interleaved stereo L/R к Mono In 1/Mono In 2/Stereo In 1-2 без аллокаций и блокировок; поддерживает моно-сумму stereo и stereo interleaved destination.
- Очереди передаются между потоками при запуске; lifetime не заканчивается, пока callback использует буфер.
- Audio payload фиксированной длины/формата; control commands используют preallocated fixed-size records. Никакие указатели на временные Kotlin/stack buffers в очередь не передаются.
- Meters/transport snapshots по возможности используют atomics или отдельную SPSC очередь с ограничением частоты обновления.

## 4. Focusrite Scarlett Solo input routing

Входной поток Oboe рассматривается как interleaved stereo `L0, R0, L1, R1, ...`. Выбор источника принадлежит track routing metadata; deinterleave выполняется при записи/подготовке track data, не UI:

| Track source | Индекс канала Oboe | Результат |
|---|---:|---|
| `Mono In 1` — XLR | 0 (L) | `mono[n] = input[2*n]` |
| `Mono In 2` — Inst | 1 (R) | `mono[n] = input[2*n + 1]` |
| `Stereo In 1-2` | 0 и 1 | `left[n] = input[2*n]`, `right[n] = input[2*n + 1]` |

Routing должен проверять входное channel count и фактический channel mask до старта. Если backend отдаёт формат/канальность, отличные от ожидаемой stereo interleaved схемы, engine не должен молча переназначать источники. На целевом устройстве проверяются отдельный тон на XLR и Inst входах, оба канала в stereo режиме и запись более одной track. Direct Monitor остается аппаратной функцией карты; playback приложения идёт через output, без software input monitoring по умолчанию.

## 5. Latency compensation

### 5.1 Оценка

- Control/latency service периодически вызывает `AudioStream::getTimestamp(CLOCK_MONOTONIC, &framePosition, &timeNanoseconds)` вне audio callback.
- Валидная пара frame position/time задаёт отображение capture frame clock в monotonic time. Между измерениями позиция интерполируется по фактическому sample rate; discontinuity, timestamp error, stream restart и sample-rate change инвалидируют прежнюю оценку.
- В моменте capture-блока timestamp snapshot сопоставляется с engine/project frame clock, чтобы получить автоматическое смещение захвата. Внутренний результат хранится в frames. Результат не вычисляется из UI clock и не предполагает, что input и output callback имеют один clock.
- `getTimestamp()` обеспечивает clock mapping/estimate, но сам по себе не гарантирует точное end-to-end analog/USB latency. Физическая round-trip/loopback проверка на Xiaomi Pad 7 + Scarlett Solo используется как аппаратная валидация.

### 5.2 Ручная поправка и запись

UI хранит пользовательскую поправку в миллисекундах; на текущем session sample rate она преобразуется в frames. Положительное значение сдвигает записанный материал раньше, отрицательное — позже. При коммите/take позиции записи вычисляются целыми frames с применением автоматической оценки и ручной поправки; audio callback только передаёт capture blocks и не делает файлового seek. Изменение manual offset не меняет исходный WAV и может быть представлено в take/clip metadata.

Если timestamp недоступен/ошибочен, используется нулевая автоматическая оценка с явным состоянием `unavailable`; пользовательская поправка остаётся применимой. Калибровочные значения должны быть привязаны к конкретному устройству/route и сбрасываться при смене конфигурации.

## 5.3 Full-Duplex Overdubbing Scheme (M4)

Для записи дублей (overdubbing) требуется одновременный capture + playback с метрономом:

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                         Oboe Duplex Engine                                  │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  INPUT CALLBACK (capture thread)                  OUTPUT CALLBACK (playback)│
│  ─────────────────────────────────                ─────────────────────────  │
│  • Oboe delivers interleaved stereo               • Pulls playback track   │
│  • InputRouter → selected channel                 •   buffers (pre-mixed   │
│    (Mono In 1 / 2 / Stereo)                       •   by Disk worker)      │
│  • Writes to capture SPSC queue                   • Mixer: sums tracks     │
│  • NO metronome, NO file I/O                      • Adds metronome click   │
│                                                   •   (generated in C++    │
│                                                   •   on exact sample      │
│                                                   •   frames from M2)      │
│                                                   • DSP chain (EQ/Comp/    │
│                                                   •   Reverb/Limiter)      │
│                                                   • Writes to output device│
│                                                   • METRONOME ONLY HERE    │
└─────────────────────────────────────────────────────────────────────────────┘
```

**Ключевые моменты:**
- Capture и playback callbacks могут исполняться в разных потоках/контекстах backend'а — архитектура не предполагает их синхронного вызова.
- Синхронизация через общий `engineFramePosition` (монотонный счётчик frames в output callback) и `captureFramePosition` из `getTimestamp()`.
- `OverdubEngine` (M4, `core-dsp`) инкапсулирует логику микширования playback + метронома в output callback и компенсации задержки при коммите take.
- Disk worker читает существующие клипы заранее (read-ahead) и кладёт в playback SPSC queues; output callback только суммирует готовые буферы.

## 6. Спецификация `core-dsp`

Общие условия: C++20, standalone CMake, include/source API без Android headers и Oboe types; никакая функция realtime processing не выделяет память. Buffers и state создаются/инициализируются заранее. Parameter updates вычисляются вне аудиопотока и передаются завершёнными snapshots. Unit tests используют детерминированные PCM vectors и GoogleTest на Linux x86_64.

### 6.5 M4 Modules (реализованные в M4)

#### 6.5.1 OverdubEngine — Full-Duplex Overdubbing & Metronome
- Управляет одновременным capture/playback: input callback → capture queue; output callback → микширование существующих дорожек + метроном + DSP цепь.
- Метроном генерируется в C++ на точных sample frames (из M2) и попадает **только в output mix**, не в записываемый WAV.
- Latency compensation: автоматическое смещение через `Oboe::getTimestamp(CLOCK_MONOTONIC)` + ручная поправка в мс → итоговый `totalOffsetFrames` применяется к позиции записи клипа.
- Все буферы (capture queue, playback track buffers, click ring buffer) предвыделяются; real-time callback только bounded arithmetic.

#### 6.5.2 FftAnalyzer — Radix-2 FFT / LTAS
- Итеративный Radix-2 Cooley-Tukey (in-place, bit-reversal), размеры 2048/4096, Hann/Blackman-Harris окно.
- Работает в **оффлайн/фоновом режиме** (worker thread), не в real-time callback.
- Выдаёт LTAS (Long-Term Average Spectrum) в dB, спектрограмму для UI, детекцию проблемных зон (бубнёж 150–300 Гц, резонансы 500–1000 Гц, сибилянты 6–9 кГц) и формант голоса.

#### 6.5.3 DynamicBiquadEQ — Частотно-селективная динамика
- Каскад Biquad-фильтров (TDF-II) + детектор огибающей (peak/RMS) на полосу.
- Параметры: frequency, Q, threshold, ratio, attack, release, depth (max reduction/gain).
- Начальные и неизменные коэффициенты подготавливаются вне callback; изменения конфигурации применяются на границе блока. Gain и зависящие от него peaking-коэффициенты обновляются поканально по сигналу, с пропуском тождественного пересчёта (см. §2.2).

#### 6.5.4 SidechainUnmasker — Vocal–Synth Unmasking
- **Static Carve**: автоматическое создание зеркальных статических вырезов на дорожке синтезатора по формантам вокала (LTAS → peaks → Parametric EQ bands).
- **Sidechain Dynamic EQ**: огибающая вокала (EnvelopeFollower) управляет `DynamicBiquadEQ` на синтезаторе — прижатие конфликтующих частот во время фразы, восстановление в паузах.
- Оба режима конфигурируются через JSON-пресет стиля.

#### 6.5.5 PitchTracker — Vocal Pitch Tracking (YIN / MPM)
- Чистый C++20: YIN (cumulative mean normalized difference) или MPM (NSDF + parabolic interpolation).
- Блок 2048 сэмплов, hop 512 @ 48 кГц → ~93 обновления/сек.
- Конвертация $f_0$ → MIDI note + cents deviation: $\text{MIDI} = 69 + 12 \cdot \log_2(f_0 / 440)$.
- Confidence measure для фильтрации ложных срабатываний; результаты для UI Piano Roll.

#### 6.5.6 SmartReverb — Современная реверберация с Ducking
- Расширяет M3 `StereoReverb` (Freeverb topology, §6.3): Abbey Road Trick (HPF 400–600 Гц, LPF 5–8 кГц на wet), Pre-delay 15–40 мс, Ducking Reverb (sidechain от dry вокала → gain reduction на wet хвосте).
- Все параметры в составе Author Style Preset JSON; `decayTime` задаёт размер комнаты, без гарантии равенства измеренному RT60.

### 6.6 M5 Modules (планируемые)

M5 использует выходы M4 `PitchTracker` и `FftAnalyzer` через `ModulationFrame`/SPSC-шину (см. §2.3) и добавляет пять модулей в `core-dsp`. Все они не зависят от Android SDK, не аллоцируют и не блокируют в `process()`.

#### 6.6.1 VoiceMasterMicroTuner — обратный автотюн и Fusion ↔ Friction
- Оценка устойчивого тонального центра вокала: медианный фильтр по `PitchTracker::Result` (9–15 кадров), confidence/RMS-гейт, slew-rate limiter, note-change hold и deadband; вибрато и портаменто не утаскивают центр.
- Микро-сдвиг синтезатора `±50 ¢` двухголовой дробной линией задержки с кубической интерполяцией Эрмита, equal-power crossfade и transient hold (без FFT-размытия атак пианино).
- `fusionFrictionCents = 0` — точное слияние; `+6…+12 ¢` — управляемые биения. Опциональный Just Intonation: `TrackGlobal` для смешанной аудиодорожки, `NoteEvent` для понотной настройки (квинта `3/2`, терции `5/4`/`6/5`, сексты `5/3`/`8/5`).
- Задержка базовой линии ≈20 мс сообщается через `latencySamples()` и компенсируется PDC.

#### 6.6.2 TimbralMirror — регистровое зеркало тембра
- Из M4-фич вокала (`f0`, spectral centroid, HNR/spectral flatness) строятся `register01`, `brightness01`, `breathiness01`.
- Комплементарный EQ синтезатора: фальцет → low shelf +3 дБ и air +2.5 дБ; грудной низ → lower-mid cut до -3.5 дБ и articulation +2 дБ.
- Параметры сглаживаются 10–20 мс, коэффициенты интерполируются, включение/байпас — crossfade; кликов при модуляции нет.
- `process()` работает только с готовыми коэффициентами/состоянием, без пересчёта FFT.

#### 6.6.3 SympatheticResonator — «живая дека»
- Предвыделенный банк 4–8 высокодобротных резонаторов (modal biquad; опционально Karplus–Strong) с Q 80–300, настроенных на `ActiveNote[]`, их октавы и квинты.
- Возбуждается вокальным сигналом (pre-M5 tap); wet суммируется в шину синтезатора на -18 дБ, без обратной связи в вокал.
- Перестройка с crossfade, note-off damping, DC blocker и wet limiter; максимум голосов фиксирован, latency = 0.
- Если активных нот нет, банк плавно затухает; fallback-настройка из фонового FFT не выполняется в audio thread.

#### 6.6.4 BreathGrooveAndGlue — пульсация и нелинейная склейка
- **Inverse Sidechain:** огибающая вокала мягко управляет громкостью (0…-2.5 дБ) и срезом фильтра синтезатора; глубина ограничена, чтобы не было pumping.
- **Binaural / Harmonic Tremolo:** L/R модуляция с фазой 0/90/180°, синхронизация с BPM или частотой вибрато; опциональная micro-detune ≤4 ¢ через дробную задержку.
- **Shared Non-Linear Glue:** асимметричная `tanh`-кривая с bias на сумме вокала и клавиш, half-band 2× oversampling (63 taps), DC blocker и soft limit; latency сообщается и компенсируется.
- `processSynth()` и `processGlue()` — real-time safe, без allocation/mutex.

#### 6.6.5 GhostHarmony — призрачная гармония
- Сопоставляет `bassMidiNote` клавиш и текущую ноту вокала; выбирает терцию/сексту по консонансу с басом, диатонике (если тональность известна), диапазону и гистерезису.
- Генерирует phase-continuous additive voice на частоте интервала (ET или точные JI-отношения), с мягким LPF 2.5–4 кГц и гейтом на тянущихся нотах (≥150 мс).
- Уровень -24…-30 дБ; на быстрых пассажах, низком confidence и хроматических конфликтах без тональности гейт закрыт.
- `process()` не аллоцирует, latency = 0.

### 6.7 M6 Modules (планируемые)

M6 использует выходы M4 `PitchTracker`/`FftAnalyzer` и интерфейсы M5, публикует управляющие параметры в том же аудио-тике и добавляет четыре модуля в `core-dsp`. Все они не зависят от Android SDK, не аллоцируют и не блокируют в `process()`, не обрабатывают аудио и не меняют PDC.

#### 6.7.1 PitchToDroneFollower — Pitch → Drone / Scale Follower
- Принимает `PitchTracker::Result`, квантует $f_0$ в выбранный лад (корень + лад) и басовый диапазон; выдаёт `droneMidiNote`, `droneFreqHz`, `fifthMidiNote`, `droneGate` и `ghostReferenceMidi`.
- Двойной гистерезис: deadband `±35 ¢` вокруг удерживаемой ноты и минимальное удержание кандидата `60–100 мс`; portamento `20–60 мс` при переключении. Вибрато ±30 ¢ не выходит из deadband и не дёргает аккомпанемент.
- Цели: басовый дрон, low-priority настройка `SympatheticResonator` (активные ноты клавиш приоритетнее), опорная нота `GhostHarmony`, источники матрицы (`DroneGate`, `DroneCents`, `DronePitchNorm`).
- При потере voiced/confidence дольше `pitchTimeoutMs` гейт закрывается; зависших нот нет.

#### 6.7.2 VowelFormantTracker — Vowel Formants → Timbre CC
- Оценивает гласную `У → О → А → И` в `vowelOpenness01`, `vowelBrightness01`, `vowelCc01` ∈ `[0,1]`.
- Основной RT-метод: предвыделенный банк из 5 полосовых biquad-фильтров (300/450/750/1200/2200 Гц), one-pole RMS 10–20 мс, нормировка энергии относительно $f_0$ и поправка наклона источника; классификация по 4 прототипам.
- Альтернатива `Lpc12` (Левинсон–Дарбин, порядок 10–12) работает только в analysis worker на даунсэмплированном 12 кГц потоке; переключение — crossfade 50 мс.
- One-pole smoother 30–80 мс и Sample-and-Hold на глухих/взрывных согласных и паузах (`plosiveHoldMs` 40–80 мс, `maxHoldMs` 500 мс) защищают cutoff/драйв от «хлопков».
- Цели: срез фильтра синтезатора, драйв `BreathGrooveAndGlue`, баланс `TimbralMirror`.

#### 6.7.3 BreathUnvoicedDetector — Breath & Unvoiced Detector
- Вычисляет `breathAmount` ∈ `[0,1]` и `breathGate` по комбинации ZCR (audio tick), spectral flatness из M4 `FftAnalyzer` и апериодичности YIN (`1 - confidence`).
- Предварительный HPF выше `2.5 кГц` (два каскада, 24 дБ/окт) отсекает гул комнаты; энергетический порог не даёт тишине открыть гейт.
- Мягкий гейт с гистерезисом `open 0.45 / close 0.35`, attack 20–40 мс, release 80–150 мс; `plosiveDetected` (40–80 мс) передаётся в vowel S&H, но сам гейт дыхания не открывает.
- Цели: тактильный/ASMR-посыл, гранулярный воздух, `Wet` реверберации.

#### 6.7.4 ModulationMatrix — матрица маршрутизации
- Фиксированный массив до 16 слотов `Source → Target`; поля `enabled`, `depth` (`-1.0…+1.0`), `curve` (`Linear`/`Exponential`/`SCurve`), `slewRateMs` (`0…500`), `revision`.
- Источники: drone/fifth gate и cents, pitch confidence, vowel openness/brightness/cc, breath amount/gate, vocal envelope. Цели: cutoff, drive, timbral balance, resonator/ghost level, breath-groove drive, reverb wet, granular air, tactile send, master glue.
- Слоты суммируются в нормированное значение цели, затем slew limiter и жёсткий clamp в `min/max` цели; между control tick'ами — линейный ramp. NaN/Inf guard и счётчик `nonFiniteCount`.
- Конфигурация: одиночные изменения — `SpscRingBuffer<ModulationCommand, 32>` (один producer/consumer), массовая загрузка — double-buffered snapshot с atomic index/revision. Переполнение очереди не блокирует audio thread.

### 6.8 M7 Modules (планируемые)

M7 добавляет слой близости и текстуры поверх M5/M6: near-field модель, измеритель ширины, автоматизация parallax, roughness tuning, auto-level, гранулятор, Paulstretch-слой, расширение резонатора, Viterbi-гармония. Все модули живут в `core-dsp`, не зависят от Android SDK/Oboe/JNI и подчиняются RT-контракту. Latency = 0, кроме `NearFieldFilter` в режиме binaural lite (`latencySamples() → PDC`).

#### 6.8.1 NearFieldFilter — near-field фильтр
- Stereo insert/send: low shelf proximity, high shelf/LPF air absorption, раздельные L/R гейны по azimuth, опциональный binaural lite на `FractionalDelayLine` с кубической интерполяцией Эрмита.
- Параметры: `distanceCm`, `azimuthDeg`, `proximityMaxDb`, `airMaxDb`, `widthMaxDb`, `binauralLite`, `maxItDelayMs`, `smoothingMs`; конфиг snapshot с control thread.
- Фильтры TDF-II, one-pole smoothing 10–20 мс, пересчёт коэффициентов на control-границе (16–32 сэмпла) с интерполяцией; bypass crossfade 10–20 мс.
- Публикует `currentDistanceCm()`, `currentIldDb()`; цель `nearFieldDistance` добавляется в `ModulationMatrix`.

#### 6.8.2 DistanceWidthMeter — измеритель ширины/близости
- Метрики: межканальная корреляция, ILD, спектральный наклон → индекс близости 0…1; обновление 30 Гц из snapshot; bounded arithmetic, публикация атомиками.

#### 6.8.3 NearFieldAutomation — parallax
- Медленные кривые/LFO на `distanceCm`/`azimuthDeg` (0.05–0.2 Гц или BPM-sync с M2 `TempoGrid`); непрерывная фаза при смене rate, переход 100 мс.

#### 6.8.4 RoughnessTuning — кривые диссонанса
- Офлайн (Python): LTAS клавиш → кривая диссонанса → таблица микро-подстройки в центах. RT: lookup + clamp ±50 ¢, сглаживание 100 мс (тот же механизм, что Δ_JI M5 §2.1.5).

#### 6.8.5 VocalAutoLevel
- Envelope follower → gain ±3–6 dB, attack/release, без изменения тишины; для стабильного уровня анализа M4/M6 и сведения.

#### 6.8.6 GrainTexture
- Предзагруженный буфер призвуков (загрузка вне RT); параметры `density`, `sizeMs`, `pitchSemi`, `position`, `spread`, `freeze`, `feedback`, `texture01`; планировщик зёрен с jitter, Hann-окна, кубическая интерполяция Эрмита; фиксированный максимум зёрен; уровни −24…−30 дБ и гейт по огибающей.

#### 6.8.7 GhostPad
- Офлайн Paulstretch → WAV-ассеты; RT sample player: −30…−24 дБ, медленный attack, LPF 2.5–4 кГц + HPF, гейт по огибающей с `minSustainMs = 150`; latency 0.

#### 6.8.8 SympatheticResonator+
- Расширение M5 §2.3: per-voice `structure`/`brightness`/`damping`, мягкий нелинейный возбудитель (drive/ADAA), опциональная настройка банка из IR (Voice Lab → JSON). API не ломается.

#### 6.8.9 GhostHarmonyV2
- Замена жадного score M5 §2.5.2 на DP/Витерби по горизонту 2–4 кадра со стоимостью перехода; кандидаты и правила отбора из M5 §2.5.2.

### 6.1 Parametric EQ

- Каскад biquad sections; базовая реализация фильтров использует Transposed Direct Form II (TDF-II).
- Коэффициенты нормализуются по `a0`; параметры каждой полосы (тип, frequency, Q, gain) валидируются вне callback.
- Состояние задержки (`z1`, `z2`) хранится независимо для каждой полосы и канала; частотный диапазон ограничивается Nyquist и безопасными границами.
- Коэффициенты рассчитываются вне callback, передаются атомарно опубликованным snapshot/очередью и применяются на безопасной границе блока; smoothing/ramp предотвращает резкие скачки параметров.
- В обычном ChannelEq передаются целевые параметры: при их изменении RBJ-коэффициенты затронутых секций пересчитываются по сглаженным значениям в Гц/дБ в callback (Spec 014 §4). Коэффициенты установившихся секций не пересчитываются.
- Тесты: коэффициенты/reference response, стабильность полюсов, bypass, impulse/sine response, channel isolation, граничные параметры и переход параметров.

### 6.2 Feed-forward Compressor

- Feed-forward detector измеряет входной сигнал (peak или RMS — одинаковый режим должен быть явно задан для chain), вычисляет gain reduction и применяет его к основному аудиосигналу.
- Настройки: threshold, ratio, knee, attack, release, makeup gain; envelope/filter state хранится на канал или в выбранном link mode.
- Все коэффициенты/коэффициенты временных констант рассчитываются для sample rate вне callback; в callback только bounded arithmetic и state update.
- Тесты: below-threshold unity, above-threshold ratio, attack/release envelope, knee/makeup, stereo linking и отсутствие NaN/Inf.

### 6.3 Stereo Reverb (Freeverb topology)

- Фактическая реализация M3/M4 — `dsp::StereoReverb` по топологии Freeverb: 8 comb-фильтров и 4 allpass-фильтра на канал со stereo spread, а не четырёхлинейная FDN с feedback matrix. `dsp::SmartReverb` оборачивает тот же wet-код (Abbey Road HPF/LPF, pre-delay, ducking).
- Размеры линий фиксируются при конфигурации sample rate/room параметров, память резервируется до старта потока; runtime изменение размера — только остановка/переконфигурация движка.
- Параметры ограничиваются так, чтобы петли feedback оставались устойчивыми; wet/dry и decay обновляются сглаженно.
- Тесты: конечный хвост при конечном decay, стабильность/ограниченная энергия, dry path, impulse response, stereo/channel behavior и разные sample rates.

### 6.4 Lookahead Limiter (master bus)

- Lookahead peak limiter использует preallocated delay line и вычисленный release/gain envelope, предотвращая превышение ceiling на master bus.
- Lookahead latency известна как число sample frames и учитывается в transport/render alignment; параметр ceiling валидируется, состояние не аллоцируется в callback.
- Тесты: peak ограничен ceiling на заданных vectors, impulse/transient, release recovery, silence, stereo link и устойчивость состояния.

## 7. Project, WAV и presets

- `dsp::WavWriter`/`dsp::WavReader` (`WavFile.h/.cpp`) выполняют disk-thread I/O для RIFF/WAVE PCM24 и IEEE Float32, mono/stereo. Reader проверяет chunk bounds и пропускает неизвестные чанки с RIFF padding; writer завершает header с корректными data/RIFF sizes и pad byte для нечётного payload.
- Project JSON владеет структурой сессии и ссылками на отдельные WAV media; schema содержит версию и все временные позиции в frames.
- WAV parsing/writing/flush выполняются Disk I/O worker или offline renderer. Callback видит только очереди аудиоблоков.
- Effect presets — отдельный versioned JSON, параметры проверяются по типам и диапазонам до engine apply; невалидный preset отклоняется целиком, не оставляя chain в частично обновлённом состоянии.
- Offline rendering читает project/media и запускает тот же набор DSP-математик `core-dsp` без Oboe; итог — interleaved stereo PCM 24-bit / 48 kHz WAV. Ошибка диска/входного WAV приводит к отчёту об ошибке, а не к формально успешному экспорту.

## 8. Стратегия тестирования

### 8.1 C++ / GoogleTest

- `core-dsp` конфигурируется и компилируется на Linux x86_64 через CMake и C++20 независимо от Android SDK.
- GoogleTest подключён через CMake `FetchContent` с закреплённым release tag; первый configure требует сетевой доступ к GitHub. CI кеширование может быть добавлено позже, не меняя тестовую модель.
- CTest запускает unit suite: SPSC RingBuffer FIFO/wrap-around и stress transfer, Focusrite channel routing, а также WAV Float32/PCM24 mono/stereo round-trip, clipping, little-endian boundaries, unknown chunks, seek и corrupt-file handling.
- Дополнительные проверки по мере роста ядра: address/undefined sanitizers в отдельном CI job, compiler warnings, reference vectors.

### 8.2 Kotlin / JUnit5

- Когда добавится Gradle Android module: JUnit5 tests для domain rules, BPM/frame conversion, clip trim/move, JSON project/preset validation и latency offset sign/rounding.
- Android framework/Compose не являются зависимостью unit tests Domain. Android instrumentation проверяет разрешения, lifecycle, Oboe route и Compose interaction на emulator/целевом устройстве.

### 8.3 Hardware / integration tests

- Xiaomi Pad 7 + Focusrite Solo: подключение/отключение USB, permissions, negotiated sample rate/channels, L/R routing, Direct Monitor, playback/record одновременно, timestamp availability, latency loopback и длительный capture без потери блоков.
- Hardware results фиксируют Android build, Oboe/backend, sample rate, channel count, buffer size, ручную latency correction и underrun/overrun counters.

### 8.4 CI и текущее состояние

GitHub Actions запускается на push и pull request в `main`. Workflow `ci.yml` конфигурирует `core-dsp` с `-DCORE_DSP_BUILD_TESTS=ON`, строит static library/test target и выполняет `ctest --test-dir build --output-on-failure` без игнорирования отсутствующих тестов. GoogleTest v1.15.2 загружается через FetchContent. Закомментированная Kotlin/JUnit job включается после добавления `app` module и Gradle wrapper. Текущий CI не заявляет, что Android APK или Oboe engine уже собираются/запускаются.
