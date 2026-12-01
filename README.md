# Android DAW

Нативная Android DAW для многодорожечной записи, базового монтажа и сведения через USB Audio Class 2.0 интерфейсы. Цель проекта — надёжная запись и воспроизведение на планшете в альбомной ориентации, с аппаратным Direct Monitor и собственным переносимым DSP-ядром.

> **Статус:** этап M1 в работе. В `core-dsp` реализованы lock-free SPSC RingBuffer, real-time `InputRouter` и фоновые `WavWriter`/`WavReader` для PCM24 и IEEE Float32. Oboe duplex engine, управление транспортом и запись дорожек ещё предстоит реализовать; Android-модуль `app/` пока пуст.

## Целевая платформа

- Планшет: Xiaomi Pad 7, Android 14+.
- Аудиоинтерфейс: Focusrite Scarlett Solo 3rd Gen, подключение через системный USB Audio Class 2.0 стек Android/Oboe; собственный USB-драйвер не разрабатывается.
- Целевой формат проекта/экспорта: 48 kHz; оффлайн-экспорт — WAV PCM 24-bit / 48 kHz.
- Запись входов: Oboe stereo input разводится как Mono In 1 (левый канал), Mono In 2 (правый канал) или Stereo In 1-2.

## Стек

- Kotlin, Jetpack Compose — UI и прикладная логика.
- JNI — управляющая граница Kotlin/native; вызовы только вне audio callback.
- C++20, Google Oboe — нативный duplex audio engine.
- Чистый C++20 в `core-dsp/` — SPSC RingBuffer, маршрутизация входов, WAV I/O и будущие DSP-модули; без Android SDK.
- CMake static library + GoogleTest — Linux-сборка и unit-тесты DSP/audio utilities.
- GitHub Actions — CI для `core-dsp` с обязательным обнаружением и запуском тестов.

## Архитектура

```text
Compose UI → Kotlin Domain/State → JNI control bridge → Oboe Audio Engine
                                                        └→ core-dsp
Audio callback ⇄ preallocated lock-free SPSC queues ⇄ Disk I/O / control
```

Аудиопоток не выполняет аллокаций, блокировок, файлового I/O или JNI. Live input мониторится аппаратным Direct Monitor интерфейса; приложение отвечает за запись входа и воспроизведение минуса/метронома.

Подробности: [PRD](docs/PRD.md) · [Архитектура](docs/ARCHITECTURE.md)

## Инженерные документы

- [Контракт для AI-агентов](AGENTS.md)
- [Архитектурные решения (ADR)](docs/adr/)

## Структура репозитория

```text
.github/workflows/   GitHub Actions
app/                 будущий Android/Kotlin/Compose модуль
core-dsp/
  include/dsp/       RingBuffer, InputRouter и WavFile API
  src/               WAV reader/writer implementation
  tests/             GoogleTest для RingBuffer, InputRouter и WAV I/O
  CMakeLists.txt     независимая Linux-сборка core-dsp
docs/                продуктовые требования и техническая архитектура
```

## План — вертикальные срезы

- [ ] **M1 — Audio Core:** Oboe duplex, Focusrite input routing, latency compensation, 2+ дорожки, playback, асинхронная запись и экспорт сырого WAV, Linux CI `core-dsp`.
- [ ] **M2 — Timeline & Rhythm:** BPM grid, сэмпл-точный C++ метроном, waveform, неразрушающее редактирование клипов в Compose Canvas, проект JSON + WAV.
- [ ] **M3 — Mixing & Presets:** Parametric EQ, feed-forward compressor, lookahead master limiter, reverb, JSON-пресеты, оффлайн WAV 24-bit/48 kHz, полное DSP-покрытие GoogleTest.

Критерии готовности каждого этапа перечислены в [PRD](docs/PRD.md).

## Сборка и тесты `core-dsp` на Linux

Требуются CMake 3.22+, компилятор с поддержкой C++20, Git и доступ к GitHub (GoogleTest загружается через CMake FetchContent при включённой опции тестов). Например, Ubuntu:

```bash
sudo apt update
sudo apt install -y build-essential cmake git
cmake -S core-dsp -B build -DCMAKE_BUILD_TYPE=Release -DCORE_DSP_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

`CORE_DSP_BUILD_TESTS` по умолчанию выключена; CI и локальный тестовый запуск должны явно включать её. Сейчас suite содержит 20 GoogleTest cases: SPSC FIFO/wrap-around и передача 1 000 000 элементов, маршрутизация Mono/Stereo, а также Float32/PCM24 WAV round-trip, chunk parsing и seek.
