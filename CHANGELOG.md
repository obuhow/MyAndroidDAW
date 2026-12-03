# Changelog

Все значимые изменения проекта фиксируются в этом файле.

Формат основан на [Keep a Changelog](https://keepachangelog.com/ru/1.1.0/), проект следует [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- **core-dsp — стерео-реверб send bus (Spec 009):** `dsp::StereoReverb` — алгоритмический Freeverb (8 comb + 4 allpass на канал, стерео-разнос, ширина/демпфирование/room size), 100 % wet-процессор для параллельной send-шины; экспорт хвоста реверба в WAV (+3 с кап, порог −72 dBFS).
- **app/ — живой send bus (Spec 009):** пост-фейдерная посылка каждой дорожки (`trackReverbSend_`, lock-free атомики) в сумме с `mixBlock`; wet-return умножается на мастер-гейн до лимитера — экспорт `OfflineMixdown` звучит 1-в-1 с живым микшером.
- **app/ — Mixer UI (Spec 009):** слайдер **Rev** в каждом канальном стрипе (0–100 %, двойной тап — сброс) и кнопка **Rev** в Master-секции с диалогом **MasterReverbDialog** (тумблер Enabled, пресеты Vocal Plate / Small Room / Hall, Room / Damping / Width / Return, Reset).
- **app/ — Undo/Redo и персистентность реверба (Spec 009):** посылки и параметры реверба фиксируют один шаг истории по завершении жеста, хранятся в `project.json` (`reverbSend` в дорожках, `masterReverb` в корне); старые проекты без этих полей загружаются с выключенным ревербом.
- **app/ — реалтайм-интеграция FX (Spec 008):** `dsp::ChannelEq` (16 дорожек) и `dsp::MasterLimiter` подключены к живому `AudioEngine` через lock-free атомики; цепочка `onAudioReady`: клипы дорожек → поканальный EQ → `mixBlock` → мастер-лимитер (до метронома) → метроном/кламп. `reset()` фильтров выполняется безопасно на аудиопотоке по флагу `fxResetRequested_` при остановке, Rewind и перемотке.
- **app/ — Mixer FX UI:** кнопка **EQ** в каждом канальном стрипе и модальная шторка **ChannelEqSheet** (тумблер On/Off, Reset, живой график АЧХ по 64 точкам из настоящего `dsp::ChannelEq::magnitudeDbAt` через JNI, HPF + Low/Mid/High слайдеры); кнопка **Lim** и шкала **GR** (янтарная, 0..−12 dB сверху вниз) в Master-секции с диалогом **MasterLimiterDialog** (Ceiling / Release / Reset).
- **app/ — Undo/Redo и персистентность FX:** слайдеры EQ/лимитера фиксируют один шаг истории по завершении жеста (`onDragEnd`), тумблеры и Reset — сразу; EQ хранится в каждой дорожке и `masterLimiter` в корне `project.json`; старые проекты M2 без этих полей загружаются с выключенными эффектами.
- **app/ — экспорт WAV 1-в-1:** `exportMixToWav` передаёт EQ каждого клипа (наследуется от дорожки) и параметры лимитера в `dsp::OfflineMixdown`, поэтому экспорт звучит идентично живому воспроизведению.

### Changed

- GR-метр доступен через поллинг `getMasterGainReductionDb()` вместе с остальной телеметрией (~30 Гц, вне audio callback).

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
