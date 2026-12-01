# Spec 001: Android App Scaffold, Oboe AudioEngine & README Badge Fix

* **Milestone:** M1 (Audio Core)
* **Branch:** `feat/001-app-oboe-scaffold`
* **Status:** Ready for implementation

## 1. Цель
Создать минимальный рабочий Android-модуль `app/` (Kotlin + Jetpack Compose + NDK/CMake) с подключением `core-dsp` и Google Oboe, чтобы можно было собрать debug APK, установить его на Xiaomi Pad 7 и проверить реальную запись/воспроизведение с Focusrite Scarlett Solo 3rd Gen (с выбором `Mono In 1`, `Mono In 2`, `Stereo 1-2` и замером задержки). Заодно исправить ссылку на бейдж CI в `README.md` (`obuhow/android-daw` → `obuhow/MyAndroidDAW`).

## 2. Область работ (Scope)

### 2.1. Фикс `README.md`
* Заменить `obuhow/android-daw` на `obuhow/MyAndroidDAW` в URL бейджа CI.

### 2.2. Gradle и NDK (`app/` + корень)
* Gradle Kotlin DSL: `settings.gradle.kts`, корневой `build.gradle.kts`, `gradle.properties` (`android.useAndroidX=true`, `android.prefab=true`), Gradle Wrapper (8.9+).
* `app/build.gradle.kts`: `namespace = "com.daw"`, `compileSdk = 35`, `minSdk = 29`, `targetSdk = 35`, Jetpack Compose, Prefab, `com.google.oboe:oboe:1.9.3`.
* `externalNativeBuild.cmake`: `app/src/main/cpp/CMakeLists.txt`, `-DCMAKE_CXX_STANDARD=20`, `-DCORE_DSP_BUILD_TESTS=OFF`, `abiFilters("arm64-v8a", "x86_64")`.

### 2.3. Нативный слой (`app/src/main/cpp/`)
* `CMakeLists.txt`: подключает `core-dsp` (`add_subdirectory`) и `oboe::oboe` (`find_package(oboe REQUIRED CONFIG)`), собирает `libdaw_engine.so`.
* `AudioEngine` (`AudioEngine.h` / `AudioEngine.cpp`):
  * **Запись (Input Stream):** Oboe `Direction::Input`, `LowLatency`, `Exclusive`, `Float`, `Stereo`, `Unprocessed`. В `onAudioReady`: `dsp::InputRouter::routeToInterleaved(...)` → `dsp::SpscRingBuffer<float>` + расчёт пика в `std::atomic<float>`.
  * **Disk I/O Thread:** фоновый `std::thread`, читающий из `SpscRingBuffer` и пишущий в `dsp::WavWriter` (`Pcm24`, 1 ch для Mono / 2 ch для Stereo).
  * **Воспроизведение (Output Stream):** фоновый поток читает WAV через `dsp::WavReader` в выходной `SpscRingBuffer`, Oboe `Direction::Output` (`LowLatency`, `Float`, `Stereo`) отдаёт звук.
  * **Задержка:** `getEstimatedLatencyMs()` через `stream->calculateLatencyMillis()` / `getTimestamp(CLOCK_MONOTONIC)` + `std::atomic<float> manualLatencyOffsetMs_`.
  * **Устойчивость:** `onErrorAfterClose` корректно останавливает/переоткрывает поток при отключении USB-карты.
* `JniBridge.cpp`: тонкий мост для `com.daw.audio.AudioEngineBridge`:
  * `nativeCreate(): Long`, `nativeDestroy(handle: Long)`
  * `nativeStartRecording(handle: Long, filePath: String, inputSource: Int): Boolean`, `nativeStopRecording(handle: Long)`
  * `nativeStartPlayback(handle: Long, filePath: String): Boolean`, `nativeStopPlayback(handle: Long)`
  * `nativeGetInputPeak(handle: Long): Float`
  * `nativeGetEstimatedLatencyMs(handle: Long): Double`, `nativeSetManualLatencyOffsetMs(handle: Long, offsetMs: Float)`

### 2.4. Kotlin & Compose UI (`app/src/main/java/com/daw/`)
* `AndroidManifest.xml`: `RECORD_AUDIO`, `screenOrientation="landscape"`.
* `audio/AudioEngineBridge.kt`: загрузка `daw_engine`, enum `InputSource(MONO_IN_1, MONO_IN_2, STEREO_IN_1_2)`.
* `MainActivity.kt` (M1 Test Harness):
  * Запрос разрешения `RECORD_AUDIO`.
  * Список входных аудиоустройств (`AudioManager.getDevices(GET_DEVICES_INPUTS)`).
  * Выбор входа (`Mono In 1 (XLR)` / `Mono In 2 (Inst)` / `Stereo 1-2`).
  * Кнопки **Record / Stop** (пишет в `getExternalFilesDir(null)/take_latest.wav`) и **Play / Stop**.
  * Живой Peak Meter (опрос каждые 33 мс).
  * Отображение `Estimated Latency (ms)` + слайдер ручной поправки (`-50..+100 ms`).

## 3. Ограничения
* Внутри `onAudioReady` строго запрещены аллокации, мьютексы, I/O и JNI-вызовы (см. `AGENTS.md`).
* `core-dsp` остаётся независимым от Android и продолжает проходить все тесты на Linux.
* C++ код отформатирован по `.clang-format`.

## 4. Критерии приёмки (Acceptance Criteria)
1. Бейдж CI в `README.md` указывает на `obuhow/MyAndroidDAW`.
2. `core-dsp` собирается и проходит `ctest` (Release + ASan/UBSan + TSan) без ошибок и предупреждений (`-Werror`).
3. `clang-format --dry-run --Werror` проходит по всем `.h`/`.cpp` файлам в `core-dsp/` и `app/src/main/cpp/`.
4. Если на машине есть Android SDK/NDK — `./gradlew assembleDebug` собирает APK без ошибок (если SDK нет — в отчёте указано, что именно нужно доустановить).
5. `git status` чистый, `local.properties` и артефакты сборки в `.gitignore`.
