# Changelog

Все значимые изменения проекта фиксируются в этом файле.

Формат основан на [Keep a Changelog](https://keepachangelog.com/ru/1.1.0/), проект следует [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Многодорожечная запись (overdub): нативный `AudioEngine` держит до 16 подготовленных WAV-клипов, запись идёт строго на вооружённую дорожку с уникальным именем `track_<id>_take_<timestamp>.wav`, остальные дорожки и метроном звучат в мониторе.
- Реальное сведение через `dsp::Mixer`: Gain / Pan / Mute / Solo каждой дорожки и Master Gain обновляются без блокировок, поканальные и мастер Peak Meters питаются значениями из `onAudioReady`.
- Реальный экспорт микса в `Downloads/MyAndroidDAW/` через `dsp::OfflineMixdown` и `MediaStore.Downloads` (24-bit PCM / 32-bit Float, диалог с длительностью и пиковым уровнем dBFS).
- `dsp::MixdownTrackSpec::startFrame` — обратно совместимое смещение дорожки на таймлайне для оффлайн-микса.

### Fixed

- Studio UI на Xiaomi Pad 7 (HyperOS): корневой контейнер применяет `WindowInsets.safeDrawing`, поэтому `TopTransportBar` больше не перекрывается статус-баром, а нижняя строка — полосой жестов.
- Пилюля статуса USB (`usb_status_pill`) оформлена как заметная кликабельная кнопка (фон `#252830`, рамка `1 dp` `#434957`, скругление-пилюля, зелёная/оранжевая точка, сокращённое имя устройства, `48k · XXms` и маркер `▾`); кнопка Stop нейтральна — `#FF453A` остался только на Rec.
- Таймлайн: `Snap` / `Split` / `Del` вынесены в отдельную полосу `32 dp`, номера тактов рисуются у левого края такта (`barStartX + 4 dp`), линейка и сетка канваса используют одинаковые `x = 0` и `scrollOffset`.
- Размер такта `1/1` добавлен в диалог темпа; `core-dsp` (`TempoGrid`, `Metronome`) принимает `denominator == 1`, сетка таймлайна пересчитывает число делений и ширину такта под активный `timeSignature`.
- Форма волны в клипе — реальная огибающая пиков: во время записи накапливаются значения `routedPeak`, после остановки точные 256 бинов пересчитываются из WAV-файла (24-bit PCM / 32-bit Float, учёт каналов) на `Dispatchers.IO`; тишина рисуется ровной центральной линией.

## [0.1.0-m1] - 2026-12-02

### Added

- Изолированное C++20 ядро `core-dsp`: lock-free `SpscRingBuffer`, `InputRouter`, `WavWriter`/`WavReader` (24-bit PCM / 32-bit Float), многодорожечный `Mixer` и `OfflineMixdown`. 63 юнит-теста GoogleTest проходят под Release, ASan+UBSan и TSan.
- Android-модуль `app/` (Kotlin, Jetpack Compose, JNI, Google Oboe) с M1 Test Harness UI, выбором USB-устройства, раздельным L/R Peak Meter и оценкой задержки (~30 мс).
- Инженерная и QA-инфраструктура: `AGENTS.md`, `.clang-format`, CI с санитайзерами и сборкой APK, `TEST_STRATEGY.md`, `HIL_CHECKLIST.md`, ADR 001–004 и протоколы HIL-прогонов #001–#002.

### Fixed

- BUG-001: устранена потеря изоляции каналов Focusrite Scarlett Solo 3rd Gen на Xiaomi Pad 7 (переход на `InputPreset::VoiceRecognition`, утечка ниже −100 dBFS; подтверждено в [Test Run #002](docs/qa/runs/test-run-m1-002.md)).
