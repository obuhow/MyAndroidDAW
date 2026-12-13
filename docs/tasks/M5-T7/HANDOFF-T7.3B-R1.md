# M5-T7.3b.1 handoff — R1

Живой документ для продолжения **M5-T7.3b.1** в новой сессии. Заменяет временный
`/tmp/opencode/t7.3b.1-continuation/HANDOFF.md` (та копия больше не авторитетна).

Спецификация `docs/specs/021-m5-signal-path-integration.md` и спецификации 015-020
имеют приоритет над этим handoff при конфликте.

---

## 1. Identity

- Репозиторий: `/home/obuhow/projects/android-daw`
- Ветка: `feat/m5-spec021-signal-path-integration` (remote `git@mygithub:obuhow/MyAndroidDAW.git`)
- База кода (принятый базис): `d573091c9d8a61a5937c8ba88eebe838981c1a5a`
  (`docs(m5): accept bounded preparation infrastructure (#T7.3a)`)
- Принятый код T7.3a: `0f7638dea2bb29e933547f0e94000b4b5a7f2005`
- Статус T7.3a: `T7_3A_INTEGRATED_WITH_DOCUMENTED_LIMITATIONS`
- Пакет подготовки (`HANDOFF-T7.3B-R1.md`, `PROMPT-T7.3B-R1.md`,
  `CHECKLIST-T7.3B-R1.md`, правки `HANDOFF.md`, `ACCEPTANCE.md`, `STATUS.json`) —
  отдельный `docs(m5): ...` коммит поверх `d573091`; на старте новой сессии HEAD =
  этот коммит (`git log -1 --format=%H`), рабочее дерево чистое.
- `gh` CLI отсутствует: CI проверяется через API/URL, не через `gh run view`.

## 2. Цель и объём

Выполнить **только M5-T7.3b.1**: подключить принятую инфраструктуру подготовки M5 к
реальному нативному жизненному циклу `AudioEngine`.

В объёме:

- Неизменяемый M5-запрос (`M5Request`), собранный из снимка проекта `AudioEngine`
  **вне** RT.
- Жизненный цикл подготовки, принадлежащий `AudioEngine`: один управляемый worker,
  ограниченная очередь, latest-request-wins, кооперативная отмена,
  generation-specific completion/ack, отсутствие stale-активации, безопасный join
  вне RT, явные состояния requested vs effective.
- Публикация только полных совместимых Ready-бандлов; активация только в
  остановленном состоянии с **доказанной** тишиной callback'а.
- Нативные причины статуса, включая явную несовместимость частоты дискретизации, при
  сохранении безопасного M4.
- Тесты уровня `AudioEngine` и обновление документации/статуса.

Вне объёма (следующие чекпоинты):

- T7.3b.2 / T7.3b.3: замена на ходу воспроизведения, seek, интеграция PDC.
- T7.3c: проводка cache root через Kotlin/JNI (нативный контракт можно выставить,
  JNI-обвязку — отложить).
- Любой merge в main/интеграционную ветку; новые ветки/worktree/clone.
- Исправление постороннего дефекта Aggregate-отчёта памяти.

## 3. Обязательные ограничения

### Частота дискретизации (трасса закрыта)

Нативный движок строго 48 kHz-only, ресемплера нет нигде:

- `AudioEngine::decodeClip` отвергает WAV с rate != 48000.
- `startTransportLocked` отвергает смешанные частоты дорожек.
- `prepareTransportOutputLocked` отвергает частоту устройства, отличную от
  запрошенной.
- `M5RenderPreparation::preflight` требует `work.sampleRate == kSampleRate` (48000).

Следствие: несовместимый M5-запрос отвергается явно, M4 остаётся действующим, PCM
никогда не переинтерпретируется. Поддержка иной analysis-частоты без одобрения
архитектора запрещена.

### RT-callback (`onAudioReady`)

Запрещено: heap alloc/free, мьютексы, I/O, JNI, join worker'а, операции с реестрами,
смена владения `shared_ptr`, неограниченные повторы, логирование/сисколлы, seqlock над
неатомарным payload. Проверять host/fake Oboe.

### Квоты

- worker/temp: 128 MiB
- resident PCM: 64 MiB
- timeline/indexes: 32 MiB
- aggregate: 224 MiB
- production disk cache: 1 GiB
- Тестовая квота 32 GiB никогда не является production-дефолтом.
- Учитывать pending/active/retiring/cancelled-running; активные записи не вытеснять;
  исходные WAV не модифицировать; при отказе — `ResourceLimited` с безопасным M4.
- Cache root задаётся вне RT.

### Активация и время жизни

- Публиковать только полные совместимые Ready-бандлы (identity, finalized-стримы,
  начальное окно воспроизведения, DSP-конфиг, generation, проверенная частота).
- Активировать только при остановленном транспорте **и** доказанной тишине callback'а.
  Одного флага `isPlaying_`/`playbackActive_` недостаточно.
- Не освобождать ресурсы, пока callback может на них ссылаться; при небезопасной
  активации откладывать; бесшовная замена на ходу запрещена.

### Сохранение M4

- M5 выключен по умолчанию.
- Сохранять перечисленное поведение M4 и нулевую добавленную задержку.
- Цель регрессии `maxAbs <= 2e-6`, предпочтительно бит-в-бит, против независимой
  принятой базы `/tmp/opencode/t72-baseline` (`current.pcm`, `old.pcm`, `probe.cpp`,
  `targeted.xml`, `partitions.xml`, memory witness).

### Верификация и CI

- Инкрементальная Release-сборка, максимум 2 job; CTest `-j1`; сначала целевые тесты;
  никаких одновременных тяжёлых стадий; никаких тяжёлых локальных
  sanitizer/Android-сборок (это CI).
- Сохранить не менее 649 принятых регистраций CTest.
- `clang-format` и `git diff --check`.
- Коммит с `[verify-no-storage]`; push non-force; проверить remote SHA ограниченными
  командами.

## 4. Уже принятые решения (не пересматривать)

1. **Трасса частоты закрыта**: все нативные пути 48 kHz-only, поэтому
   `M5RenderPreparation::preflight` отвергает несовместимые частоты; M4 остаётся
   действующим; причина выставляется в нативном M5-статусе.
2. **Архитектура интеграции**: `AudioEngine` снимает владение/геометрию клипов под
   `controlMutex_`, собирает неизменяемый запрос вне RT, публикует/активирует только на
   границе закрытого выходного потока. `closeOutputStream()` делает `requestStop()`,
   затем `close()`, поэтому после него callback работать не может. Host fake Oboe
   сериализует `process()` против `requestStop()`/`close()` через
   `outputCallbackMutex` — граница детерминирована в тестах.
3. **Первый нативный маршрут** использует резидентный modulation timeline. Rolling
   prefetch, seek и PDC остаются на потом и документируются как ограничения.
4. **Цель интеграции**: принятый `M5RenderCoordinator` (ёмкость 2 по умолчанию,
   клампится к `kMaxEntries = 8`) плюс его единственный `M5RenderWorker`;
   `M5RenderPreparation::callback(Config)` — не-RT render-функция;
   `M5RenderBundle`/`M5FinalizedResource` — граница владения.
5. **Семантика координатора, на которую опираемся**:
   - деструктор сбрасывает/join'ит worker, затем освобождает записи;
   - `request()` отвергает устаревшие номера запросов, коалесцирует существующие
     identity, отменяет вытесненные неактивные записи;
   - `advance()` сначала вычерпывает completions, затем stop-barriers, затем делает
     один ограниченный повтор submission; это контрольный pump, в RT его вызывать
     нельзя;
   - `activateAtStoppedBoundary()` требует `State::Ready` и `identity == requested_`,
     переводит предыдущую активную запись в `Stale` с
     `callbackReadOutstanding = true`;
   - `acknowledgeActiveRead(identity, generation)` снимает флаг; `reclaimRetired()`
     освобождает retiring-запись;
   - `activateConfiguration()` требует включённый конфиг, совпадение частоты
     (44100/48000) с identity и `projectSample >= 0`.
6. **Планируемый API `AudioEngine`**:
   - `M5Request { project, sampleRate, startSample, endSample, leadVocal, breath }`
   - `M5State` = alias `M5RenderCoordinator::State`
   - `M5Reason { None, Disabled, IncompatibleRate, InvalidRequest, CacheUnavailable,
     ResourceLimited, PreparationFailed, ProjectChanged, AwaitingStoppedBoundary,
     OutsideInitialWindow, PlaybackDependency }`
   - `M5Status { requested, effective, leadVocalAvailable, state, reason,
     requestedIdentity, activeIdentity, activeGeneration, completedStreams,
     requiredStreams, latencySamples, reserved }`
   - `setM5CacheRoot`, `requestM5`, `disableM5`, `pollM5`,
     `activateM5AtStoppedBoundary`, `waitForM5WorkerForTest`
   - приватный `M5Preparation` владеет cache root/directory, координатором, бюджетом,
     запросом, identity, счётчиком generation и причиной.
7. **Дополнения к принятому M5-коду** (их сейчас нет, их надо добавить):
   - `SignalPath::detachM5`, `setM5BlockEnabled`, `m5Applied`
   - `M5RenderCoordinator::deactivateAtStoppedBoundary`, `readyResources`,
     `requestedBundle`, геттер aggregate-байт
   - `M5RenderWorker::waitForStoppedForTest`
8. **Сборка запроса** обязана покрыть: владение/ревизию исходного PCM, геометрию и trim
   клипа, identity/роли дорожек, Lead Vocal, mute/solo/gain, настройки M5 и релевантные
   M4, частоту/диапазон, generation, identity алгоритма/таймлайна. Никаких копий PCM
   всего проекта; исходный PCM пиннится до ack от worker'а; Bass никогда не
   подставляется вместо отсутствующего Vocal; недоступные зависимости документируются.

## 5. Карта источников (проверенные точки)

### `app/src/main/cpp/AudioEngine.h`

- Публичный API ~110-235; приватные константы 237-246
  (`kMaxCallbackFrames = 4096`, `kDefaultOutputSampleRate = 48000`,
  `kPayloadCacheBytes = 64 MiB`).
- `ClipPayload` 254-263 (`samples`, `sampleRate`, `channels`, `totalFrames`,
  `byteSize()`); `ClipDescriptor` 268-273; `TrackClipSlot` 276-282
  (`owner`, `clipId`, `descriptor`); `TrackClipSlots` 284.
- Приватные helper'ы 286-330; транспортные поля 442-455 (`playheadFrames_`,
  `pendingSeekFrame_`, `isPlaying_`, `recordingTrackIndex_`).
- `trackClips_` 459, `trackGeneration_` 461, `retiredPayloads_` 464,
  `payloadCache_` 466, `audioReaders_` 469.
- `trackGain_` 472, `trackPan_` 473, `trackMuted_` 474, `trackSolo_` 475.
- `styleSnapshot_` / `currentStyleSnapshot_` ~508-509; `trackRole_` 501.
- `signalPath_` 539; далее spec 013 reference-tone и поля записи, последний член
  `recordingError_` 556.

### `app/src/main/cpp/AudioEngine.cpp`

- Конструктор 169; деструктор 201-206 (блокирует `controlMutex_`, зовёт
  `stopRecordingLocked()` / `stopPlaybackLocked()`).
- `stopPlaybackLocked()` 501-512: `playbackActive_ = false`, `isPlaying_ = false`,
  `workerCondition_.notify_all()`, `closeOutputStream()` 506, обнуление пиков,
  `reapRetiredPayloadsLocked()` 511.
- `startTransportLocked()` 554; `stopTransportLocked()` 589.
- `prepareTransportOutputLocked()` 615-658: открывает candidate, проверяет
  rate/channels/format, `closeOutputStream()` 638, ставит `outputStream_`,
  `metronome_.prepare`, `tempoGrid_.setSampleRate`, `masterLimiter_.prepare`,
  `signalPath_.prepare(preparedRate)` 653, `fxResetRequested_`, `outputCallbackFrames_`.
- `startPreparedOutputLocked()` 660-673 (`isPlaying_` до `requestStart()`).
- `reapRetiredPayloadsLocked()` 791; `decodeClip` 767.
- `closeOutputStream()` 1363-1389: сброс `outputIdentity_`, `requestStop()`, `close()`,
  `outputStream_.reset()`, обнуление метрик, инвалидация выравнивания.
- `onAudioReady` 1390; сброс транспорта и `signalPath_.reset()` 1534;
  `signalPath_.setM5ProjectSample(currentPlayhead)` 1745 и `signalPath_.process(...)`
  1746; host-хук `test::beforeOutputTelemetry` 1848.
- `onErrorAfterClose` 1926.

### `core-dsp/include/dsp/SignalPath.h` / `core-dsp/src/SignalPath.cpp`

- `configureM5` объявлен 109; `setM5ProjectSample` 110-113; `m5Status` 114-116;
  `m5LatencySamples` 117-119; `m5Path_` 208; `m5Configured_` 209.
- `SignalPath::prepare()` 51-93: **сбрасывает `m5Configured_ = false` и пересоздаёт
  `m5Path_`** (строка 53) — значит `configureM5` нужно переподключать после каждого
  `signalPath_.prepare(...)` (AudioEngine.cpp:653).
- `configureM5` 95-106: требует `prepared_` и ненулевой `m5Path_`; при неудаче
  `m5Path_->prepare(config)` ставит `m5Configured_ = false` и возвращает false; при
  успехе `m5Configured_ = config.enabled`.
- `reset()` 129; M5-ветка обработки 503-545: перехватывает вывод только если
  `processInterleaved` вернул `M5PathStatus::Ready`, затем reverb alignment/glue/limiter
  и `return`; иначе полный M4-микс (частичного микса не бывает).

### M5-код

- `core-dsp/include/dsp/m5/M5RenderCoordinator.h`:
  - `State { Disabled, Pending, Rendering, Ready, Active, Cancelled, Failed,
    ResourceLimited, Stale }`, `RequestResult { Accepted, Coalesced, ResourceLimited,
    Invalid }`, `ResourceBudget = M5RenderBudget`.
  - `Request` (34-53): `identity`, `requiredStreams`, `startSample`, `endSample`,
    `reservationBytes` (legacy), `workerTempBytes`, `residentPcmBytes`,
    `residentTimelineBytes`, `aggregateBytes`, `diskCacheBytes`, `sourcePcm`,
    `renderFunction`, `vocalPcm`, `keysPcm`.
  - `PublishedBundle` (55-63); конструкторы 66-71 (capacity клампится к `kMaxEntries`);
    API 73-109; геттеры 92-109 — **нет** aggregate-геттера, `requestedBundle`,
    `readyResources`; private `Entry` 111-133, `kMaxEntries = 8` 142.
- `core-dsp/src/m5/M5RenderCoordinator.cpp`: деструктор 33-47; `request`/`reserve`
  ~100-130; `releaseEntry` 60-90 (`bundle != nullptr && !callbackReadOutstanding &&
  workerStopped`); `advance` 265-305; `submit` 308-330 (собирает
  `M5RenderWorkRequest{identity, generation, requiredStreams, start, end,
  identity.sampleRate, sourcePcm, {workerTemp, residentPcm, residentTimeline,
  aggregate, diskCache}, vocalPcm, keysPcm}`); `acceptCompletion` 332+;
  `activateAtStoppedBoundary` 427-444; `acknowledgeActiveRead` 446-464;
  `reclaimRetired` 466-468; `activateConfiguration` 470-481; `activeBundle`/
  `activeResources` 483-492.
- `core-dsp/include/dsp/m5/M5RenderWorker.h`: `M5RenderBudget` 15-23
  (128/64/32/224 MiB, 1 GiB); `M5PreparationPcmSource` 32-37 (`covers`, `read`);
  `M5RenderWorkRequest` 39-51; worker API 64-75 (`submit`, `cancel`,
  `pollCompletion`, `pollStopped`, `waitForStart`, `stop`, `running`) — **нет**
  `waitForStoppedForTest`. Реализация: одна pending-ячейка, completions 32,
  `kStoppedCapacity = 32`.
- `core-dsp/include/dsp/m5/M5RenderPreparation.h`: `kPcmSlots = 64`,
  `kTimelineSlots = 16`, `kMaxPcmPageFrames = 4096`, `kSampleRate = 48000`,
  `kDefaultPrefetchFrames = 96000`, `kWorkerWorkspaceBytes = 4 MiB`; `Config`
  (cacheRoot, budget, pcmPageFrames, timelinePageFrames, partition,
  prefetchWindowFrames, residentGeneration, keysRevision, tuner, wet);
  `prepare(work, cancel, sink)`; `static callback(Config)`.
- `core-dsp/include/dsp/m5/M5SignalPath.h`: `M5PathStatus`, `M5PreparedPcm`
  (borrowed: context/read/identity/expectedIdentity/rate/start/end/required),
  `M5SignalPathConfig` (enabled, require*, keysTailEnabled, sampleRate,
  modulation/harmonicRevision, projectSample, providers, features, tunedBass,
  keysTail, mirror/breath/tremolo/microDetune/resonator/ghostSelector/ghost/glue),
  `processInterleaved`, private `preflight`.
- `core-dsp/include/dsp/m5/M5CacheStore.h`: `M5Quota` 70-81; `M5BundleStream` 83-88.
- `core-dsp/include/dsp/m5/M5RenderIdentity.h`: 18 полей + `valid()` (project,
  sourceRevision, request != 0; sampleRate > 0; startSample >= 0;
  endSample >= startSample).
- `core-dsp/include/dsp/m5/M5RenderBundle.h`: `M5StreamCompletion` 162-172;
  `M5RenderBundle` 174-248 (`accept`, `readiness`, `completedMask`, `resource`,
  `pcmResource`, `timelineResource`, `wetResource`, `servicePlaybackWindow`).

### Тесты и инфраструктура

- `core-dsp/tests/AudioEngineRecordingTest.cpp` (777 строк, 30 тестов), фикстура
  `AudioEngineRecording` (SetUp/TearDown сбрасывают `Streams::input/output` и
  `actualInputRate/actualOutputRate`, хуки `beforeWavWrite`, `beforeWavFlush`,
  `beforeNextPcmRead`, `daw::test::beforeOutputTelemetry`).
- `core-dsp/tests/support/oboe/Oboe.h`: `AudioStream` с `outputCallbackMutex`,
  `process()` блокирует его для Output, `requestStop()`/`close()` тоже.
- `core-dsp/tests/support/oboe/AudioStreamBuilder.h`: `actualOutputRate` подменяет
  частоту.
- `core-dsp/CMakeLists.txt`: `core_dsp_tests` (111 `AudioEngineRecordingTest.cpp`;
  145-147 `M5SignalPathTest`, `M5RenderCoordinatorTest`, `M5RenderPreparationTest`),
  компилирует `app/src/main/cpp/AudioEngine.cpp` с `AUDIO_ENGINE_HOST_TEST` и
  include-путями `app/src/main/cpp` + `tests/support`.
- `app/src/main/cpp/CMakeLists.txt`: `daw_engine` = `AudioEngine.cpp` + `JniBridge.cpp`,
  `-Wall -Wextra -Wpedantic -Werror`.

### CI

- `.github/workflows/ci.yml`: push в `feat/**`; тяжёлые job'ы пропускаются, если ветка
  `feat/m5-spec021-signal-path-integration` и в сообщении нет `[full-ci]` /
  `[verify-no-storage]`. clang-format job выполняется всегда (пути `core-dsp`,
  `app/src/main/cpp`).
- `.github/workflows/storage-witness-fast.yml`: на push в эту ветку; считает
  `[verify-no-storage]` в сообщении.
- `.github/workflows/dsp-extended.yml`: `workflow_dispatch` для этой ветки.
- `.github/workflows/release.yml`: по тегу.

## 6. Проверенные факты (не переоткрывать)

- `M5RenderCoordinator::releaseEntry` отказывает, если
  `bundle == nullptr || callbackReadOutstanding || !workerStopped`.
- `request()` отвергает невалидную identity, пустые стримы, плохой диапазон, ёмкость и
  исчерпанную квоту generation; вытесняет более старые неактивные записи;
  кооперативная отмена держит вытесненную запись резидентной до её stop-barrier.
- `activateConfiguration()` требует `activeIndex_ != kNoIndex`, `State::Active`,
  совпадения identity, включённого конфига, rate 44100/48000 == identity.sampleRate,
  `projectSample >= 0`.
- `SignalPath::prepare()` пересоздаёт отключённый `m5Path_` → `configureM5` обязателен
  после каждой подготовки выхода.
- `prepareTransportOutputLocked` требует ровно запрошенную частоту, stereo, float и
  сначала закрывает старый поток.
- `M5RenderPreparation::preflight` проверяет 48000, идентичность identity/запроса,
  покрытие источника и квоты; `prepare()` ловит `bad_alloc` → `ResourceLimited`,
  прочие исключения → `Failed`, при отмене → `Cancelled`.
- Роли: `work.vocalPcm` даёт lead; при его отсутствии lead пуст, Breath/pitch
  нейтральны, Bass никогда не становится lead; `keysPcm` при отсутствии подменяется
  Bass только для Keys/harmonic-контекста.
- `M5RenderBundle` принимает только finalized-ресурсы; `Ready` — когда закрыты все
  обязательные стримы.

## 7. Состояние работы

Сделано (сессии анализа, только чтение/анализ кода — реализация ещё не начата):

- Ветка/база подтверждены, дерево чистое.
- Прочитаны `AGENTS.md`, spec 021, `TASK.md`, `STATUS.json`, `ACCEPTANCE.md`,
  `HANDOFF.md`, весь `AudioEngine.h`, карта всех определений `AudioEngine::`.
- Трасса частоты закрыта; семантика fake Oboe подтверждена.
- Прочитан весь релевантный M5-код (подготовка, координатор, worker, bundle,
  identity, signal path, resident reader, cache/timeline stores).
- Одна консолидированная попытка патча упала на несовпадении контекста в
  `AudioEngine.h` (`dsp::SignalPath signalPath_;` — после него есть ещё члены).
  **Ничего не применено.**
- Выпущен этот пакет подготовки (handoff, prompt, checklist, правки
  `HANDOFF.md`/`ACCEPTANCE.md`/`STATUS.json`).

Активно: ничего. Реализация T7.3b.1 ещё не начата; первым делом в новой сессии —
раздел 9.

## 8. Обязательные сценарии

Из исходного задания подтверждены **13** сценариев. Четырнадцатый в задании
упомянут по номеру, но его описание нигде не сохранилось (нет ни в репозитории, ни в
handoff'ах, ни в спецификации 021). По решению владельца задачи он **исключён** из
обязательного набора; если архитектор позже назовёт его — добавить отдельным
чекпоинтом, не блокируя T7.3b.1.

Тесты должны использовать детерминированные барьеры/защёлки, **без sleep**, и
проходить через реальные нативные точки входа `AudioEngine`.

1. M5 disabled parity — вывод M4 не изменён, M5 по умолчанию выключен.
2. Ready — совместимый запрос даёт полный Ready-бандл.
3. Stopped activation — активация только при остановленном транспорте и доказанной
   тишине callback'а.
4. Incomplete/stale rejection — неполный бандл или устаревшая generation никогда не
   активируются.
5. Supersede-cancel — новый запрос отменяет старый; stale-активации нет.
6. PCM lifetime — исходный PCM пиннится до ack от worker'а; освобождения нет, пока
   callback может ссылаться.
7. Quota rejection — запрос сверх бюджета → `ResourceLimited` с безопасным M4.
8. Incompatible rate — не-48 kHz запрос отвергается явно; M4 сохранён; PCM не
   переинтерпретирован.
9. Missing Vocal — Bass никогда не подставляется вместо отсутствующего Vocal;
   зависимость отражена в статусе.
10. Shutdown while running — worker безопасно join'ится вне RT; нет detached-потоков.
11. Retired bundle lifetime — retiring-бандл освобождается только после ack активного
    чтения.
12. No RT allocation — в callback нет alloc/free/mutex/IO/JNI/join (fake Oboe +
    обёртки аллокаций).
13. Real nonzero output — M5-путь даёт ненулевой звук, не тишину.

## 9. Следующие действия (по порядку)

1. **`AudioEngine.h` / `AudioEngine.cpp`**: M5 API/состояние, снимок запроса,
   pump worker'а, активация на границе закрытого потока, join при shutdown, причины
   статуса.
   - `AudioEngine.h`: публичный блок M5 рядом с остальным транспортом (после
     `isPlaybackActive()`/`hasOutputStreamError()`), приватный `M5Preparation`
     и его члены — рядом с `signalPath_` (539), но **после** последнего члена
     (`recordingError_`, 556) или отдельным блоком; вложенные типы — до приватных
     членов, как остальные.
   - `AudioEngine.cpp`: подключить `dsp/m5/...` заголовки; инициализация в
     конструкторе 169; shutdown в деструкторе 201 и `stopPlaybackLocked` 501
     (join worker'а вне RT, после `closeOutputStream()`).
2. **`SignalPath`**: `detachM5`, `setM5BlockEnabled`, `m5Applied`.
3. **`M5RenderCoordinator` / `M5RenderWorker`**: `deactivateAtStoppedBoundary`,
   `readyResources`, `requestedBundle`, геттер aggregate-байт,
   `waitForStoppedForTest`; при необходимости — «audible vocal» конверт для сценария 9.
4. **Проводка**: `SignalPath::configureM5` после `signalPath_.prepare(preparedRate)`
   (AudioEngine.cpp:653) и после каждой повторной подготовки; detach только на
   доказанной остановленной границе; `projectSample` — из существующего callback-пути
   (1745).
5. **Тесты**: 13 сценариев через реальные нативные точки входа, с защёлками; плюс
   регрессия M4 против `/tmp/opencode/t72-baseline`.
6. **Проверка**: целевые Release-тесты `-j1`, `clang-format`, `git diff --check`,
   подсчёт регистраций CTest (≥ 649 после переконфигурации).
7. **Документы**: `HANDOFF.md`, `docs/tasks/M5-T7/STATUS.json`,
   `docs/tasks/M5-T7/ACCEPTANCE.md` — до коммита.
8. **Коммит** ровно:
   `feat(m5): integrate preparation lifecycle into AudioEngine (#T7.3b.1) [verify-no-storage]`,
   push non-force, проверка remote SHA.
9. **Отчёт**: статус `T7_3B_1_SUBMITTED_FOR_CI`.

## 10. Окружение и resource guard

- clang-format: `/home/obuhow/.local/bin/clang-format`
- Локальные build-деревья (устаревшие по числу тестов):
  - `/tmp/opencode/m5-r1-build` — Release, сейчас **642** регистрации CTest.
  - `/tmp/opencode/android-daw-m5-tests` — **611** регистраций.
  - `/tmp/opencode/android-daw-m5-asan` — ASan (тяжёлые локальные прогоны запрещены).
- Принятое число регистраций — **649**; после добавления тестов дерево нужно
  переконфигурировать, иначе счёт не сопоставим.
- Хост на момент подготовки: 13.6 GiB RAM, доступно ~5.5 GiB, swap занят ~1.67 GiB из
  2 GiB. RESOURCE-GUARD-02: сборка только `-j2`, без параллельных тяжёлых стадий; при
  ухудшении памяти фиксировать UNVERIFIED и опираться на CI на точном SHA.
- `core_dsp_tests` компилирует `AudioEngine.cpp` с `AUDIO_ENGINE_HOST_TEST`.
- `/tmp/opencode/t72-baseline` — независимая база M4.

## 11. Ловушки и устаревшая информация

- `HANDOFF.md` и `ACCEPTANCE.md` содержат строки «Do not merge or start T7.3b»
  (HANDOFF ~30, 53, 66, 79, 142; ACCEPTANCE ~252, 310, 356). Эта задача
  **авторизует только T7.3b.1**; строки нужно переформулировать, а не подчиняться им.
  T7.3b.2 / T7.3b.3 / T7.3c и любой merge по-прежнему запрещены.
- `STATUS.json` до этой сессии содержал `next_action` про «не начинать T7.3b» — при
  работе обновить под T7.3b.1.
- Живой только корневой `HANDOFF.md`; копии в `build/m5-t7-r1/recovery` и
  `build/m5-t7-r2/recovery` — устаревшие артефакты восстановления.
- `/tmp/opencode/t7.3b.1-continuation/*` — временная копия предыдущей сессии; этот
  документ её заменяет.
- Не исправлять посторонний дефект Aggregate-отчёта памяти.
- Не создавать ветки/worktree/clone; не мержить.
- `gh` недоступен: CI-ссылки собирать через API/URL.
