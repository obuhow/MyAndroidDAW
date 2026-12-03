# Spec 005: Multi-Track Recording, Real-Time Mixer & WAV Export (`core-dsp` + `app/`)

* **Milestone:** M2 (Timeline & Rhythm)
* **Branch:** `feat/005-multitrack-mixer-export`
* **Status:** Implemented
* **Related:** `docs/UI_DESIGN.md`, `docs/specs/002-multitrack-mixer.md`, `docs/specs/004-studio-ui-metronome.md`

## 1. Цель
Реализовать полноценный многодорожечный цикл в **MyAndroidDAW**:
1. Выбор целевой дорожки для записи (**Arm Rec**) и многодорожечную запись (overdubbing — запись новой дорожки под метроном и уже записанные дорожки).
2. Воспроизведение до `dsp::kMaxTracks` дорожек в реальном времени через `dsp::Mixer::mixBlock` с живым управлением **Gain**, **Pan**, **Mute**, **Solo**, **Master Gain** и поканальными Peak Meters.
3. Реальный оффлайн-экспорт микса в WAV (`24-bit PCM` / `32-bit Float`) через `dsp::OfflineMixdown` с сохранением файла в пользовательское хранилище планшета (`Downloads/MyAndroidDAW/`).

## 2. Небольшое расширение `core-dsp` (обратно совместимое)
* В `dsp::MixdownTrackSpec` (`include/dsp/OfflineMixdown.h`, `src/OfflineMixdown.cpp`) добавить опциональное поле `size_t startFrame = 0;` (смещение начала дорожки на таймлайне в фреймах).
  * При `startFrame > 0` до наступления `startFrame` дорожка отдаёт тишину, затем читается с начала WAV-файла.
  * Существующие вызовы с `startFrame = 0` не ломаются.
* Добавить юнит-тест в `core-dsp/tests/OfflineMixdownTest.cpp` на экспорт дорожек с ненулевым `startFrame`.

## 3. Нативный слой (`AudioEngine` + `JniBridge`)

### 3.1. Многодорожечное воспроизведение и овердаббинг
* `AudioEngine` поддерживает до `dsp::kMaxTracks` (16) слотов дорожек.
* Для каждого слота хранятся:
  * **Атомарные параметры микса** (`gain`, `pan`, `muted`, `solo`) + глобальный `masterGain_` — обновляются из UI в реальном времени без блокировок.
  * **Атомарный поканальный пик** (`trackPeak_[i]`) — обновляется в `onAudioReady` после применения фейдера/Mute/Solo.
  * **Подготовленный аудиоклип/буфер дорожки** (PCM `float`, `channels` = 1 или 2, `startFrame`, `trimStartFrames`, `lengthFrames`), загружаемый из WAV **вне аудиопотока** (при остановке транспорта или до `startPlayback`/`startRecording`, без аллокаций и файлового I/O в `onAudioReady`).
* В выходном `onAudioReady` (строго lock-free, без аллокаций, мьютексов, I/O и JNI):
  1. Сформировать `TrackBufferView` и `TrackMixParams` на стеке для всех активных дорожек, попадающих в текущий диапазон `[playhead, playhead + numFrames)` (дорожка, на которую прямо сейчас идёт запись, не воспроизводится в этот момент).
  2. Вызвать `dsp::Mixer::mixBlock(...)` в предвыделенный стерео-буфер выхода.
  3. Подмешать метроном через `metronome_.mixIntoStereo(...)`.
  4. Обновить `playheadFrames_`, поканальные пики `trackPeak_[i]` и стерео-пики мастера `masterPeakLeft_` / `masterPeakRight_`.
* Во время `startRecording(...)`:
  * Входной поток Oboe пишет в **уникальный WAV-файл** целевой дорожки (`track_<id>_take_<timestamp>.wav`) с её выбранным `InputSource` (`Mono In 1`, `Mono In 2`, `Stereo 1-2`) и сохранённым дефолтом `InputPreset::VoiceRecognition` (`P6`).
  * Выходной поток Oboe одновременно воспроизводит все остальные дорожки (через `dsp::Mixer`) и метроном (овердаббинг).

### 3.2. JNI-контракт (`JniBridge.cpp` + `AudioEngineBridge.kt`)
* Управление дорожками и миксом:
  * `setTrackClip(trackIndex: Int, wavPath: String?, startFrame: Long, trimStartFrames: Long, lengthFrames: Long)` (загружает/обновляет или очищает аудио дорожки вне audio callback)
  * `setTrackMixParams(trackIndex: Int, gain: Float, pan: Float, muted: Boolean, solo: Boolean)`
  * `setMasterGain(gain: Float)`
  * `getTrackPeaks(count: Int): FloatArray`
* Экспорт микса:
  * `exportMixToWav(wavPaths: Array<String>, startFrames: LongArray, gains: FloatArray, pans: FloatArray, muted: BooleanArray, solo: BooleanArray, masterGain: Float, outputWavPath: String, formatId: Int): String` (вызывает `dsp::OfflineMixdown::exportMixToWav` и возвращает статус/ошибку + `framesWritten` и `peakLinear`).

## 4. Android UI (`StudioSession`, `TimelineScreen`, `MixerScreen`, `StudioDialogs`)

### 4.1. Выбор дорожки для записи (Arm Rec)
* Кнопка **Arm Rec (`●`)** на `TimelineScreen` и `MixerScreen` переключает целевую дорожку записи (radio-поведение: при активации `Arm` на Track 2 автоматически снимается `Arm` с Track 1, чтобы исключить случайную запись на две дорожки одновременно).
* При нажатии **Record**:
  * Запись идёт строго в **вооружённую (`isArmed`) дорожку** с использованием её `InputSource` (`In 1` / `In 2` / `St`) и начинается с текущей позиции `playheadFrames` (`startFrame`).
  * Если ни одна дорожка не вооружена, автоматически вооружается первая дорожка (или показывается статус в нижней строке).
  * Записанный WAV сохраняется с уникальным именем в директории сессии — запись на Track 2 не перезаписывает Track 1.
  * На `TimelineScreen` клип и живая волна (`LivePeakAccumulator`) рисуются именно на вооружённой дорожке.

### 4.2. Подключение `MixerScreen` и `TimelineScreen` к `dsp::Mixer`
* Изменение **Gain (фейдер)**, **Pan**, **Mute**, **Solo** на любой дорожке и **Master Fader** немедленно пробрасывается в `AudioEngine` через JNI (слышно в реальном времени при воспроизведении).
* **Peak Meters** на всех дорожках (в `MixerScreen` и компактные в `TimelineScreen`) и стерео **Master Peak Meter** питаются реальными значениями из `AudioEngine`.
* Кнопка **`+ Add`** добавляет новую дорожку (до `dsp::kMaxTracks`, по умолчанию 16) с автоматическим именем `Track N`.

### 4.3. Реальный `Export WAV`
* В `StudioDialogs.kt` кнопка подтверждения экспорта запускает `exportMixToWav` на `Dispatchers.IO` (с индикатором прогресса в UI, без блокировки главного потока).
* Экспорт учитывает все дорожки с записанными клипами, их `startFrame`, `Gain`, `Pan`, `Mute`, `Solo` и `Master Gain`.
* Итоговый WAV сохраняется в `Downloads/MyAndroidDAW/<name>.wav` через `MediaStore.Downloads` (Android 10+; сначала пишется во временный файл, затем копируется в `MediaStore`).
* После завершения диалог показывает результат: путь/имя файла, длительность и пиковый уровень в dBFS (с предупреждением, если `peakLinear > 1.0f`).

## 5. Критерии приёмки (Acceptance Criteria)
1. Можно записать клип на `Track 1` (`Mono In 1`), вооружить `Track 2` (`Mono In 2`), нажать `Record` и записать вторую дорожку под клик, слыша `Track 1` в наушниках.
2. При воспроизведении работают фейдеры, `Pan`, `Mute`, `Solo` и `Master Fader` в реальном времени; тишина/клипы на `Track 1` и `Track 2` отражаются на поканальных пик-метрах.
3. `Export WAV` (`24-bit PCM` и `32-bit Float`) создаёт реальный воспроизводимый стерео WAV-файл в `Downloads/MyAndroidDAW/`.
4. В `onAudioReady` строго отсутствуют аллокации, `std::mutex`, файловый I/O и JNI.
5. Все тесты `core-dsp` (включая новый тест `OfflineMixdown` со `startFrame`) проходят в **Release** (`-Werror`), **ASan+UBSan** и **TSan** (`setarch -R`); `clang-format --dry-run --Werror` и `./gradlew assembleDebug` зелёные.