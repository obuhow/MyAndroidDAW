# Changelog

Все значимые изменения проекта фиксируются в этом файле.

Формат основан на [Keep a Changelog](https://keepachangelog.com/ru/1.1.0/), проект следует [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.1.0-m1] - 2026-12-02

### Added

- Изолированное C++20 ядро `core-dsp`: lock-free `SpscRingBuffer`, `InputRouter`, `WavWriter`/`WavReader` (24-bit PCM / 32-bit Float), многодорожечный `Mixer` и `OfflineMixdown`. 63 юнит-теста GoogleTest проходят под Release, ASan+UBSan и TSan.
- Android-модуль `app/` (Kotlin, Jetpack Compose, JNI, Google Oboe) с M1 Test Harness UI, выбором USB-устройства, раздельным L/R Peak Meter и оценкой задержки (~30 мс).
- Инженерная и QA-инфраструктура: `AGENTS.md`, `.clang-format`, CI с санитайзерами и сборкой APK, `TEST_STRATEGY.md`, `HIL_CHECKLIST.md`, ADR 001–004 и протоколы HIL-прогонов #001–#002.

### Fixed

- BUG-001: устранена потеря изоляции каналов Focusrite Scarlett Solo 3rd Gen на Xiaomi Pad 7 (переход на `InputPreset::VoiceRecognition`, утечка ниже −100 dBFS; подтверждено в [Test Run #002](docs/qa/runs/test-run-m1-002.md)).
