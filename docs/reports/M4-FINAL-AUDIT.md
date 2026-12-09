# M4-FINAL-AUDIT — заключительный программный аудит M4

## 1. Окружение, SHA и границы аудита

- Репозиторий `~/projects/android-daw`, ветка `feat/m4-spec014-t8-intensity`.
- База: `5df9ba15907488ad356bdad9bd7316c70c3e61d1`.
- На старте аудита HEAD = `cdd476b8678eca5245eb12e05adba17bd0728a7e` (дочерний коммит базы,
  уже опубликован в `origin`); он содержал минимальный serializer, 9 round-trip тестов и
  краткий отчёт. В этом проходе покрытие расширено до 14 тестов, отчёт заменён полным,
  исправлены устаревшие фрагменты документации.
- Рабочее дерево проверено `git status`; worktree, клоны и ветки не создавались.
  M5/M6/M7 не затрагивались. Диагностические материалы: `build/m4-final-audit/` (gitignored).
- HIL на Xiaomi Pad 7 + Scarlett Solo 3rd Gen в этом прогоне недоступен.

## 2. JSON round-trip пресета v4 (Spec 014 §9) — закрыт

### 2.1 Что добавлено

Production serializer `StylePresetSerializer` находится рядом с `StylePresetParser` в
`app/src/main/java/com/daw/ui/studio/StylePreset.kt` (не новая система хранения).
Он:

- пишет всю известную схему v4: `schemaVersion`, `presetName`, `author`, `description`,
  `createdAt`; `style.vocalDynamicEq.enabled` и все поля полос; `style.synthUnmasking.enabled`,
  `mode`, `vocalFormants`, полосы; `style.smartReverb.enabled` и все параметры, включая
  `dryGainDb` для совместимости схемы; `isActive` каждой полосы;
- перед записью вызывает `StylePresetParser.validate` и для невалидной модели либо
  бросает `IllegalArgumentException`, либо возвращает `null` через `serializeOrNull`;
- не добавляет UI создания/редактирования пресетов, не меняет `project.json` и
  factory JSON.

Побайтовое равенство текста не требуется и не проверяется: тесты сравнивают модели и
production payload `toNativePayload()`.

### 2.2 Покрытие (`StylePresetRoundTripTest`, 14 тестов)

| Требование | Проверка |
|---|---|
| Parse → serialize → parse четырёх factory-пресетов | `factoryPresetsRoundTrip` |
| Полнота полей документа | `serializerEmitsEveryKnownV4Field` |
| Семантическое равенство всех известных полей | `assertEquals(original, reparsed)` в каждом round-trip |
| Порядок полос и formants | `bandAndFormantOrderPreserved` |
| Смешанные active/inactive полосы | `mixedActiveBandsRoundTrip` |
| Оба режима unmasking | `bothUnmaskingModesRoundTrip` (+ native mode 1/2) |
| Wide Ambient `wetGainDb = +2 dB` | `wideAmbientWetGainPlus2` |
| Граничные допустимые значения | `boundaryValuesRoundTrip` |
| Unicode, кавычки, escape, перевод строки | `unicodeAndEscapingRoundTrip` |
| Отсутствующие необязательные поля и defaults | `missingOptionalFieldsUseDefaults` |
| Отключённые секции | `disabledSectionsRoundTrip` |
| Неизвестные поля | `unknownFieldsAreIgnoredAndMayBeLost` |
| Отклонение невалидной модели | `invalidModelRejected` (5 моделей) |
| Валидная модель всегда даёт parsable JSON | `validModelAlwaysSerializesToParsableJson` |
| Метаданные пресета | `metadataPreserved` |

Во всех round-trip случаях дополнительно сравнивается production payload
`toNativePayload()` (флаги enabled, режим, полосы, reverb).

### 2.3 Контракт неизвестных полей

Parser по контракту Spec 014 §5 игнорирует неизвестные поля. Serializer их не сохраняет:
модель `StylePreset` их не содержит, поэтому после round-trip они теряются. Это явно
зафиксировано в KDoc serializer'а и в тесте `unknownFieldsAreIgnoredAndMayBeLost`.

Итог: критерий §9 Spec 014 «Round-trip самого JSON пресета v4» закрыт на 14 зелёных тестах.

## 3. Матрица готовности M4

### 3.1 Спецификации 010–014

| Spec | Состояние | Подтверждение |
|---|---|---|
| 010 Latency compensation | Реализовано, проверено на host/JVM | [FIX-2](M4-FINAL-FIX-2.md): пара input/output timestamps, привязка первого принятого кадра, ручная поправка, инвалидация и калибровка по маршруту. Аппаратная точность и долгосрочный drift — HIL |
| 011 FFT / Dynamic EQ | Реализовано и проверено на host | `FftAnalyzerTest`, `DynamicBiquadEQTest`, `SignalPathTest`; реальный вокальный сэмпл и граничные размеры блоков покрыты частично |
| 012 Unmasking / Smart Reverb | Реализовано и проверено на host | `SidechainUnmaskerTest`, `SmartReverbTest`, `LiveExportParityTest`; акустическая проверка переключений и звучания — HIL |
| 013 Pitch tracker / Piano Roll | Реализовано, покрытие неполное | `PitchTrackerTest` (синусы, silence, noise, melody), `PitchRollSheet`; критерий «>90 % нот ±20 центов на вокальном сэмпле» автоматически не проверен, UI — HIL |
| 014 Интеграция | Реализовано и проверено на host/JVM | §2; [T5](T5-live-export-parity.md), [T9](T9-validation.md), [T10](T10-final.md); Android JNI/SAF/MediaStore E2E, звучание и 0 xruns открыты |

### 3.2 Definition of Done §6 `M4_SMART_MIXING.md`

Статусы: **готово**, **частично**, **не готово**, **HIL**, **устарело**.

| Пункт | Статус | Подтверждение |
|---|---|---|
| 6.1 duplex capture+playback, метроном только в output | готово (HIL для одновременности) | input callback пишет только routed input в `captureBuffer_`; `metronome_.mixIntoStereo` только в output (`AudioEngine.cpp:1570`) |
| 6.1 OverdubEngine микширует дорожки + метроном | готово | `OverdubEngineTest`, output callback `AudioEngine.cpp:383` |
| 6.1 auto latency через `getTimestamp`, `autoAvailable` | host/JVM; HIL открыт | [FIX-2](M4-FINAL-FIX-2.md): проверка пары часов, fallback, инвалидация и маршруты; физические timestamps и выравнивание требуют loopback |
| 6.1 manualOffsetMs → frames | готово | `OverdubEngineTest.ManualOffsetAlwaysContributesWhenAutoUnavailable`, `ComputeClipStartFrameSubtractsTotalOffset` |
| 6.1 loopback на Pad 7 | HIL | недоступно |
| 6.1 GoogleTest clipStartFrame | готово | 4 теста `OverdubEngineTest` |
| 6.2 FFT/LTAS на эталонных сигналах | частично | `FftAnalyzerTest.SineProducesPeak`, `SpectrogramNonEmpty`; белый шум/вокальный сэмпл отдельно не закреплены |
| 6.2 detectProblemZones | готово | `FftAnalyzerTest.DetectProblemZones`, `VoiceAnalyzerTest.SuggestedBandsFollowTheMeasuredZones` |
| 6.2 DynamicBiquadEQ threshold/attack/release | готово | `SignalPathTest.AttenuationNonZeroForSineAboveThreshold`, `DynamicDetectorFollowsSineNotNoise`, `VocalDetectorReleasesDuringQuietBlocks`, `SidechainUnmaskerTest.TimingFastAttackSlower` |
| 6.2 GoogleTest TDF-II/стабильность/bypass/границы | готово | `BiquadFilterTest`, `DynamicBiquadEQTest`, `SignalPathTest.ZeroStyleIntensityMatchesDryAndFloat32Export` |
| 6.3 Static Carve из LTAS + JSON | готово | `VoiceAnalyzer::analyze` → `buildStaticCarveFromFormants`; JSON parser/serializer |
| 6.3 Sidechain, reduction → 0 в паузах | готово | `SidechainUnmaskerTest.SidechainReturnsToZeroWhenSilent`, `SidechainReductionWhenLoud` |
| 6.3 Переключение режимов без артефактов | частично | `ModeSwitchNoNan`, `StyleBypassRampsInsteadOfStepping`; слышимость — HIL |
| 6.3 GoogleTest sidechain/static carve | готово | `SidechainUnmaskerTest` |
| 6.4 PitchTracker на 440/436.5/466.16 | готово | `PitchTrackerTest.MPM_440`, `MPM_436_5`, `MPM_466_16`, `YIN_440` (допуск 2 цента) |
| 6.4 вокальный сэмпл >90 % ±20 центов | частично | `PitchTrackerTest.Melody` проверяет voiced/finite, а не точность против эталонной мелодии |
| 6.4 Compose Piano Roll + кривая | готово (HIL для вида) | `PitchRollSheet.kt`, `PitchGeometry.kt`; визуальная проверка — HIL |
| 6.4 GoogleTest синусы/silence/шум | готово | `PitchTrackerTest.Silence`, `WhiteNoise`, `BoundaryFreqs`, `MedianSmooth` |
| 6.5 SmartReverb wet EQ/pre-delay/ducking RT | готово (HIL для артефактов) | `SmartReverbTest.AbbeyRoadEqReducesBands`, `PreDelayTiming`, `DuckingReducesWet` |
| 6.5 Ducking снижает wet и возвращается в паузе | готово | `SmartReverbTest.DuckingReducesWet`; возврат покрыт огибающей, слышимость — HIL |
| 6.5 JSON v4 все 3 подсистемы, валидация, миграция v3→v4 | готово, миграция устарела | parser/validator/serializer; см. §3.3 |
| 6.5 4 factory presets загружаются и применяются | готово | `LiveExportParityTest.FactorySmartReverbPresetsHaveCalibratedWetLevels`, `FactoryStyleThresholdsRespondAtNominalInputLevel`, `StylePresetRoundTripTest.factoryPresetsRoundTrip` |
| 6.5 GoogleTest wet EQ/pre-delay/ducking/preset round-trip | готово | `SmartReverbTest`; preset round-trip теперь Kotlin-тест (§2) |
| 6.6 сборка на Linux, GoogleTest, ASan/UBSan, TSan | host | итоговый прогон в [FIX-7](M4-FINAL-FIX-7.md) |
| 6.6 нет аллокаций в RT путях | готово (статический аудит) | AUD-10, `ARCHITECTURE.md` §2.2; host-аудит не заменяет device |
| 6.6 параметры на control thread через snapshot/atomic | готово с оговоркой | snapshot/atomics; signal-dependent коэффициенты Spec 012 считаются в audio thread по контракту (`ARCHITECTURE.md` §2.2 п.4) |
| 6.6 CI ctest зелёный | проверяется для каждого SHA | итоговый SHA и его GitHub Actions проверяются отдельно от локального прогона |
| 6.6 HIL запись + Smart Reverb + Unmasking + pitch curve | HIL | недоступно |

### 3.3 Противоречие «миграция v3→v4»

Общая спецификация M4 §6.5 упоминает миграцию пресета v3→v4, а Spec 014 §5 описывает
style preset как отдельный документ с `schemaVersion = 4` и требует отклонять файл без
версии или с версией выше 4.

Фактическая история: factory-пресеты стиля появились уже в v4 (`d7a6645`,
`app/src/main/assets/presets/style/*.json` содержат `"schemaVersion": 4`). Поиск по всей
истории не нашёл ни одного v3-пресета стиля. Текущий parser отклоняет `schemaVersion: 3`
(`T9StylePresetValidationTest`), `4.5` и отсутствие поля. Поэтому миграция v3→v4 не нужна
и не добавлялась: это устаревшее требование, заменённое более поздней спецификацией.
Версия `project.json` (ProjectStore) к этому отношения не имеет и не менялась.

### 3.4 SmartReverb и семантика decayTime

- Фактическая реализация: `StereoReverb` по топологии Freeverb (8 comb + 4 allpass на
  канал), `SmartReverb` добавляет wet HPF/LPF, pre-delay и ducking. Старое описание
  «4-channel FDN» в документации было неверным и исправлено в `ARCHITECTURE.md` §6.3/§6.5.6
  и `M4_SMART_MIXING.md` §5.1.
- `decayTime` отображается в `roomSize = clamp(decayTime / 4, 0, 1)` и задаёт размер
  комнаты, а не точный RT60. T10 измерил T30: Intimate ≈1.01–1.07 с при заданных 1.6 с,
  Vintage ≈1.17–1.24 с при 2.0 с, Wide ≈3.55–3.77 с при 3.5 с. Принятые настройки
  реверберации не менялись.

## 4. Android / JNI / Kotlin

### 4.1 Жизненный цикл AudioEngine

Проверены конструктор/деструктор, открытие и закрытие input/output streams, start/stop,
seek, повторная подготовка, disconnect и повторное использование. Положительное:

- все lifecycle-операции идут под `controlMutex_`; деструктор останавливает playback и
  recording, `closeInputStream/closeOutputStream` вызывают `requestStop` → `close` →
  `reset` до освобождения владельца;
- worker thread join'ится до закрытия capture buffer;
- callback не владеет `unique_ptr` потока; Oboe `close()` не возвращается, пока callback
  не завершён;
- `onErrorAfterClose` только выставляет error-флаги и будит worker, не освобождая ресурсы
  из callback;
- повторный `prepare`/`openTransportOutputLocked` закрывает прежний stream и заново
  готовит DSP.

Не подтверждено как дефект: после `onErrorAfterClose` нет автоматического reconnect —
пользователь должен снова запустить transport. Это поведение зависит от UI-политики и
проверяется на устройстве (HIL), а не заявляется багом.

Подтверждённые нарушения владения состоянием:

- `rewindTransportLocked` вызывает `metronome_.reset()` при работающем output callback;
  `ClickState` — обычные поля, которые callback читает и пишет (`M4-FINAL-28`).
- `playReferenceTone` пишет `refTonePhase_` из control thread, а callback читает/пишет
  ту же переменную; `refToneFramesRemaining_` читается relaxed, хотя публикуется release
  (`M4-FINAL-27`).
- Рабочая частота проверяется только при старте transport: live `addTrackClip` и
  monitor-output записи, открытый на capture rate, могут принять клип другой частоты и
  скопировать frames 1:1 (`M4-FINAL-29`).
- `playbackActive_` выставляется только в `startTransportLocked`; во время overdub
  monitoring `isPlaybackActive()` возвращает false, хотя playback stream работает
  (несоответствие диагностического состояния, не аудио-дефект).

### 4.2 JNI

- Сигнатуры `AudioEngineBridge.kt` ↔ `JniBridge.cpp` перепроверены для затронутых M4
  вызовов (`Long/jlong`, `Int/jint`, `Boolean/jboolean`, `Float/jfloat`, массивы/строки).
- Проверка формы payload до чтения массивов закреплена
  `NativeStyleValidation.PayloadShapeIsCheckedBeforeArrayReads`; прежний M4-VAL-02
  (чтение по неверному count) закрыт этим тестом.
- Транзакционная валидация T9 не обходится новым serializer'ом: он не вызывается из
  apply-пути и не меняет native state.
- Новых доказанных JNI-дефектов с неверным результатом в этом проходе не подтверждено.
  Остаются: use-after-free риск при `release()` (M4-FINAL-23) и отсутствие единообразной
  обработки JNI-исключений после `Get*ArrayRegion`/аллокаций в export/analyze-путях
  (M4-FINAL-31, технический долг).

### 4.3 Concurrency и RT

Фактические владельцы:

| Публикация/очередь | Producer | Consumer |
|---|---|---|
| capture `SpscRingBuffer` | input callback | disk worker |
| spectrum `SpscRingBuffer` (overwrite) | output callback | analysis/UI reader |
| `StyleSnapshot` triple buffer | control (JNI) | output callback |
| reduction frames | output callback | control/UI |
| transport playhead atomic | control + output callback | output callback / UI |

Найден подтверждённый дефект: в overwrite-режиме producer пишет `readIndex_`, хотя consumer
сам продвигает тот же индекс; два писателя теряют прогресс друг друга, а payload копируется
поверх читаемых данных (M4-FINAL-08). Дополнительно подтверждены две гонки обычных полей:
`ClickState` при Rewind (M4-FINAL-28) и фаза reference tone (M4-FINAL-27). Отсутствие
TSan-ошибок в `core-dsp` не доказывает безопасность Oboe/JNI/callback: гонки доказаны
владением и порядком операций, а не прогоном.

### 4.4 ProjectStore и StudioSession

Проверены атомарное открытие, сохранение предыдущего состояния при ошибке, Undo/Redo,
согласованность Kotlin/native state, ошибки сохранения, переиспользование DSP-слота,
переключение проектов, жизненный цикл WAV, отмена асинхронных операций, восстановление
после неуспешного импорта/экспорта. `ProjectStore` не переписывался. Подтверждённые
проблемы перечислены ниже (M4-FINAL-01/06/07/19–24).

### 4.5 Compose UI

Проверены stale state, очистка показаний Stop, смена выбранной дорожки, fullscreen EQ,
`safeDrawing`, жесты, телеметрия полос/detector, A/B, загрузка/отмена фоновых операций,
показ ошибок и файловый I/O на UI thread. Визуальный редизайн не выполнялся.
Подтверждены M4-FINAL-01/07/11/20/32; риск main-thread JNI/asset I/O усиливается, когда UI-чтения телеметрии ждут `engineLock`, удерживаемый импортом/экспортом (M4-FINAL-07/24). Конкурентное выделение clip id и неиспользуемый `importInProgress` отмечены как M4-FINAL-33.

### 4.6 Overdub, latency, PitchTracker

- Метроном ��е попадает в записываемый PCM (input callback не содержит метронома).
- Capture и playback идут отдельными streams/callback'ами.
- Ручная поправка клампится −50…+100 мс в native и UI.
- Автоматическая компенсация измеряет только один stream (M4-FINAL-02), а старт take не
  привязан к capture timestamp (M4-FINAL-03).
- Анализ pitch/voice выполняется на `Dispatchers.IO`, не держит `engineLock`; но loader'ы
  имеют гонку публикации (M4-FINAL-09), а `analyzeVoice` может применить результат к
  другому проекту (M4-FINAL-10).
- Только на устройстве проверяются: loopback-выравнивание, дрейф часов за длинный дубль,
  отсутствие клика в WAV, xruns, USB reconnect, UI Piano Roll/жесты.

### 4.7 Исходные дефекты и исправления

Актуальный статус всех 35 ID приведён в §8. Таблица в этом разделе
сохраняет исходные наблюдения и предлагаемые на момент аудита регрессии.

**После аудита:** M4-FINAL-02, 03, 04, 17 и 29 исправлены в
[M4-FINAL-FIX-2](M4-FINAL-FIX-2.md) и проверены на host/JVM. Аппаратная
проверка выравнивания, USB-маршрута и xruns остаётся открытой.

**FIX-3:** M4-FINAL-01, 05, 18 и 33 исправлены и проверены на host/JVM:
[M4-FINAL-FIX-3](M4-FINAL-FIX-3.md). Строки ниже описывают исходные дефекты.
Физический disconnect, аппаратные xruns и акустическое просачивание требуют HIL.

**FIX-4:** M4-FINAL-06, 09, 10, 11, 19, 20, 21 и 22 — **исправлено, локально
проверено**: общая карта восстановления native track state; request/generation
ownership для analysis и project open; edit-транзакции для drag/reset; revision
serialization для autosave/delete/rename; общий путь инициализации New/Delete.
Покрытие и ограничения RED/GREEN указаны в
[M4-FINAL-FIX-4](M4-FINAL-FIX-4.md). HIL и полные Compose/JNI integration-сценарии
остаются непроверенными; строки таблицы ниже фиксируют исходные дефекты.

**FIX-5:** M4-FINAL-08, 12, 15, 16, 27, 30, 32 и 34 — **исправлено и проверено
на host**. M4-FINAL-28 — **уже исправлено в базовом SHA** (reset по применённому
Seek в output callback); добавлена production host-регрессия для Seek/Rewind.
Доказательства RED → GREEN, таблица владения и пределы покрытия:
[M4-FINAL-FIX-5](M4-FINAL-FIX-5.md). Реальные аппаратные xruns и Android JNI E2E
остаются непроверенными.

Все записи ниже доказаны чтением кода/порядко�� операций или существующим тестом; ни одна
не выдаётся за аппаратное воспроизведение.

| ID | Sev | Место | Дефект | Минимальное исправление | Регрессионный тест |
|---|---|---|---|---|---|
| M4-FINAL-02 | P1 | `AudioEngine.cpp:1755–1805` `estimatedLatencyMs` | Авто-компенсация измеряет только output stream (`outputStream_ ? outputStream_ : inputStream_`), хотя Spec 010 требует round-trip | Суммировать input+output оценку или строить offset из capture timestamp относительно engine clock | Mock streams с разными latency: total = in + out |
| M4-FINAL-03 | P2 | `AudioEngine.cpp:248` `startRecordingLocked` | Старт take = переданный UI `startFrame`; capture и output не сопоставляются по времени | Снять timestamp первого capture callback и отобразить в project frames | Host-тест синтетических часов; loopback HIL |
| M4-FINAL-04 | P2 | `StudioApp.kt:251–253, 862`; `AudioEngine.cpp:248` | Record overwrites live playhead значением snapshot'а, опрошенного раз в 33 мс → откат до ~1584 frames и повтор звука | Читать playhead атомарно в native `startRecording`, не перезаписывать из UI snapshot | Тест со stale snapshot; HIL на слышимость |
| M4-FINAL-05 | P2 | `AudioEngine.cpp:1252–1255` input callback; `349–370` worker; `1684–1690` `onErrorAfterClose`; `StudioSession.kt:597–607` | Короткая запись в capture ring только инкрементит overrun counter; при input disconnect `inputStreamError_` выставляется, но нигде не читается, `recordingFailure_` остаётся `None`, `writer.close()` игнорируется; take принимается при `error == ""` и frames > 0 | Выставлять gap/error из callback и worker, читать input error, помечать или отклонять take и удалять WAV | Тест с остановленным consumer и fake input error: take отклонён/помечен, файл удалён |
| M4-FINAL-01 | P2 | `StudioApp.kt:800–833` stop; `510–563` live effect | При остановке дубль уже существующего live-клипа добавляется вторым элементом с тем же id/wavPath (native дедуплицирует по id, поэтому +6 dB нет, но UI/undo/лимит клипов ломаются) | Заменять по `wavPath`, добавлять только если отсутствует | State-тест: один clip на wavPath, уникальные id |
| M4-FINAL-06 | P2 | `StudioSession.kt:299–319` `syncTracks`; `AudioEngine.cpp:759–767` `retireTrack` | После open/undo/нового проекта в engine не отправляются per-track EQ и role; старые значения предыдущего проекта остаются | Вызывать `updateTrackEqLocked` и `nativeSetTrackRole` в `syncTracks` (или включать их в mix params) | Fake-bridge: один EQ+role вызов на дорожку |
| M4-FINAL-07 | P2 | `StudioSession.kt` / `StudioApp.kt` | `nativeImportWav` держал `engineLock` во время resample и записи | Исправлено в [FIX-6](M4-FINAL-FIX-6.md): stateless подготовка WAV и PCM на IO, короткий commit по reservation | Gated JVM import, смена проекта, `release`, отмена и конкурентные импорты; host-публикация подготовленного PCM |
| M4-FINAL-08 | P2 | `core-dsp/include/dsp/RingBuffer.h:67–108, 120–144` | В overwrite-режиме producer и consumer оба пишут `readIndex_`; payload копируется поверх читаемого → потерянные обновления и data race (спектр) | Non-overwriting SPSC с отказом при переполнении либо bounded triple buffer целых кадров | Конкурентный overflow/reset тест |
| M4-FINAL-09 | P2 | `PitchAnalysisLoader.kt:107–152`; `VoiceAnalysisLoader.kt:72–114` | Состояние `cache`/`runningKey` меняется из вызывающего потока и IO-кор��тины без happens-before; публикация не перепроверяет key | Один dispatcher/actor, `ConcurrentHashMap`, проверка key перед публикацией, cancel-and-join | Stress на реальном многопоточном dispatcher (не `Unconfined`) |
| M4-FINAL-10 | P2 | `StudioApp.kt:325–349` `analyzeVoice` | Нет Job/request id: после `await` результат пишется и сохраняется безусловно, даже если открыт другой проект | Держать Job, отменять при смене проекта, проверять projectId/clipId | Coroutine-тест с gated analyzer |
| M4-FINAL-11 | P2 | `FxSheets.kt:493–508`; `MixerScreen.kt:238–244` и др.; `StudioApp.kt:1209` | Double-tap reset вызывает setter напрямую, минуя edit-start/end → нет Undo и autosave; то же у fader reset | Проводить reset через commit-путь (`onEditStart` → change → `onEditEnd`) | UI-тест числа undo-шагов drag+reset |
| M4-FINAL-12 | P2 | `AudioEngine.cpp:791–808` `updateTrackClip` | Геомет��ия публикуется тремя независимыми atomics: consumer может взять старый start с новым trim/length | Публиковать согласованный descriptor или версию с retry/skip | Тест interleaving geometry |
| M4-FINAL-13 | P2 | `.github/workflows/ci.yml` Android job | CI собирает APK, но не запускает Kotlin unit tests | Добавить `testDebugUnitTest` и публикацию JUnit XML | Красный Kotlin-тест должен валить job |
| M4-FINAL-15 | P3 | `AudioEngine.cpp:1552–1564` | `spectrumFrameStamp_` публикуется и при неполной записи; один stamp покрывает данные нескольких callback'ов | Публиковать stamp только при полной записи, хранить generation на запись | Конкурентный overflow-тест |
| M4-FINAL-16 | P3 | `AudioEngine.cpp:482, 1743–1745` | `playbackUnderrunCount` нигде не инкрементится; счётчик всегда 0 | Инкрементить при пустом playback-буфере или убрать показатель | Тест пустого буфера |
| M4-FINAL-17 | P3 | `StudioSession.kt:890–949`; `LatencyCalibrationStore.kt:14–45`; `AudioEngine.cpp:1792` | При переключении на устройство без калибровки остаются значения предыдущего; `autoLatencyAvailable_` не сбрасывается при закрытии stream/смене устройства; `autoOffsetFrames` сохраняется всегда 0 и не восстанавливается, хотя Spec 010 §4 требует его персистентности | Сбрасывать auto state при close/device change, сохранять и восстанавливать offset по route key | JVM-тест store + load sequence; engine-тест total offset после close |
| M4-FINAL-18 | P3 | `StudioSession.kt:543–551` | `failedTake` выставляется и в том же прогоне обнуляется; observer не успевает удалить live-клип неудачного take | Не обнулять здесь; очищать после обработки consumer'ом | State-machine тест |
| M4-FINAL-19 | P3 | `StudioApp.kt:194–200`; `ProjectStore.kt:86–108` | Результат `save()` игнорируется, `lastProjectId` обновляется всегда → тихая потеря данных | Проверять результат, показывать ошибку, обновлять id только при успехе | Тест unwritable root |
| M4-FINAL-20 | P3 | `StudioApp.kt:1488–1542` New/Delete | Не сбрасываются style, intensity, reverb, voiceAnalysis; они записываются в новый проект | `restoreStylePreset(null)`, сброс intensity/reverb/voiceAnalysis | Тест свежего snapshot |
| M4-FINAL-21 | P3 | `StudioApp.kt:443–485` `openProject` | Нет Job/request id: две быстрые загрузки могут применить старый проект последним | Отменять/игнорировать устаревшие результаты по id | Тест с задержанной загрузкой |
| M4-FINAL-22 | P3 | `StudioApp.kt:194–200, 1514–1532`; `ProjectStore.delete` | Autosave-writer не сериализован с delete/rename: отложенное сохранение воссоздаёт удалённый проект | Проводить delete/rename через тот же lock/writer, отменять очередь | Ordering-тест с блокированным writer'ом |
| M4-FINAL-23 | P2 | `StudioSession.kt:106, 1157–1166`; `JniBridge.cpp:29–31, 257–261` | Engine уничтожается в фоновом потоке под `engineLock`, но `engineHandle` — невалидируемый `val`, а `fromHandle` не проверяет registry/generation. Корутина, ждущая Java-монитор (неотменяемый), может получить lock после destroy и вызвать JNI на освобождённой памяти | Инвалидировать handle (0/closed flag) под lock до destroy; все entry points отклоняют 0; остановить consumers | JNI stress: queued call + destroy ⇒ вызов отклонён; двойной `release()` |
| M4-FINAL-24 | P3 | `StudioSession.kt` / `JniBridge.cpp` | `engineLock` удерживался на весь offline render | Исправлено в [FIX-6](M4-FINAL-FIX-6.md): согласованный snapshot, stateless worker и публикация после close | Gated render и control, смена проекта, `release`, отмена, Live/Float32 parity и сохранность destination |
| M4-FINAL-25 | P3 | `app/build.gradle.kts` | `versionName 0.1.0`, `versionCode 1` при M4-теге/имени APK | Исправлено в [FIX-7](M4-FINAL-FIX-7.md) | Manifest APK и production `BuildConfig` |
| M4-FINAL-26 | P3 | `CHANGELOG.md`, `README.md` | Нет сводки M4; счётчики тестов и Allure относятся к старым ревизиям | Исправлено в [FIX-7](M4-FINAL-FIX-7.md) | Сводка функций и статусы приёмки |
| M4-FINAL-14 | P3 | `core-dsp/CMakeLists.txt` | Исторически host собирался как `gnu++20` | Исправлено до базы FIX-7 в `a02e970`; проверено в [FIX-7](M4-FINAL-FIX-7.md) | Фактические команды host и обоих Android ABI |
| M4-FINAL-27 | P3 | `AudioEngine.cpp:1586–1617, 1893–1922`; `AudioEngine.h:421` | `refTonePhase_` пишется control thread и callback без атомика; `remaining` читается relaxed при release-публикации | Callback владеет фазой; control публикует reset-request; acquire load | Host TSan тест конкурентного reset |
| M4-FINAL-28 | P2 | `AudioEngine.cpp:535–543`; `core-dsp/src/Metronome.cpp:99, 111–174` | `rewindTransportLocked` вызывает `metronome_.reset()` при работающем callback; `ClickState` — обычные поля | Atomic reset request, применяемый на границе блока, либо остановка потока | TSan тест reset ↔ mixIntoStereo |
| M4-FINAL-29 | P2 | `AudioEngine.cpp:495–499, 553–571, 722–752, 1146`; monitor `387` | Совместимость sample rate проверяется только при старте transport; live clip и запись с input другой частоты копируются 1:1 → pitch/speed shift, затем transport не стартует | Одна проектная частота (resample при import/record) или отказ при несовпадении; ошибка, если фактическая частота устройства ≠ запрошенной | Host-тесты `loadedTrackSampleRateLocked` и отказа/ресемпла |
| M4-FINAL-30 | P3 | `AudioEngine.cpp:1382, 1461, 1640–1644` | Блок обработан с generation `G`, а reduction frame публикуется с generation, перечитанным позже; `retireTrack` может увеличить его между ними | Публиковать с захваченным `generation`, пропускать при изменении | Детерминированный тест публикации с инъекцией смены generation |
| M4-FINAL-31 | P3 | `JniBridge.cpp` / `JniValidation.h` | Не проверялись JNI-регионы, длины optional arrays и арифметика frames; исключения C++ могли уйти за JNI-границу | Исправлено в [FIX-6](M4-FINAL-FIX-6.md): валидация до изменения состояния, RAII ресурсов, сохранение pending exceptions и обработка исключений C++ | Host validation, OpenJDK `-Xcheck:jni`, fault injection и аудит 92 entry points; Android JNI E2E не запускался |
| M4-FINAL-34 | P3 | `AudioEngine.cpp:1691–1694` `onErrorAfterClose`; getters `JniBridge.cpp:710–856` | При ошибке output stream не инвалидируется reduction publication и не обнуляются master/style/unmask meters; `outputStreamError_` не сбрасывается при последующем успешном open | Выполнить ту же инвалидацию, что в `stopTransportLocked`; сбрасывать error при успешном open | Тест error-path: телеметрия очищена, флаг сброшен после open |
| M4-FINAL-35 | P3 | `JniBridge.cpp:247–255`; `StudioSession.kt:106`; `AudioEngine.h:301, 404` | `nativeCreate` может вернуть 0, но handle non-null: последующие JNI-вызовы — тихие no-op при статусе «Ready»; engine с 4 MiB capture и 1 MiB spectrum ring создаётся на main thread | Nullable handle с явным error state; создавать на IO dispatcher | Тест отказа create и отсутствия main-thread аллокации |
| M4-FINAL-32 | P3 | `AudioEngine.cpp:429–440` `stopPlaybackLocked`; `483–489` `startTransportLocked` | Master L/R peaks очищаются только при старте, не при Stop: мастер-метр замирает на последнем значении, хотя meters дорожек сбрасываются | Очищать `masterPeakLeft_/Right_` в `stopPlaybackLocked`/`stopTransportLocked` | Native-тест `masterPeaks() == 0` после Stop |
| M4-FINAL-33 | P3 | `StudioApp.kt:203` `nextClipId`; `354–377` `importInProgress` | `nextClipId` вычисляется из Compose-состояния и захватывается конкурентными корутинами; `importInProgress` выставляется, но нигде не читается, поэтому импорты не сериализуются. Два импорта/финализация take до recomposition могут получить одинаковый id | Один сериализованный монотонный счётчик id; использовать `importInProgress` как gate | Тест конкурентного выделения id |

### 4.8 Историческая классификация на момент аудита

- **Доказанные дефекты:** M4-FINAL-01…14, 16…24, 27…30, 32, 34, 35 (код/порядок операций/существующие тесты).
- **Потенциальные риски без воспроизведения:** monitor output открывается на capture rate, а клипы живут на project rate (нет resample в этом stream) — нужен HIL; наложение старого и нового take при overdub (задумано, но слышимость не измерена); `PitchRollSheet` использует project `clipLengthFrames` с WAV `effectiveSr` (обычно совпадают после импортного resample).
- **Технический долг:** `playbackUnderrunCount` (M4-FINAL-16), неиспользуемый `VoiceAnalysisLoader` в production, неограниченный pitch cache, дубли `SpectrumFrameSelection`, лишние импорты в `MixerScreen`, schemaVersion проекта пишется но не валидируется, WAV media не принадлежат проекту, `OverdubEngine` в Android является только зеркалом latency state (а не точкой микширования), неиспользуемый `nativeGetSpectrumFrameNumber`, `VoiceAnalysisUi.clipId` не сохраняется в JSON.
- **Несоответствие документации:** ярлык «Auto round-trip compensation» при одностороннем измерении; Spec 010 §4 про `autoOffsetFrames`; старое FDN-описание (исправлено); v3→v4 migration (устарела, §3.3).
- **Аппаратные проверки:** §7.

## 5. RT-бюджет после T10 (ChannelEq)

Методика AUD-10: Release `-O3 -DNDEBUG`, `-Wall -Wextra -Wpedantic -Werror`, stereo 48 кГц, `taskset -c 2`, 150 блоков прогрева + 300 измеряемых, три независимых прогона (900 наблюдений на строку), 16 дорожек = `dsp::kMaxTracks`. Стабильная конфигурация: 16 дорожек с постоянными настройками. Automated: у каждой дорожки на каждом блоке одновременно меняются HPF, low shelf, mid gain/частота и high shelf. Master limiter выключен, style-модули не активны, чтобы изолировать ChannelEq. Бюджет = `N / 48000`.

| Frames | Дорожки | Сценарий | Median, мкс | p95, мкс | p99, мкс | Max, мкс | Бюджет med / p99 |
|---:|---:|---|---:|---:|---:|---:|---:|
| 128 | 16 | stable | 36.716 | 39.461 | 42.326 | 57.423 | 1.38 % / 1.59 % |
| 128 | 4 | automated | 69.746 | 73.783 | 75.607 | 77.870 | 2.62 % / 2.84 % |
| 128 | 8 | automated | 139.822 | 148.388 | 151.414 | 195.112 | 5.24 % / 5.68 % |
| 128 | 16 | automated | 280.626 | 298.849 | 305.392 | 347.698 | 10.52 % / 11.45 % |
| 256 | 16 | stable | 72.801 | 77.910 | 80.485 | 82.379 | 1.37 % / 1.51 % |
| 256 | 4 | automated | 140.103 | 151.042 | 190.344 | 216.020 | 2.63 % / 3.57 % |
| 256 | 8 | automated | 280.266 | 297.958 | 302.736 | 415.430 | 5.25 % / 5.68 % |
| 256 | 16 | automated | 561.354 | 596.556 | 608.127 | 807.136 | 10.53 % / 11.40 % |
| 1024 | 16 | stable | 294.902 | 316.771 | 325.227 | 370.849 | 1.38 % / 1.52 % |
| 1024 | 4 | automated | 560.411 | 596.066 | 618.126 | 659.711 | 2.63 % / 2.90 % |
| 1024 | 8 | automated | 1122.215 | 1190.028 | 1218.710 | 1237.433 | 5.26 % / 5.71 % |
| 1024 | 16 | automated | 2253.877 | 2402.756 | 3083.875 | 3237.883 | 10.57 % / 14.46 % |

Вывод: при 16 дорожках одновременные переходы gain/частот стоят примерно в 7,6 раза
дороже стабильных настроек (медиана 10,5 % против 1,4 % бюджета), растут линейно по
числу дорожек и остаются ниже бюджета блока; худший p99 — 14,46 % на 1024 frames.
Host-замеры не заменяют проверку xruns на Xiaomi Pad 7.

## 6. Исторические проверки исходного аудита

Итоговый прогон кандидата: [FIX-7](M4-FINAL-FIX-7.md).

| Проверка | Результат |
|---|---|
| Release CTest, флаги CI `-Wall -Wextra -Wpedantic -Werror` | 300/300 |
| ASan+UBSan CTest, флаги `ci.yml` | 300/300 |
| TSan CTest, флаги `ci.yml`, configure/build/ctest через `setarch "$(uname -m)" -R` | 300/300 |
| Списки `ctest -N` трёх профилей | Идентичны, 300 имён |
| `./gradlew assembleDebug testDebugUnitTest` | PASS |
| Kotlin JUnit XML | 135 тестов, 0 failures, 0 errors, 0 skipped (121 исходный + 14 round-trip) |
| `clang-format --dry-run --Werror` (core-dsp и Android native) | PASS |
| `git diff --check` | PASS |

Все 300 исходных C++ тестов и 121 исходный Kotlin-тест сохранены.

## 7. Открытые аппаратные проверки (HIL)

1. Loopback-калибровка auto/manual latency; замер фактического смещения take.
2. 30 минут duplex 48 кГц / 256 frames со всеми модулями: 0 xruns, счётчики overrun/underrun.
3. Запись вокала поверх минуса с метрономом: клик отсутствует в WAV.
4. Smart Reverb + Unmasking + pitch curve в UI на Pad 7.
5. USB disconnect/reconnect, смена маршрута, screen off/on.
6. Дрейф capture/playback часов на длинном дубле.
7. Fullscreen EQ/Piano Roll: landscape, HyperOS system bars, pinch/scroll/cancel, double tap, один Undo на drag.
8. Слышимость переключения пресета/режима unmasking и наложения take на звучащем проекте.

## 8. Актуальный статус 35 замечаний

Номера в таблице — суффиксы ID `M4-FINAL-NN`.

| ID | Статус | Отчёт |
|---|---|---|
| 13, 23, 35 | Исправлено: Kotlin CI, владение и lifecycle | [FIX-1](M4-FINAL-FIX-1.md) |
| 02, 03, 04, 17, 29 | Исправлено, host/JVM | [FIX-2](M4-FINAL-FIX-2.md) |
| 01, 05, 18, 33 | Исправлено, host/JVM | [FIX-3](M4-FINAL-FIX-3.md) |
| 06, 09, 10, 11, 19, 20, 21, 22 | Исправлено, host/JVM | [FIX-4](M4-FINAL-FIX-4.md) |
| 08, 12, 15, 16, 27, 30, 32, 34 | Исправлено, host | [FIX-5](M4-FINAL-FIX-5.md) |
| 28 | Исправлено в базе FIX-5; добавлена production host-регрессия | [FIX-5](M4-FINAL-FIX-5.md) |
| 07, 24, 31 | Исправлено, host/OpenJDK/JVM; Android E2E открыт | [FIX-6](M4-FINAL-FIX-6.md) |
| 14 | Уже исправлено в базе FIX-7; подтверждены фактические флаги | [FIX-7](M4-FINAL-FIX-7.md) |
| 25, 26 | Исправлено: версия APK и документация кандидата | [FIX-7](M4-FINAL-FIX-7.md) |

Открытые критерии приёмки перечислены в §7 и в [FIX-7](M4-FINAL-FIX-7.md).

## 9. Изменённые файлы этого прохода

- `app/src/test/java/com/daw/ui/studio/StylePresetRoundTripTest.kt` — 9 → 14 тестов.
- `docs/reports/M4-FINAL-AUDIT.md` — полный отчёт (заменяет краткий).
- `docs/specs/014-smart-mixing-integration.md` — acceptance record round-trip.
- `docs/ARCHITECTURE.md` — фактическая топология reverb, статус M4-модулей, decayTime.
- `docs/M4_SMART_MIXING.md` — фактическая топология reverb, пометка устаревшей миграции.

Serializer `StylePresetSerializer` уже присутствует в `StylePreset.kt` (коммит `cdd476b`).

## 10. Итог

- JSON round-trip v4: **закрыт** (14/14 тестов).
- Specs 010–014: 011/012 закрыты на host; 010, 013 и 014 имеют открытые HIL или
  частичное покрытие.
- Для всех 35 замечаний подтверждён статус исправления (§8). Кандидат M4
  **не готов к релизу** до Android E2E, HIL и дополнительных проверок покрытия.

## Статус после решения владельца

Вывод выше фиксирует критерии полной аппаратной/E2E-приёмки на момент аудита.
Впоследствии владелец подтвердил минимальный Go/No-Go 5/5 PASS и разрешил
переход к M5. По отдельному решению владельца публикуется рабочий релиз M4
`0.4.1-m4` на основании программной приёмки, не объявляя полную HIL/E2E
приёмку завершённой. Все 35 замечаний аудита закрыты; открытые измерения и
полный чек-лист из 55 сценариев остаются в силе и выполняются параллельно M5.
SHA проверенного на планшете APK неизвестен.
