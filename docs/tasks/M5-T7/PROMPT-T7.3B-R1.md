# Prompt для новой сессии — T7.3b.1 R1

Скопируй текст ниже в новую сессию (из корня `android-daw`).

---

Продолжаем **M5-T7.3b.1** в `/home/obuhow/projects/android-daw` на ветке
`feat/m5-spec021-signal-path-integration` от базы
`d573091c9d8a61a5937c8ba88eebe838981c1a5a` (Workflow из `AGENTS.md`: CI-first,
один чекпоинт за сессию, RESOURCE-GUARD-02 для тяжёлых локальных операций).
Пакет подготовки уже закоммичен и запушен: `1dd22d4e5166feced81c20575e9c2eeb4332b429`
(`docs(m5): prepare T7.3b.1 continuation package (#T7.3b.1)`) — HEAD новой сессии,
рабочее дерево должно быть чистым.

Полное состояние: `docs/tasks/M5-T7/HANDOFF-T7.3B-R1.md`. Читай сначала его, затем
`AGENTS.md`, `docs/specs/021-m5-signal-path-integration.md`, `docs/tasks/M5-T7/TASK.md`
и `docs/tasks/M5-T7/ACCEPTANCE.md` (разделы T7.3a). Исходники открывай только по
диапазонам из раздела 5 handoff'а — целиком большие файлы не перечитывай.

## Цель

Подключить принятую инфраструктуру подготовки M5 (T7.3a, `0f7638dea2bb29e933547f0e94000b4b5a7f2005`)
к реальному нативному жизненному циклу `AudioEngine`:

неизменяемый запрос из снимка проекта (собирается вне RT) → совместимый Ready-бандл →
активация только на доказанной остановленной границе.

Вне объёма: замена на ходу воспроизведения, seek, PDC (T7.3b.2/T7.3b.3), проводка
Kotlin/JNI cache root (T7.3c), любой merge, новые ветки/worktree/clone, посторонний
дефект Aggregate-отчёта.

## Жёсткие правила

- Движок строго 48 kHz-only: несовместимый M5-запрос отвергать явно, M4 оставлять
  действующим, PCM не переинтерпретировать.
- M5 выключен по умолчанию; поведение M4 и нулевая добавленная задержка сохраняются;
  регрессия `maxAbs <= 2e-6` (предпочтительно бит-в-бит) против `/tmp/opencode/t72-baseline`.
- RT-callback: без heap alloc/free, мьютексов, I/O, JNI, join worker'а, операций с
  реестрами, смены владения `shared_ptr`, неограниченных повторов, логирования/сисколлов.
- Квоты: 128 MiB worker/temp, 64 MiB resident PCM, 32 MiB timeline/indexes, 224 MiB
  aggregate, 1 GiB production disk cache; отказ → `ResourceLimited` с безопасным M4.
- Публиковать только полные совместимые бандлы; активировать только при доказанной
  тишине callback'а (закрытый выходной поток), не по одному флагу; бесшовная замена на
  ходу запрещена; не освобождать ресурсы, пока callback может на них ссылаться.
- Верификация: инкрементальный Release, максимум `-j2`, CTest `-j1`, сначала целевые
  тесты; никаких тяжёлых локальных sanitizer/Android-сборок; регистраций CTest не
  меньше 649.
- Тесты: детерминированные барьеры/защёлки, **без sleep**, через реальные нативные
  точки входа `AudioEngine` (host `core_dsp_tests`, fake Oboe).
- `clang-format` (`/home/obuhow/.local/bin/clang-format`) и `git diff --check`.
- Перед коммитом обновить `HANDOFF.md`, `docs/tasks/M5-T7/STATUS.json`,
  `docs/tasks/M5-T7/ACCEPTANCE.md`.
- Коммит строго:
  `feat(m5): integrate preparation lifecycle into AudioEngine (#T7.3b.1) [verify-no-storage]`
  Push non-force, затем проверить точный remote SHA ограниченными командами.
- Не ждать CI, не мержить.

## Обязательные сценарии (13)

Четырнадцатый сценарий в исходном задании упомянут только по номеру и нигде не описан;
по решению владельца задачи он исключён из обязательного набора. Если архитектор его
назовёт — оформить отдельным чекпоинтом.

1. M5 disabled parity — M4 не изменён, M5 по умолчанию выключен.
2. Ready — совместимый запрос даёт полный Ready-бандл.
3. Stopped activation — только при остановленном транспорте и доказанной тишине callback'а.
4. Incomplete/stale rejection — неполный бандл или устаревшая generation не активируются.
5. Supersede-cancel — новый запрос отменяет старый, stale-активации нет.
6. PCM lifetime — исходный PCM пиннится до ack worker'а; освобождения при живом callback нет.
7. Quota rejection — сверх бюджета → `ResourceLimited`, безопасный M4.
8. Incompatible rate — не-48 kHz отвергается явно, M4 сохранён, PCM не переинтерпретирован.
9. Missing Vocal — Bass не подставляется вместо Vocal, зависимость видна в статусе.
10. Shutdown while running — worker безопасно join'ится вне RT, нет detached-потоков.
11. Retired bundle lifetime — retiring-бандл освобождается только после ack активного чтения.
12. No RT allocation — в callback нет alloc/free/mutex/IO/JNI/join.
13. Real nonzero output — M5-путь даёт ненулевой звук, не тишину.

## Порядок работы

1. `AudioEngine.h` / `AudioEngine.cpp`: M5 API/состояние (`M5Request`, `M5State`,
   `M5Reason`, `M5Status`, `setM5CacheRoot`, `requestM5`, `disableM5`, `pollM5`,
   `activateM5AtStoppedBoundary`, `waitForM5WorkerForTest`, приватный `M5Preparation`),
   снимок запроса, pump worker'а, активация на границе `closeOutputStream()`, join при
   shutdown (деструктор 201-206, `stopPlaybackLocked` 501-512), причины статуса.
2. `SignalPath`: `detachM5`, `setM5BlockEnabled`, `m5Applied`.
3. `M5RenderCoordinator` / `M5RenderWorker`: `deactivateAtStoppedBoundary`,
   `readyResources`, `requestedBundle`, геттер aggregate-байт, `waitForStoppedForTest`.
4. Проводка `SignalPath::configureM5` после `signalPath_.prepare(preparedRate)`
   (`AudioEngine.cpp:653`) и после каждой повторной подготовки; detach только на
   доказанной остановленной границе; `projectSample` — из существующего callback-пути
   (`AudioEngine.cpp:1745`).
5. Тесты 13 сценариев + регрессия M4.
6. Локальная проверка, форматирование, гигиена.
7. Документы и коммит, push, проверка remote SHA.

## Финальный отчёт

Точный base/final SHA, изменённые файлы, трасса частоты дискретизации, таблица
зависимостей, схема владения потоками/жизненного цикла, протокол
публикации/retirement, доказательства квот, доказательства по 13 сценариям на уровне
`AudioEngine`, измерения M4, результаты RT-аллокаций, дельта CTest, использование
ресурсов, CI URL, оставшиеся блокеры/UNVERIFIED критерии.

Ожидаемый статус: `T7_3B_1_SUBMITTED_FOR_CI`.
