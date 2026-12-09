# MyAndroidDAW

[![CI](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml/badge.svg)](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml)
[![Allure Report](https://img.shields.io/badge/Allure-Test%20Report-brightgreen)](https://obuhow.github.io/MyAndroidDAW/)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)
![Kotlin](https://img.shields.io/badge/Kotlin-Compose-purple)
![Platform](https://img.shields.io/badge/Platform-Android%2010%2B-green)

Лёгкая нативная DAW под Android-планшет (ориентир — **Xiaomi Pad 7** + **Focusrite Scarlett Solo 3rd Gen**). Делаю её для записи голоса и синтезатора, базового монтажа и сведения без лишней мишуры и задержек.

Вся математика звука (`core-dsp`) написана на чистом **C++20** без привязки к Android SDK — поэтому ядро собирается на Linux и на каждый коммит проверяется тестами GoogleTest, ASan/UBSan и TSan.

## Как проходит звук

```mermaid
flowchart LR
    A[Focusrite Solo 3rd Gen] -->|USB Audio / Oboe| B[InputRouter<br/>Mono L / Mono R / Stereo]
    B -->|Lock-Free| C[SpscRingBuffer]
    C -->|Disk I/O Thread| D[WAV 24-bit / 32-bit]
    D -->|Prepared clips| E[dsp::Mixer<br/>Gain • Pan • Mute • Solo]
    C -->|Overdub monitor| E
    E --> H[Общий Live / Export SignalPath]
    H --> F[Выход + метроном<br/>Peak Meters + Compose UI]
    H -->|OfflineMixdown| G[Export WAV<br/>Downloads/MyAndroidDAW]
```

## Прогресс (Milestones)

### M1: Audio Core (завершён, v0.1.0-m1)

- [x] Lock-free `SpscRingBuffer` (проверен под TSan)
- [x] `InputRouter` для разделения входов Focusrite (Mono In 1, Mono In 2, Stereo)
- [x] `WavWriter` / `WavReader` (24-bit PCM и 32-bit Float)
- [x] Lock-free многодорожечный `Mixer` (Gain, Pan, Mute, Solo, Master Gain)
- [x] `OfflineMixdown` — экспорт сырого микса из WAV-дорожек в стерео WAV (Pcm24 / Float32)
- [x] Android-модуль `app/` (Compose UI + JNI + Google Oboe) и компенсация задержки

### M2: Timeline & Rhythm (завершён, v0.2.0-m2)

- [x] Сэмпл-точный метроном в C++ и сетка BPM
- [x] Многодорожечная запись (overdub) на вооружённую дорожку, реальный `dsp::Mixer` и поканальные Peak Meters
- [x] Экспорт микса в WAV (24-bit PCM / 32-bit Float) в `Downloads/MyAndroidDAW/`
- [x] Отображение волн, перемещение и обрезка клипов на Compose Canvas
- [x] Монтаж на таймлайне: **Move + Snap**, неразрушающий **Trim**, **Split** по playhead, **Pinch-to-Zoom**, до 16 клипов на дорожку
- [x] История **Undo / Redo** (до 10 шагов) с ресинхронизацией `AudioEngine`
- [x] Сохранение и загрузка проектов (JSON + WAV) с автосохранением и автозагрузкой последнего проекта

### M3: DSP Effects (завершён, v0.3.0-m3) — 132 юнит-тестов core-dsp

- [x] `BiquadFilter` (RBJ, DF2T, моно/стерео), `ChannelEq` (HPF + 3 полосы) и `MasterLimiter` в `core-dsp` — [Spec 007](docs/specs/007-channel-eq-master-limiter.md)
- [x] Обратно совместимое подключение EQ и Limiter в `OfflineMixdown` (экспорт WAV)
- [x] Подключение EQ/Limiter в живой микшер и индикатор GR — [Spec 008](docs/specs/008-realtime-fx-ui-persistence.md)
- [x] Стерео-реверб send bus (8 comb + 4 allpass, пост-фейдерные посылки, пресеты, экспорт хвоста) — [Spec 009](docs/specs/009-send-reverb-bus.md)
- [ ] Parametric EQ, Compressor, Reverb
- [x] График АЧХ в UI (`sampleChannelEqCurve` через JNI), JSON-персистентность FX в проектах, оффлайн-миксдаун с эффектами
- [ ] JSON-пресеты эффектов (импорт/экспорт пользовательских пресетов)

### M4: Smart Mixing, Vocal Assistant & Overdubbing (`0.4.1-m4`, рабочий релиз)

- Запись поверх существующих дорожек (full-duplex overdubbing). Метроном слышен только на выходе и не подмешивается в записываемый WAV. Позиция дубля учитывает автоматическое выравнивание задержки и ручную поправку.
- Спектральный анализ FFT/LTAS выявляет проблемные зоны вокала. PitchTracker (YIN/MPM) показывает высоту и отклонение в центах на Piano Roll.
- Smart Mixing: Dynamic EQ, разделение вокала и синтезатора в режимах Static Carve и `SidechainDynamic`, SmartReverb с фильтрами на wet-сигнале, pre-delay и ducking.
- Четыре заводских пресета стиля (JSON v4) с регулировкой intensity от 0 до 200%. Воспроизведение и экспорт используют общий `SignalPath`.
- Импорт и экспорт WAV. Проектная частота — **48 кГц**; импорт пересчитывает частоту автоматически. Старые проекты открываются, но ранее сохранённые WAV другой частоты нужно импортировать повторно.

Реализация M4 завершена, все 35 замечаний итогового аудита закрыты. Минимальная
ручная приёмка Go/No-Go — 5/5 PASS; владелец разрешил начать M5. Это рабочий
релиз по результатам программной приёмки, а не заявление о полной аппаратной
приёмке: расширенные E2E/HIL-проверки продолжаются параллельно с M5. Сохранён
полный чек-лист из 55 сценариев. Детали и открытые критерии: [Go/No-Go](docs/qa/runs/test-run-m4-go-no-go.md),
[план M4 RC1](docs/qa/runs/test-run-m4-rc1.md) и [E2E-сессии](docs/E2E_SESSIONS.md).

### M5: Adaptive Acoustics & Voice-Driven Arrangement

- [ ] **M5: Adaptive Acoustics & Voice-Driven Arrangement** — [инженерная спецификация](docs/M5_ADAPTIVE_ACOUSTICS.md)
- [ ] VoiceMasterMicroTuner: обратный автотюн, `Fusion ↔ Friction`, Just Intonation
- [ ] TimbralMirror: комплементарный тембр по регистру вокала (Chest ↔ Falsetto)
- [ ] SympatheticResonator: «живая дека» из 4–8 резонаторов на активные ноты, октавы и квинты
- [ ] BreathGrooveAndGlue: inverse sidechain, BPM/вибрато-модуляция и нелинейная склейка с 2× oversampling
- [ ] GhostHarmony: призрачная терция/секста на -24…-30 дБ для аранжировки и развития слуха
- [ ] M5 Studio Panel и составной JSON-пресет schema v5

### M6: Voice-to-Control Engine

- [ ] **M6: Voice-to-Control Engine** — [инженерная спецификация](docs/M6_VOICE_TO_CONTROL.md)
- [ ] PitchToDroneFollower: высота вокала → басовый дрон/квинта с deadband ±35 ¢ и удержанием 60–100 мс
- [ ] VowelFormantTracker: гласная `У → О → А → И` → `Vowel CC` с банком из 5 biquad-полос и Sample-and-Hold
- [ ] BreathUnvoicedDetector: ZCR + spectral flatness + апериодичность YIN → гейт дыхания для ASMR/воздуха/реверба
- [ ] ModulationMatrix: до 16 слотов `Source → Target` с глубиной, кривой, slew rate и clamp
- [ ] M6 Studio Panel и единый JSON-пресет schema v6 (совместим с M3–M5)

### M7: Proximity & Texture Layer

- [ ] **M7: Proximity & Texture Layer** — [инженерная спецификация](docs/M7_PROXIMITY_TEXTURE.md)
- [ ] NearFieldFilter: near-field модель (distance/azimuth/proximity/air/width, опциональный binaural lite) как измеримый параметр близости
- [ ] DistanceWidthMeter: ширина стереообраза, ILD, спектральный наклон → индекс близости 0…1
- [ ] NearFieldAutomation: медленный parallax distance/azimuth (0.05–0.2 Гц, BPM-sync)
- [ ] RoughnessTuning: кривые диссонанса Sethares → микро-подстройка ±50 ¢
- [ ] VocalAutoLevel: мягкий auto-gain ±3–6 dB по огибающей
- [ ] GrainTexture: гранулятор (Clouds-референс), Hann-окна, bounded voices
- [ ] GhostPad: Paulstretch-слой −30…−24 дБ с гейтом по огибающей
- [ ] SympatheticResonator+: per-voice structure/brightness/damping, ADAA drive, IR-настройка
- [ ] GhostHarmonyV2: implied harmony на Витерби (горизонт 2–4 кадра)
- [ ] M7 Studio Panel «Near-field» и JSON-пресет с блоками `nearField`/`texture`

## Запуск тестов `core-dsp` локально

Модуль `core-dsp` не требует Android SDK — достаточно CMake 3.22+ и компилятора с поддержкой C++20:

```bash
cmake -S core-dsp -B build -DCMAKE_BUILD_TYPE=Release -DCORE_DSP_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## Документация

- [PRD — требования к продукту](docs/PRD.md)
- [Архитектура и потоки данных](docs/ARCHITECTURE.md)
- [Дизайн интерфейса (UI/UX)](docs/UI_DESIGN.md)
- [Стратегия тестирования и Quality Gates](docs/TEST_STRATEGY.md)
- [Онлайн-отчёт тестов (Allure Report)](https://obuhow.github.io/MyAndroidDAW/)
- [HIL checklist — приёмка на Xiaomi Pad 7 + Scarlett Solo](docs/HIL_CHECKLIST.md)
- [Test Run #002 — Targeted Retest BUG-001](docs/qa/runs/test-run-m1-002.md)
- [Test Run #003 — M2 Functional & HIL Acceptance](docs/qa/runs/test-run-m2-003.md)
- [Test Run #004 — M3 Functional & HIL Acceptance](docs/qa/runs/test-run-m3-004.md)
- [Changelog](CHANGELOG.md)
- [M4 Smart Mixing Specification](docs/M4_SMART_MIXING.md)
- [M5 Adaptive Acoustics Specification](docs/M5_ADAPTIVE_ACOUSTICS.md)
- [M6 Voice-to-Control Specification](docs/M6_VOICE_TO_CONTROL.md)
- [M7 Proximity & Texture Specification](docs/M7_PROXIMITY_TEXTURE.md)
- [Spec 003 — Sample-Accurate Metronome & BPM Grid](docs/specs/003-metronome-bpm-grid.md)
- [Spec 004 — Studio UI Shell & Real-Time Metronome](docs/specs/004-studio-ui-metronome.md)
- [Spec 005 — Multi-Track Recording, Real-Time Mixer & WAV Export](docs/specs/005-multitrack-mixer-export.md)
- [Spec 006 — Timeline Editing, Undo/Redo, Project Save/Load & Transport Ergonomics](docs/specs/006-timeline-editing-project-save.md)
- [Spec 007 — Channel EQ (HPF + 3-Band) & Master Limiter](docs/specs/007-channel-eq-master-limiter.md)
- [Spec 008 — Real-Time Channel EQ & Master Limiter Integration, Mixer FX UI & Project Persistence](docs/specs/008-realtime-fx-ui-persistence.md)
- [Spec 009 — Send FX Bus: Stereo Algorithmic Reverb](docs/specs/009-send-reverb-bus.md)
- [Архитектурные решения (ADR)](docs/adr/)
- [Правила для AI-агентов](AGENTS.md)

## QA & Quality Gates

CI проверяет форматирование C++, сборку с `-Werror`, GoogleTest в Release, ASan/UBSan и TSan, сборку Android APK и Kotlin-тесты (JUnit). Аппаратная приёмка выполняется отдельно на Xiaomi Pad 7 + Focusrite Scarlett Solo 3rd Gen. Подробности — в [Test Strategy](docs/TEST_STRATEGY.md) и [HIL checklist](docs/HIL_CHECKLIST.md).

**Allure Report:** [история прогонов `main`](https://obuhow.github.io/MyAndroidDAW/).
Для кандидата M4 используйте отчёт и JUnit XML прогона CI его ветки.
