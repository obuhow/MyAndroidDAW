# Spec 006: Timeline Editing, Undo/Redo, Project Save/Load & Transport Ergonomics (`core-dsp` + `app/`)

* **Milestone:** M2 (Timeline & Rhythm)
* **Branch:** `feat/006-timeline-editing-project-save`
* **Status:** Implemented
* **Related:** `docs/UI_DESIGN.md`, `docs/specs/005-multitrack-mixer-export.md`

## 1. Цель
Довести `TimelineScreen` и `TopTransportBar` до полноценного сенсорного редактирования на Xiaomi Pad 7:
1. Перетаскивание клипов с привязкой к сетке (`Move` + `Snap`), неразрушающая обрезка краёв (`Trim`), нарезка по playhead (`Split`) и `Pinch-to-Zoom`.
2. Реальная поддержка обрезки (`trimStartFrames`, `lengthFrames`) и нескольких клипов на одной дорожке в `AudioEngine` и `dsp::OfflineMixdown`.
3. История отмены и повтора изменений **Undo / Redo** до 10 шагов.
4. Сохранение и загрузка проектов в JSON (с автовосстановлением последней сессии при перезапуске).
5. Увеличенные и эргономичные кнопки транспорта (`Rewind`, `Play`, `Stop`, `Record`) для безошибочного нажатия пальцем.

## 2. Расширение `core-dsp` (обратно совместимое)
* В `dsp::MixdownTrackSpec` (`include/dsp/OfflineMixdown.h`, `src/OfflineMixdown.cpp`) добавить опциональные поля:
  * `size_t trimStartFrames = 0;` — смещение старта чтения внутри исходного WAV-файла.
  * `size_t lengthFrames = 0;` — длина воспроизводимого фрагмента в фреймах (`0` = читать до конца файла).
* `dsp::exportMixToWav` должен:
  * Пропускать `trimStartFrames` при чтении исходного WAV (через `WavReader::seekFrame`, без перечитывания файла).
  * Останавливать чтение клипа ровно после `lengthFrames` (если `lengthFrames > 0`), дополняя остаток тишиной.
  * Сохранять полную обратную совместимость при `trimStartFrames == 0 && lengthFrames == 0`.
* Добавить юнит-тесты в `core-dsp/tests/OfflineMixdownTest.cpp`:
  * Экспорт с ненулевым `trimStartFrames` и ограниченным `lengthFrames`.
  * Экспорт двух разрезанных фрагментов одного WAV на разных `startFrame` (симуляция `Split`).

## 3. Нативный слой (`AudioEngine` + `JniBridge`)

### 3.1. Несколько клипов на дорожке
* Модель слота дорожки расширена до **списка клипов**: `kMaxClipsPerTrack = 16` клипов на дорожку, `dsp::kMaxTracks = 16` дорожек.
* Каждый клип хранит:
  * **PCM-полезную нагрузку** (`std::vector<float>`, interleaved, 1 или 2 канала) — загружается из WAV **вне аудиопотока** (контрольный поток, под `controlMutex_`), неизменна после публикации.
  * **Атомарные метаданные** `startFrame`, `trimStartFrames`, `lengthFrames` — обновляются в реальном времени (Move / Trim) без остановки транспорта.
* Опубликование полезной нагрузки — **lock-free**: слот хранит `std::atomic<const ClipPayload *>`; аудиопоток берёт указатель под глобальный счётчик читателей (`seq_cst`), поэтому control-поток может освободить старый payload только когда ни один callback его не читает. Вытесненные payload'ы освобождаются при ближайшей «тихой» точке (транспорт остановлен или аудиопоток не читает слоты).
* Кэш загруженных WAV (control-поток, ограничен по размеру) позволяет мгновенно переиспользовать полезную нагрузку при `Split` (второй фрагмент делит PCM с первым, файловый I/O не повторяется).

### 3.2. `onAudioReady` (строго lock-free, без аллокаций, мьютексов, I/O и JNI)
* Для каждой дорожки суммировать **все** её клипы, пересекающиеся с `[playhead, playhead + numFrames)`, с учётом `startFrame`, `trimStartFrames` и `lengthFrames`, в предвыделенный стерео scratch-буфер дорожки.
* Индексация scratch-буфера остаётся стерео: `dsp::TrackBufferView{scratch.data(), 2, chunkFrames}` (моно-клипы дублируются в L/R) — исправление «полускоростного» воспроизведения моно-клипов не ломается.

### 3.3. JNI-контракт (`JniBridge.cpp` + `AudioEngineBridge.kt`)
* `clearTrackClips(trackIndex: Int)` — удалить все клипы дорожки.
* `addTrackClip(trackIndex: Int, clipId: Long, wavPath: String, startFrame: Long, trimStartFrames: Long, lengthFrames: Long): Boolean` — добавить клип (WAV читается вне аудиопотока; отсутствующий файл не роняет приложение — слот остаётся пустым и не даёт звука).
* `updateTrackClip(trackIndex: Int, clipId: Long, startFrame: Long, trimStartFrames: Long, lengthFrames: Long): Boolean` — обновить метаданные клипа в реальном времени (Move / Trim, без файлового I/O). Клип адресуется **по id**, а не по позиции в списке, поэтому перестановка клипов на таймлайне не может перенести звук на другой клип.
* `removeTrackClip(trackIndex: Int, clipId: Long): Boolean` — удалить один клип.
* `exportMixToWav(..., trimStartFrames: LongArray, lengthFrames: LongArray, ...)` — экспорт учитывает обрезку каждого клипа.

## 4. Эргономика транспорта (`TopTransportBar.kt`)
* Высота `TopTransportBar` — **64 dp** (корректные системные отступы `safeDrawing` сохраняются).
* Кнопки **`Rewind` (`⏮`)**, **`Play` (`▶`)**, **`Stop` (`■`)**, **`Record` (`●`)**:
  * Минимальный размер каждой кнопки: **48 × 44 dp**, иконки **20 sp**, расстояние между кнопками — **10 dp**.
* Добавлена компактная кнопка **`Projects`** (`testTag = "projects_button"`) для открытия менеджера проектов.

## 5. Монтаж клипов на таймлайне (`TimelineScreen.kt`)
* **Выделение:** тап по клипу выделяет его (`#8AB4F8`), тап по пустой области снимает выделение.
* **Move (перетаскивание) + Snap:**
  * Перетаскивание выделенного клипа за центральную область меняет `startFrame` (не ниже `0`). Перетаскивание, начатое в любом другом месте, остаётся горизонтальным скроллом таймлайна — жест монтажа не конфликтует с навигацией.
  * Если `Snap` включён — привязка к сетке (`Beat` / `HalfBeat` в зависимости от текущего зума через математику `TempoGrid`); если выключен — плавно.
  * Обязательно `change.consume()` и `pointerInput(Unit)` + `rememberUpdatedState(...)` (жест не сбрасывается при рекомпозиции и не конфликтует со скроллом канваса).
  * По завершении жеста (`onDragEnd`) обновить `AudioEngine`, записать шаг в Undo и сохранить проект.
* **Non-destructive Trim (обрезка краёв):**
  * У выделенного клипа отображаются левая и правая ручки обрезки с зоной захвата **не менее `28 dp`** (`testTag = "clip_trim_left"`, `"clip_trim_right"`).
  * Левая ручка сдвигает `startFrame` и `trimStartFrames` (уменьшая/увеличивая `lengthFrames`, не уходя за `trimStartFrames < 0` и не сжимая клип короче минимальной длины — `0.1 с`).
  * Правая ручка меняет `lengthFrames` (в пределах `trimStartFrames + lengthFrames <= totalWavFrames`).
  * Волна (`waveformPeaks`) обрезается синхронно с `trimStartFrames` и `lengthFrames` (без растягивания): огибающая хранится для всего файла-источника, а канвас рисует только диапазон клипа.
* **Split (нарезка по Playhead):**
  * Кнопка `Split` активна, когда `playheadFrames` строго внутри выделенного клипа (`startFrame < playhead < startFrame + lengthFrames`).
  * Разрезает клип на два независимых клипа с корректными `startFrame`, `trimStartFrames`, `lengthFrames`; сразу синхронизирует `AudioEngine`.
* **Pinch-to-Zoom:**
  * Двухпальцевый жест на канвасе масштабирует `dpPerBeat` (диапазон `12.dp .. 96.dp`), синхронно обновляя линейку тактов, сетку, ширину клипов и позицию playhead.
  * Простой горизонтальный скролл одним пальцем и вертикальный скролл дорожек продолжают работать плавно.

## 6. История изменений Undo / Redo (до 10 шагов)
* Чистый Kotlin-класс `UndoRedoManager<T>(maxSteps = 10)`:
  * Хранит неизменяемые снимки состояния проекта (`ProjectSnapshot`: дорожки, клипы, параметры микса, BPM, размер такта, masterGain).
  * `push(snapshot)` — добавляет состояние, очищает redo-стек, при превышении 10 шагов удаляет самый старый снимок.
  * `undo(current)` / `redo(current)` — возвращают предыдущее/следующее состояние; после применения `StudioSession` пересинхронизирует `AudioEngine` (клипы, микс, темп).
* Фиксация шагов:
  * Дискретные действия (`Record` завершён, `Split`, `Delete`, `Add Track`, `Mute/Solo/Arm`, смена `BPM`/размера) пишут 1 шаг.
  * Непрерывные жесты (`Move`, `Trim`, перетаскивание фейдера/Pan) фиксируют **1 шаг по завершении жеста**.
* В `Edit Bar` (`TimelineScreen`) добавлены кнопки **Undo** (`testTag = "edit_undo"`) и **Redo** (`testTag = "edit_redo"`) с векторными иконками (`StudioIcons`) вместо текстовых глифов `↶`/`↷`, которые на части прошивок отображались как tofu, и с визуальной индикацией доступности (disabled, когда стек пуст).

## 7. Сохранение и загрузка проектов (JSON)
* Формат: `project.json` (через встроенный `org.json.JSONObject` — без лишних Gradle-зависимостей) в `filesDir/projects/<projectId>/project.json`.
* Сохраняемые данные: `schemaVersion = 1`, `projectId`, `name`, `updatedAt`, `bpm`, `timeSignature` (`numerator`, `denominator`), `masterGain`, список `tracks` (`id`, `name`, `inputSource`, `gain` (dB), `pan`, `muted`, `solo`, `armed`, список `clips`: `id`, `wavPath`, `startFrame`, `trimStartFrames`, `lengthFrames`, `totalFrames`).
* **Автосохранение и автозагрузка:**
  * При значимых изменениях (после записи, редактирования, Undo/Redo) и в `onStop`/`onPause` текущий проект автоматически сохраняется.
  * При холодном старте приложения автоматически открывается последний активный проект (с пересчётом `WaveformPeaks` на `Dispatchers.IO` и загрузкой клипов в `AudioEngine`).
* **Диалог управления проектами (`ProjectsDialog`):**
  * Список сохранённых проектов (имя, дата, число дорожек), кнопки **New Project**, **Save As / Rename**, **Open**, **Delete**.

## 8. Критерии приёмки (Acceptance Criteria)
1. Все тесты `core-dsp` (включая новые тесты `OfflineMixdown` на `trimStartFrames` / `lengthFrames` / `Split`) проходят в **Release** (`-Werror`), **ASan+UBSan** и **TSan** (`setarch -R`).
2. `clang-format --dry-run --Werror` и `./gradlew assembleDebug` проходят без ошибок.
3. В `onAudioReady` строго отсутствуют аллокации, мьютексы, файловый I/O и JNI.
4. На Xiaomi Pad 7: кнопки транспорта крупные и удобные; работают `Move` + `Snap`, `Trim` (включая звук и экспорт), `Split`, `Pinch-to-Zoom`, `Undo/Redo` до 10 шагов, и проект полностью восстанавливается после закрытия и повторного открытия приложения.
