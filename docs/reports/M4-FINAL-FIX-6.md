# M4-FINAL-FIX-6 — Import/Export и безопасность JNI

Ветка `feat/m4-spec014-t8-intensity`, база `aa67dbba8aeec8a3bc2f5894478e5d968e781bf0`.
Локальные диагностики — `build/m4-fix-6/`.

## RED → GREEN

| ID | RED на базе | GREEN |
|---|---|---|
| M4-FINAL-07 | Базовый `StudioSession` вызывает stateless `nativeImportWav` внутри `engineCommand`; контрольная команда не получает тот же монитор до конца I/O. | Gated JVM-тест: управляющая команда и открытие B завершаются до открытия gate импортера. Проверены два импорта с обратным порядком готовности, отмена после создания WAV, `release`, неизменный оригинал, Undo и autosave. Host `AudioEngine` принимает готовый PCM после переименования WAV и отказывает при заполненной дорожке. |
| M4-FINAL-24 | Базовый `nativeExportMixToWav` вызывается под тем же монитором до конца рендера. | Host gate на чтении PCM: пока worker остановлен, можно опросить meter, поменять gain/EQ/стиль/A/B и уничтожить engine. Экспорт завершается с исходным снимком. JVM gate отдельно проверяет открытие B, `release` и отмену: временный файл удаляется, предыдущий результат не изменяется. |
| M4-FINAL-31 | Production JNI на базе, вызванный из OpenJDK, принимал неверную длину optional sends и заменял существующий destination. | Независимый прогон production JNI с `-Xcheck:jni` проверил обязательные и optional arrays, excess/negative counts, индексы, role, NaN/Inf, overflow, rate, неизвестные и закрытые токены. Инъекция `bad_alloc` при копировании UTF отклоняет команду; инъекция pending exception в тестовой JNI-таблице прекращает обработку после `GetFloatArrayRegion`. Ошибки не публикуют WAV. |

Для 07/24 `lock-order.py` привязывает исполняемую модель монитора к вызовам
в исходниках базы и итоговой версии. На закрытом gate захват контрольной
командой не проходит в RED и проходит в GREEN. Сами GREEN регрессии используют
production coroutine helpers, `EngineLifecycle` / `ProjectOperationCoordinator`
и host harness с production `AudioEngine`. Исторический RED по Kotlin-монитору
не выполнялся в Android StudioSession/Compose.

## Владение и границы блокировок

- **Import:** IO dispatcher владеет копией SAF `.src`, результатом
  `importAndNormalize` (исходный Resampler, PCM24/48 кГц), envelope и токеном
  подготовленного immutable PCM. Подготовка включает `decodeClip`; при принятии
  клипа повторного открытия WAV нет. Ни одна операция этой стадии не берёт
  `engineLock`. Editor dispatcher сохраняет project generation и reservation;
  `clipCommitMutex` сериализует принятие с заменой проекта. Под `engineLock`
  движок только проверяет готовность и публикует подготовленный слот. Проверка
  track/capacity/reservation выполняется повторно перед принятием в editor.
  История и autosave используют штатный `commitNewClip`. Если native slot уже
  создан, короткий commit доводит принятие или откат даже при отмене. Владение
  принятым WAV передаётся до autosave; иначе `finally` освобождает PCM-токен и
  удаляет только файлы конкретного импорта. Закрытие/смена проекта не делают
  поздний результат применимым к новому проекту.
- **Export:** редактор копирует список клипов, их start/trim/length, пути и
  соответствующий track mix (roles, gain/pan, mute/solo, ChannelEq, sends).
  Короткая команда под `engineLock` захватывает limiter, master gain, frame range,
  control copy T9 `StyleSnapshotData`, intensity, A/B и оба режима reverb.
  Вместе с выбранным форматом и контрактом 48 кГц это вход worker.
  `HandleRegistry` хранит **только** неизменяемую копию style; lookup держит
  registry lock лишь на время получения владельца. После capture `AudioEngine`
  для рендера не нужен. `OfflineMixdown` открывает все источники до первого блока,
  удерживает файлы открытыми и создаёт отдельное DSP-состояние. Открытый reader
  защищён от переименования/unlink; отсутствующий при открытии, нечитаемый,
  укороченный при чтении или не-48-кГц источник приводит к отказу. Операции
  проекта не удаляют принятые WAV. Внешнее редактирование содержимого открытого
  файла на месте не является поддерживаемой операцией редактора.
- **Публикация:** AUD-09 (`800f0f3`) сохраняет destination при ошибке чтения,
  открытия, записи или close. OfflineMixdown закрывает временный WAV перед
  rename. Android затем копирует закрытый файл в новый pending MediaStore item
  и проверяет отмену и актуальность проекта перед снятием `IS_PENDING`.
  Неуспешная публикация удаляет только этот item. Native render не прерывается
  немедленно; результат устаревшей операции отбрасывается, временный файл
  удаляется. Если MediaStore уже принял публикацию, готовый файл сохраняется.
  Editor дополнительно проверяет generation и readiness до изменения текста
  результата.

## JNI-граница

Валидация обязательных массивов, согласованных optional-групп и предельного
числа клипов предшествует чтению регионов. `start`/`trim`/`length` проверяются
через вычитание, без переполнения; фактический анализ WAV ограничивает срез
доступными frames. Проверяются track/format/role/capture indexes, конечность
параметров, допустимая частота WAV и размер spectrum буфера. `-1` остаётся
командой снять выбор spectrum track. Неизвестный/закрытый токен не адресует
другой объект.

Pending JNI exception сохраняется: после ошибки чтения массива или строки
публикация и дальнейшая обычная обработка прекращаются. RAII освобождает UTF и
локальные ссылки. C++ исключения на бросающих путях переводятся в `false`,
`null`, документированный числовой sentinel, `ERROR|…` или
`IllegalStateException` для `Unit`-команд без возвращаемого статуса. `nativeCreate`
сохраняет FIX-1: при отказе возвращается `0`; `release` и владение engine
по-прежнему выполняет существующий `EngineLifecycle`/`HandleRegistry`.
Перенос PCM в retirement резервирует место до отзыва clip descriptor; ошибка
аллокации не оставляет частично опубликованный slot.

Проверенные entry points (имена после префикса `native`; аудит исходников, не
заявление об исполнении каждого вызова в Android):

| Путь | Entry points |
|---|---|
| Lifecycle, transport, запись | `Create`, `Destroy`, `StartRecording`, `StopRecording`, `StartPlayback`, `StopPlayback`, `StartTransport`, `StopTransport`, `RewindTransport`, `SetPlayheadFrames`, `BarBeatTickToFrame`, `SetMetronomeEnabled`, `IsMetronomeEnabled`, `SetBpm`, `GetBpm`, `SetTimeSignature`, `SetMetronomeGain`, `SetMasterGainDb`, `GetPlayheadFrames`, `GetRecordedFrames`, `GetBarBeatTick`, `IsTransportActive`, `HasOutputStreamError`, `IsRecordingActive`, `IsPlaybackActive`, `PlayReferenceTone` |
| Input, meters и alignment | `GetMasterPeaks`, `GetTrackPeaks`, `GetRawInputPeakLeft`, `GetRawInputPeakRight`, `GetRoutedPeak`, `GetChannelDifference`, `GetDetectorSelfTest`, `IsChannelDuplicationDetected`, `GetInputStreamDiagnostics`, `GetRecordingError`, `GetEstimatedLatencyMs`, `GetCaptureOverrunCount`, `GetOutputXRunCount`, `SetManualLatencyOffsetMs`, `SetAutoLatencyEnabled`, `IsAutoLatencyEnabled`, `GetAutoLatencyOffsetFrames`, `IsAutoLatencyAvailable`, `GetTotalLatencyOffsetFrames`, `GetRecordingClipStartFrame`, `InvalidateAlignment`, `GetCalibrationRoute` |
| Клипы и offline I/O | `ClearTrackClips`, `RetireTrack`, `ReadWavSampleRate`, `AddTrackClip`, `UpdateTrackClip`, `RemoveTrackClip`, `PrepareClip`, `ReleasePreparedClip`, `AddPreparedClip`, `ImportWav`, `CaptureExportStyle`, `ReleaseExportStyle`, `ExportMixToWav` |
| Mixer, стиль и анализ | `SetTrackMixParams`, `SetMasterGain`, `SetTrackEqParams`, `SetMasterLimiterParams`, `GetMasterGainReductionDb`, `SetTrackReverbSend`, `SetTrackRole`, `ApplyStylePreset`, `GetUnmaskReductionDb`, `SetStyleIntensity`, `SetStyleBypass`, `GetStyleDynamicReductions`, `GetStyleUnmaskReductions`, `GetStyleUnmaskChannelReductions`, `GetTrackTelemetryGeneration`, `GetTrackStyleDynamicReductions`, `GetTrackStyleDynamicTelemetry`, `GetKeysStyleUnmaskTelemetry`, `SetMasterReverbParams`, `SampleChannelEqCurve`, `AnalyzeClipPitch`, `AnalyzeVoice` |
| Spectrum и счётчики | `ReadSpectrumSamples`, `GetAnalysisCounters`, `SetSpectrumTrackIndex`, `SetAnalysisTrackIndex`, `GetSpectrumFrameStamp`, `GetSpectrumFrameNumber`, `GetSpectrumDropCount`, `ResetSpectrumBuffer`, `ComputeSpectrum` |

## Приёмка

- C++ **341/341**: Release `-Werror`, ASan+UBSan, TSan с `setarch "$(uname -m)" -R`
  для configure/build/ctest. Флаги `ci.yml`. Полные списки `ctest -N`
  совпали между конфигурациями; все **337** базовых тестов сохранены.
- `assembleDebug`, `testDebugUnitTest`: **190** Kotlin тестов, **24** XML suites,
  **0** failures/errors/skips. По именам сохранены все **186** базовых тестов.
- Float32 Live/Export с gated production harness: `maxAbsError = 0` при
  допуске `2e-6`. При одинаковых параметрах WAV побайтово совпал с базой для
  PCM24 и Float32, включая EQ, limiter, style, sends и trim. WAV после импорта
  44.1 → 48 кГц также совпал побайтово. AUD-09 short-read/destination-тесты сохранены.
- `clang-format --dry-run --Werror`, `git diff --check`: PASS.
- RT-аудит: `onAudioReady` и FIX-5 публикации сохранены; новые decode, snapshot,
  registry lookup, shared ownership, I/O и cleanup вызываются только на
  control/worker/JNI путях. Capture clock и DSP-формулы сохранены.
- Android APK компилирует JNI для `arm64-v8a` и `x86_64`. Дополнительный
  `host-jni.sh` использует production JNI и host Oboe boundary на OpenJDK.
  Это не Android JNI/SAF/MediaStore E2E и не HIL. Физический USB и реальные
  аудиозадержки на устройстве не проверялись.
