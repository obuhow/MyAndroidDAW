# Spec 008: Real-Time Channel EQ & Master Limiter Integration, Mixer FX UI & Project Persistence (`app/`)

* **Milestone:** M3 (DSP Effects)
* **Branch:** `feat/008-realtime-fx-ui-persistence`
* **Status:** Ready for implementation
* **Related:** `docs/UI_DESIGN.md`, `docs/specs/007-channel-eq-master-limiter.md`, `docs/specs/006-timeline-editing-project-save.md`

## 1. Цель
Подключить готовые `dsp::ChannelEq` и `dsp::MasterLimiter` из `core-dsp` к живому `AudioEngine`, `MixerScreen`, `Undo/Redo`, JSON-проектам и `Export WAV`, чтобы пользователь на Xiaomi Pad 7 мог крутить EQ и лимитер в реальном времени, видеть точную кривую АЧХ и индикатор подавления `GR`, сохранять настройки в проект и получать идентичный звук при экспорте WAV.

## 2. Нативный слой (`AudioEngine` + `JniBridge`)

### 2.1. Lock-free интеграция `dsp::ChannelEq` и `dsp::MasterLimiter`
* В `AudioEngine` добавить:
  * Поканальный массив `std::array<dsp::ChannelEq, dsp::kMaxTracks> trackEq_;` и соответствующий массив lock-free атомарных параметров (поля `enabled`, `hpfEnabled`, `hpfFreqHz`, `lowGainDb`, `midGainDb`, `midFreqHz`, `highGainDb` через `std::atomic` с `memory_order_relaxed`).
  * `dsp::MasterLimiter masterLimiter_;` с lock-free атомарными параметрами (`enabled`, `ceilingDb`, `releaseMs`).
  * `std::atomic<float> masterGainReductionDb_{0.0f};` (максимальное ослабление в dB `<= 0.0f` для UI-поллинга).
* **Жизненный цикл DSP:**
  * При открытии выходного Oboe-потока вызвать `prepare(sampleRate)` для всех `trackEq_[i]` и `masterLimiter_`.
  * При `stopTransport()` и `setPlayheadFrames(...)` (или смене проекта) вызывать `reset()` фильтров/лимитера (либо через lock-free флаг `fxResetRequested_` на начале следующего колбэка), чтобы не оставалось «хвостов» после перемотки.
* **Порядок обработки в выходном `onAudioReady` (строго lock-free, без аллокаций, мьютексов, I/O и JNI):**
  1. На границе блока прочитать атомарные параметры и передать их в `trackEq_[i].setParams(...)` и `masterLimiter_.setParams(...)` (оба метода `noexcept` и пересчитывают коэффициенты только при фактическом изменении значений).
  2. Для каждой активной дорожки после заполнения её стерео scratch-буфера (до `dsp::Mixer::mixBlock`) вызвать `trackEq_[i].processStereoInPlace(scratch.data(), chunkFrames)` (при `enabled == false` — мгновенный bypass).
  3. Свести дорожки через `dsp::Mixer::mixBlock(...)` (с `masterGain`).
  4. Применить `masterLimiter_.processStereoInPlace(outStereoChunk, chunkFrames)` **к сведённому миксу до подмешивания метронома** (чтобы клик метронома не вызывал пампинг микса и звучание было 1-в-1 с `OfflineMixdown`).
  5. Сохранить `masterLimiter_.lastGainReductionDb()` в `masterGainReductionDb_` (если транспорт остановлен или лимитер выключен — `0.0f`).
  6. Подмешать метроном через `metronome_.mixIntoStereo(...)`, выполнить финальный `std::clamp(-1.0f, 1.0f)` и обновить пики мастера.

### 2.2. JNI-контракт (`JniBridge.cpp` + `AudioEngineBridge.kt`)
* Управление FX в реальном времени:
  * `setTrackEqParams(trackIndex: Int, enabled: Boolean, hpfEnabled: Boolean, hpfFreqHz: Float, lowGainDb: Float, midGainDb: Float, midFreqHz: Float, highGainDb: Float)`
  * `setMasterLimiterParams(enabled: Boolean, ceilingDb: Float, releaseMs: Float)`
  * `getMasterGainReductionDb(): Float`
* Расчёт точной кривой АЧХ для UI (вызывается на UI/фоновом потоке, вне audio callback):
  * `sampleChannelEqCurve(sampleRate: Double, enabled: Boolean, hpfEnabled: Boolean, hpfFreqHz: Float, lowGainDb: Float, midGainDb: Float, midFreqHz: Float, highGainDb: Float, freqsHz: DoubleArray): FloatArray` — создаёт локальный `dsp::ChannelEq`, настраивает его и возвращает массив `magnitudeDbAt(f)` для каждой частоты из `freqsHz`.
* Расширение `exportMixToWav(...)`:
  * Передать параметры EQ каждого клипа (наследуются от его дорожки) в `MixdownTrackSpec::eq` и параметры `MasterLimiterParams` (`limiterEnabled`, `limiterCeilingDb`, `limiterReleaseMs`) в `dsp::OfflineMixdown::exportMixToWav`.

## 3. UI в `MixerScreen` и шторках FX (`Studio Minimalism`)

### 3.1. Канальная линейка (`MixerScreen.kt`)
* Добавить компактную кнопку **`EQ`** (`testTag = "track_eq_$index"`) над/рядом с кнопками `Arm / M / S`:
  * Выключен: поверхность `#252830`, текст `#8E94A0`.
  * Активен (`eq.enabled == true`): подсветка акцентом `#8AB4F8` (рамка/текст), чтобы с первого взгляда видеть обработанные дорожки.
  * Тап открывает студийную панель **`ChannelEqSheet`** (`app/src/main/java/com/daw/ui/components/FxSheets.kt`).

### 3.2. Панель канального эквалайзера (`ChannelEqSheet`)
* Компактная модальная шторка/диалог под landscape-экран Xiaomi Pad 7 (без перекрытия системных панелей):
  * **Шапка:** название дорожки, тумблер **`EQ On/Off`** (`testTag = "eq_enabled_toggle"`), кнопка **`Reset`** (сброс всех полос в `0 dB` и `HPF = Off`), кнопка закрытия.
  * **Живой график АЧХ (`Canvas`, ~120–140 dp высотой):**
    * Логарифмическая ось частот `20 Hz – 20 kHz` (вертикальные линии сетки `100 Hz`, `1 kHz`, `10 kHz`).
    * Ось амплитуды `-15 .. +15 dB` (горизонтальные линии `+12`, `+6`, `0`, `-6`, `-12 dB`, центральная `0 dB` чуть ярче).
    * Кривая АЧХ строится по ~64 логарифмически распределённым точкам из `sampleChannelEqCurve(...)` (`#8AB4F8`, полупрозрачная заливка до линии `0 dB`).
  * **Регуляторы** (строго по паттерну `pointerInput(Unit)` + `rememberUpdatedState` + `change.consume()`, с двойным тапом для сброса к дефолту и моноширинными подписями значений):
    * **HPF:** тумблер `HPF` + слайдер частоты `20–300 Hz` (логарифмическая шкала, дефолт `80 Hz`).
    * **Low (120 Hz):** слайдер усиления `-12 .. +12 dB`.
    * **Mid:** слайдер частоты `250–6000 Hz` (логарифмическая шкала, дефолт `1000 Hz`) + слайдер усиления `-12 .. +12 dB`.
    * **High (8 kHz):** слайдер усиления `-12 .. +12 dB`.

### 3.3. Master-секция (`MixerScreen.kt` + `MasterLimiterDialog`)
* На закреплённой Master-секции добавить:
  * Кнопку **`Lim`** (`testTag = "master_limiter_button"`, подсвечивается `#8AB4F8` при `enabled == true`), открывающую компактный **`MasterLimiterDialog`**: тумблер `Enabled` (`testTag = "limiter_enabled_toggle"`), слайдер **`Ceiling`** (`-6.0 .. 0.0 dB`, дефолт `-0.3 dB`), слайдер **`Release`** (`10 .. 500 ms`, дефолт `80 ms`), кнопка `Reset`.
  * Узкую вертикальную шкалу **`GR` (Gain Reduction)** рядом со стерео Peak Meter: заполняется **сверху вниз** от `0 dB` до `-12 dB` янтарным цветом `#FF9F0A` (визуально отделена от Rec `#FF453A` и Solo `#FFD60A`) + компактная моноширинная подпись текущего `GR` (например, `-2.4 dB`).

## 4. Состояние, `Undo/Redo` и сохранение в JSON (`StudioModels`, `StudioSession`, `ProjectStore`)
* Добавить неизменяемые модели `ChannelEqUi` (в `TrackUi`) и `MasterLimiterUi` (в `StudioUiState` / `ProjectSnapshot`).
* **Undo / Redo:**
  * Непрерывное перетаскивание слайдеров EQ/Limiter обновляет `AudioEngine` и график АЧХ мгновенно, но пушит **1 шаг в `UndoRedoManager` по завершении жеста** (`onDragEnd`).
  * Тумблеры `EQ On/Off`, `HPF On/Off`, `Lim On/Off` и `Reset` пушат 1 шаг сразу.
  * При `Undo`/`Redo` все параметры EQ и лимитера пересинхронизируются с `AudioEngine`.
* **Сохранение в `project.json` (`ProjectStore.kt`):**
  * Сохранять объект `eq` внутри каждой дорожки и объект `masterLimiter` в корне проекта (через `org.json.JSONObject`, без новых зависимостей).
  * **Полная обратная совместимость:** старые проекты M2 (без полей `eq` / `masterLimiter`) загружаются без ошибок с выключенными эффектами по умолчанию.
* **`Export WAV`:** передаёт актуальные `ChannelEqUi` каждой дорожки и `MasterLimiterUi` в `AudioEngineBridge.exportMixToWav(...)`.

## 5. Критерии приёмки (Acceptance Criteria)
1. В `AudioEngine::onAudioReady` строго отсутствуют аллокации, `std::mutex`, файловый I/O и JNI.
2. На Xiaomi Pad 7: при воспроизведении слышны изменения `HPF` и `Low / Mid / High` в реальном времени, кривая АЧХ обновляется плавно без лагов, `MasterLimiter` удерживает громкий микс без клиппинга с отображением подавления на шкале `GR`.
3. `Export WAV` выдаёт микс с применёнными `ChannelEq` и `MasterLimiter`, совпадающий по звучанию с живым воспроизведением.
4. Настройки EQ и лимитера участвуют в `Undo/Redo` и полностью сохраняются/восстанавливаются после перезапуска приложения; старые проекты M2 открываются без падений.
5. Все 110 тестов `core-dsp` проходят в **Release** (`-Werror`), **ASan+UBSan** и **TSan** (`setarch -R`); `clang-format --dry-run --Werror` и `./gradlew assembleDebug` зелёные.
