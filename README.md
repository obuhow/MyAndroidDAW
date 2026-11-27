# Android DAW

Нативная Android DAW для многодорожечной записи, базового монтажа и сведения через USB Audio Class 2.0 интерфейсы. Цель проекта — надёжная запись и воспроизведение на планшете в альбомной ориентации, с аппаратным Direct Monitor и собственным переносимым DSP-ядром.

> **Статус:** начальный каркас репозитория. M1–M3 ещё не реализованы. В `app/` пока нет Android-приложения; текущий CI проверяет конфигурацию/сборку C++-каркаса и допускает отсутствие зарегистрированных тестов. Первый модуль и его GoogleTest появятся в M1.

## Целевая платформа

- Планшет: Xiaomi Pad 7, Android 14+.
- Аудиоинтерфейс: Focusrite Scarlett Solo 3rd Gen, подключение через системный USB Audio Class 2.0 стек Android/Oboe; собственный USB-драйвер не разрабатывается.
- Целевой формат проекта/экспорта: 48 kHz; оффлайн-экспорт — WAV PCM 24-bit / 48 kHz.
- Запись входов: Oboe stereo input разводится как Mono In 1 (левый канал), Mono In 2 (правый канал) или Stereo In 1-2.

## Стек

- Kotlin, Jetpack Compose — UI и прикладная логика.
- JNI — управляющая граница Kotlin/native; вызовы только вне audio callback.
- C++20, Google Oboe — нативный duplex audio engine.
- Чистый C++20 в `core-dsp/` — собственные EQ, compressor, limiter и reverb; без Android SDK.
- CMake + GoogleTest — Linux-сборка и будущие unit-тесты DSP.
- GitHub Actions — начальный CI для `core-dsp`.

## Архитектура

```text
Compose UI → Kotlin Domain/State → JNI control bridge → Oboe Audio Engine
                                                        └→ core-dsp
Audio callback ⇄ preallocated lock-free SPSC queues ⇄ Disk I/O / control
```

Аудиопоток не выполняет аллокаций, блокировок, файлового I/O или JNI. Live input мониторится аппаратным Direct Monitor интерфейса; приложение отвечает за запись входа и воспроизведение минуса/метронома.

Подробности: [PRD](docs/PRD.md) · [Архитектура](docs/ARCHITECTURE.md)

## Структура репозитория

```text
.github/workflows/   GitHub Actions
app/                 будущий Android/Kotlin/Compose модуль
core-dsp/
  include/dsp/       публичные заголовки DSP
  src/               реализация DSP
  tests/             GoogleTest (первый тест добавится в M1)
  CMakeLists.txt     независимая Linux-сборка core-dsp
docs/                продуктовые требования и техническая архитектура
```

## План — вертикальные срезы

- [ ] **M1 — Audio Core:** Oboe duplex, Focusrite input routing, latency compensation, 2+ дорожки, playback, асинхронная запись и экспорт сырого WAV, Linux CI `core-dsp`.
- [ ] **M2 — Timeline & Rhythm:** BPM grid, сэмпл-точный C++ метроном, waveform, неразрушающее редактирование клипов в Compose Canvas, проект JSON + WAV.
- [ ] **M3 — Mixing & Presets:** Parametric EQ, feed-forward compressor, lookahead master limiter, reverb, JSON-пресеты, оффлайн WAV 24-bit/48 kHz, полное DSP-покрытие GoogleTest.

Критерии готовности каждого этапа перечислены в [PRD](docs/PRD.md).

## Сборка и тестовая конфигурация `core-dsp` на Linux

Требуются CMake 3.22+, компилятор с поддержкой C++20, Git и доступ к GitHub при включённой опции тестов (GoogleTest загружается через CMake FetchContent). Например, Ubuntu:

```bash
sudo apt update
sudo apt install -y build-essential cmake git
cmake -S core-dsp -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
```

Опция `CORE_DSP_BUILD_TESTS` по умолчанию выключена. CI включает её и проверяет тесты через CTest; пока тестовые исходники не добавлены, `--no-tests=ignore` позволяет workflow успешно завершить CTest без зарегистрированных тестов:

```bash
cmake -S core-dsp -B /tmp/core-dsp-check -DCORE_DSP_BUILD_TESTS=ON
cmake --build /tmp/core-dsp-check --parallel
ctest --test-dir /tmp/core-dsp-check --output-on-failure --no-tests=ignore
```

После добавления первого GoogleTest в M1 тестовый target будет включён в `core-dsp/CMakeLists.txt`. Android-приложение и Gradle wrapper пока отсутствуют; поэтому Android-команды сборки и тестовый Kotlin job оставлены на будущее.
