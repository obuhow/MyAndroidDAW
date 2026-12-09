# Changelog

Все значимые изменения проекта фиксируются в этом файле.

Формат основан на [Keep a Changelog](https://keepachangelog.com/ru/1.1.0/), проект следует [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.4.0-m4-rc1]

Кандидат M4 (Specs 010–014). Релизная приёмка на устройстве открыта.

### Добавлено

- **Запись и overdubbing:** запись при воспроизведении проекта, метроном только на выходе, автоматическая и ручная компенсация задержки.
- **Анализ вокала и интонации:** спектр FFT и LTAS, подсказки по проблемным частотам, PitchTracker с кривой интонации на Piano Roll.
- **Smart Mixing:** Dynamic EQ, Static Carve, `SidechainDynamic` и SmartReverb с wet EQ, pre-delay и ducking.
- **Factory presets:** четыре пресета стиля (JSON v4), управление intensity в диапазоне 0–200%.

### Изменено

- **Live/Export:** общий `SignalPath` применяет эффекты и стиль при воспроизведении и экспорте WAV.
- **Проекты и Undo/Redo:** восстановление ролей, EQ и стиля; жесты и сбросы объединены в операции редактирования с автосохранением. Старые проекты открываются; ранее сохранённые WAV не на 48 кГц нужно импортировать повторно.

### Исправлено

- **Concurrency и RT ownership:** согласованные публикации клипов, спектра и телеметрии; аудиопоток владеет состоянием транспорта, которое использует callback. Неудачные дубли отклоняются, успешные завершаются один раз.
- **JNI lifecycle и WAV import/export:** проверяемые токены владения, валидация на JNI-границе, длительные I/O операции вне блокировки engine и публикация результата после завершения записи.

### Проверки

- **Автоматизированное тестирование:** Linux Release, ASan/UBSan и TSan, production AudioEngine host harness, Android debug APK для arm64-v8a/x86_64 и Kotlin-тесты с JUnit XML в CI. Статус сквозных Android и HIL-проверок — в [отчёте кандидата](docs/reports/M4-FINAL-FIX-7.md).

## [0.4.1-m4] - 2026-12-09

Рабочий релиз M4 после программной приёмки и короткого Go/No-Go 5/5 PASS.
Все 35 замечаний итогового аудита закрыты; владелец разрешил переход к M5.
Полная аппаратная приёмка не заявляется: расширенные E2E/HIL-сессии
продолжаются параллельно. Полный 55-сценарный чек-лист сохранён.

### Добавлено

- Full-duplex overdubbing; метроном только в output; автоматическая и ручная компенсация задержки.
- FFT/LTAS-анализ, Dynamic EQ, Static Carve, SidechainDynamic и SmartReverb.
- PitchTracker и Piano Roll; четыре factory style presets, intensity 0–200% и A/B.
- Общий Live/Export SignalPath, WAV Import/Export, сохранение проектов и Undo/Redo.

### Исправлено и улучшено

- Стабильность Android/JNI и обработка ошибок; исправлены RT races и безопасное владение состоянием.

### Известное ограничение

- Проектная частота — 48 кГц; WAV иной частоты в старых проектах может потребовать повторного импорта.

## [0.3.0-m3] - 2026-12-03

Итоги этапа **M3 (DSP Effects)** — Specs 007–009. Финальная приёмка: [Test Run #004](docs/qa/runs/test-run-m3-004.md) — 7/7 PASS, регрессий M1/M2 нет.

### Added

- **core-dsp:** `BiquadFilter` (RBJ, DF2T, защита от денормалов), поканальный `ChannelEq` (HPF + 3-band + `magnitudeDbAt`), zero-latency стерео-линкованный `MasterLimiter` (`lastGainReductionDb`), алгоритмический `StereoReverb` (Freeverb, 8 comb + 4 allpass/канал) и полная поддержка цепочки FX + хвоста реверберации в `OfflineMixdown` (123/123 юнит-тестов под Release `-Werror`, ASan+UBSan и TSan).
- **app/ — lock-free интеграция FX (Specs 007–009):** `ChannelEq`, StereoReverb Send Bus и `MasterLimiter` подключены к `AudioEngine::onAudioReady` через lock-free атомики; новые JNI-контракты; цепочка клипы дорожек → поканальный EQ → `mixBlock` → мастер-лимитер (до метронома) → метроном/кламп; безопасный `reset()` фильтров по флагу `fxResetRequested_`.
- **app/ — Mixer FX UI (Specs 007–009):** `ChannelEqSheet` с живой кривой АЧХ, `MasterLimiterDialog` + шкала GR, слайдеры **Rev** и `MasterReverbDialog` с пресетами Vocal Plate / Small Room / Hall.
- **app/ — персистентность и Undo/Redo FX:** сохранение EQ, `reverbSend`, `MasterLimiter` и `MasterReverb` в `project.json` с обратной совместимостью M2 и участие в Undo/Redo (1 шаг на жест).
- **app/ — экспорт WAV 1-в-1:** `OfflineMixdown` применяет поканальный `ChannelEq`, шину `StereoReverb` (с плавным затуханием хвоста) и `MasterLimiter`.
- **QA:** протокол приёмки [docs/qa/runs/test-run-m3-004.md](docs/qa/runs/test-run-m3-004.md).

### Changed

- GR-метр доступен через поллинг `getMasterGainReductionDb()` вместе с остальной телеметрией (~30 Гц, вне audio callback).

### Fixed

- Устранено удаление ранее записанных клипов при дозаписи новых дублей на той же дорожке (фикс `12c5f2f`); добавлена явная проверка лимита 16 клипов на дорожку.

## [0.2.0-m2] - 2026-12-03

Итоги этапа **M2 (Timeline & Rhythm)** — Specs 003–006. Финальная приёмка: [Test Run #003](docs/qa/runs/test-run-m2-003.md) — 9/9 PASS, регрессий M1 нет.

### Added

- **core-dsp:** `TempoGrid` с размерами такта 1/1, 3/4, 4/4, 6/8 и lock-free сэмпл-точный `Metronome` (Spec 003); поддержка `startFrame` / `trimStartFrames` / `lengthFrames` в `dsp::OfflineMixdown` — оффлайн-микс учитывает смещение и обрезку клипов (обратно совместимо). Всего 90 юнит-тестов GoogleTest, проходящих под Release `-Werror`, ASan+UBSan и TSan.
- **app/ — Studio Minimalism UI (Spec 004):** переключатель `[ Timeline | Mixer ]`, модальная шторка Audio & USB Diagnostics, `WindowInsets.safeDrawing`; увеличенные кнопки транспорта (Rewind / Play / Stop / Record, `TopTransportBar` 64 dp).
- **app/ — многодорожечный овердаббинг (Spec 005):** запись строго на вооружённую дорожку (Arm Rec, до 16 клипов на дорожку, имена `track_<id>_take_<timestamp>.wav`), остальные дорожки и метроном звучат в мониторе; реальная огибающая волны (256 бинов, пересчёт из WAV на `Dispatchers.IO`).
- **app/ — живой микшер (Spec 005):** `dsp::Mixer` с Gain / Pan / Mute / Solo / Master Gain без блокировок, поканальные и мастер Peak Meters из `onAudioReady`; экспорт микса в `Downloads/MyAndroidDAW/` через `dsp::OfflineMixdown` и `MediaStore.Downloads` (24-bit PCM / 32-bit Float).
- **app/ — монтаж клипов (Spec 006):** перетаскивание с привязкой к сетке (**Move + Snap**, Beat / HalfBeat по зуму), неразрушающая обрезка краёв (**Trim**), нарезка по playhead (**Split**), масштабирование щипком (**Pinch-to-Zoom**, 12–96 dp на долю); геометрия клипа атомарная, PCM публикуется через атомарный указатель с retire-протоколом — правки без остановки транспорта.
- **app/ — скраббинг playhead:** тап/перетаскивание playhead на линейке тактов и ручной ввод Bar.Beat.Tick из шапки с автопрокруткой; старт Play/Record с выставленной позиции.
- **app/ — Undo / Redo (до 10 шагов):** `UndoRedoManager<T>` и снимки `ProjectSnapshot`; непрерывные жесты фиксируют один шаг по завершении, Undo/Redo пересинхронизирует клипы, микс и темп с `AudioEngine`.
- **app/ — проекты в JSON:** `filesDir/projects/<projectId>/project.json` (`schemaVersion = 1`, встроенный `org.json`), автосохранение после правок и в `onStop`/`onPause`, автозагрузка последнего проекта при холодном старте, менеджер проектов (New / Save As / Rename / Open / Delete).
- **QA / CI:** публикация Allure Report на GitHub Pages (`gh-pages`) с историей трендов прогонов; `docs/UI_DESIGN.md`; протокол приёмки этапа [test-run-m2-003.md](docs/qa/runs/test-run-m2-003.md).

### Changed

- Эргономика транспорта: `TopTransportBar` вырос до `64 dp`, кнопки Rewind / Play / Stop / Record — `52 × 44 dp` с интервалом `10 dp`; добавлена кнопка `Projects`.
- Таймлайн: `Snap` / `Split` / `Del` вынесены в отдельную полосу `32 dp`, номера тактов рисуются у левого края такта, линейка и сетка канваса используют одинаковые `x = 0` и `scrollOffset`.
- Пилюля статуса USB оформлена как заметная кликабельная кнопка; `#FF453A` остался только на Rec.
- Диалог темпа дополнен размером `1/1`; сетка таймлайна пересчитывает число делений и ширину такта под активный `timeSignature`.

### Fixed

- Искажения при реальном воспроизведении моно-дорожек в `AudioEngine` (фикс `927f77e`).
- Конфликт жестов фейдеров Gain/Pan в `MixerScreen` — непрерывное перетаскивание больше не срабатывает рывками.
- Обрезка ширины таймлайна и перекрытие статус-баром HyperOS — корневой контейнер применяет `WindowInsets.safeDrawing`, таймлайн занимает полноэкранную ширину при любом зуме.
- Огибающая волны хранится для всего исходного файла клипа — обрезка и нарезка не растягивают и не «съезжают».
- Отсутствующий WAV-файл не роняет приложение: клип остаётся в проекте, но не даёт звука.
- Горизонтальный скролл таймлайна больше не перехватывается жестом монтажа: перетаскивается только выделенный клип.
- Автосохранение проекта атомарно (`Files.move` + `ATOMIC_MOVE`) и не может уничтожить файл; удаление открытого проекта переводит сессию в новый проект.

## [0.1.0-m1] - 2026-12-02

### Added

- Изолированное C++20 ядро `core-dsp`: lock-free `SpscRingBuffer`, `InputRouter`, `WavWriter`/`WavReader` (24-bit PCM / 32-bit Float), многодорожечный `Mixer` и `OfflineMixdown`. 63 юнит-теста GoogleTest проходят под Release, ASan+UBSan и TSan.
- Android-модуль `app/` (Kotlin, Jetpack Compose, JNI, Google Oboe) с M1 Test Harness UI, выбором USB-устройства, раздельным L/R Peak Meter и оценкой задержки (~30 мс).
- Инженерная и QA-инфраструктура: `AGENTS.md`, `.clang-format`, CI с санитайзерами и сборкой APK, `TEST_STRATEGY.md`, `HIL_CHECKLIST.md`, ADR 001–004 и протоколы HIL-прогонов #001–#002.

### Fixed

- BUG-001: устранена потеря изоляции каналов Focusrite Scarlett Solo 3rd Gen на Xiaomi Pad 7 (переход на `InputPreset::VoiceRecognition`, утечка ниже −100 dBFS; подтверждено в [Test Run #002](docs/qa/runs/test-run-m1-002.md)).
