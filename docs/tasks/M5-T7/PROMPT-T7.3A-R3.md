# Prompt для новой сессии — T7.3a R3

Продолжение работы по R3. Полное состояние: `docs/tasks/M5-T7/HANDOFF-T7.3A-R3.md`.
Скопируй текст ниже в новую сессию (из корня `android-daw`).

---

Продолжаем T7.3a R3 на ветке `feat/m5-spec021-signal-path-integration` от базы
`e3a2a05c5838f09283c2e8fa50dfd9f3ad3be7a0` (Workflow из `AGENTS.md`: CI-first,
один чекпоинт за сессию, RESOURCE-GUARD-02 обязателен для тяжёлых локальных
операций).

Сначала прочитай (в этом порядке, экономно):
1. `docs/tasks/M5-T7/HANDOFF-T7.3A-R3.md` — состояние R3, весь контекст.
2. `docs/tasks/M5-T7/ACCEPTANCE.md` (раздел R2) и `docs/specs/021-m5-signal-path-integration.md` (только T7.3a).
3. `git status -s` и `git diff` — в рабочем дереве уже лежит незакоммиченная часть R3.

Состояние: R2 закоммичен и отправлен (`af0348b`). R3 частично реализован в рабочем
дереве, **не закоммичен**: 9 изменённых файлов + новый
`core-dsp/src/m5/M5PreparationMemoryScope.h`. Ничего не принято: нельзя мержить в
`feat/m5-adaptive-acoustics`, нельзя начинать T7.3b, нельзя ослаблять критерии
T7.3a. Не переделывай уже готовое.

Уже сделано (см. handoff, разделы 2-4):
- контракт 48 kHz (preflight + `activateConfiguration` сверяет rate с identity), 44100 PCM не трактуется как 48000;
- семантика отсутствующего Vocal: пустой lead, нейтральные Breath/pitch, Bass никогда не становится lead, Keys/Bass harmonic context сохраняется, release/hold без изменений;
- 4 теста Vocal (нет/тишина/звук/Bass-only), тест отказа 44100, независимый prefetch-window (по умолчанию 96000 кадров = 2 с = 2000 мс при 48 kHz, клампится по покрытию/пулу/таймлайнам), тесты при partition 128/256/512/4096 и полный initial window для Ready;
- аудит lifecycle: воспроизведённых дефектов нет, production-код не менять без воспроизведения.

Осталось сделать:
1. **Memory witness** (главный незакрытый пункт). Отдельный standalone witness
   (не CTest), по образцу `core-dsp/tests/witnesses/M5StorageWitness.cpp`:
   - измеряет подготовкой владеемые ёмкости и пик живых байт по категориям: incremental analysis, MicroTuner, KeysTail, FFT/resampler scratch, timeline/PCM page pools, prefetch, bundle metadata, DSP/PDC reservations, active/pending/retiring/cancelled-but-running resources;
   - отделяет source PCM ownership от инкрементальных M5-аллокаций; RSS меряет отдельно (`getrusage`);
   - короткий прогон и прогон длиннее resident window (пул PCM ~5.46 с; например 15 с и 60 с) доказывают, что RAM-ёмкости не растут с длиной источника;
   - проверяет `kWorkerWorkspaceBytes` = 4 MiB и admission по бюджетам 128 MiB worker/temp, 64 MiB resident PCM, 32 MiB resident timelines, 224 MiB aggregate, 1 GiB disk (reserved vs measured, без partial admission);
   - cancelled-but-running: рендер-функция с atomic «started» и защёлкой; после `cancel()` резервации ненулевые и entry ещё resident, после защёлки и `advance()` до generation-specific stop barrier — нулевые, без sleep.
   - Зарегистрировать target в `core-dsp/CMakeLists.txt` после `m5_storage_witness` (вручную, вне CTest) и подключить сборку/запуск в `.github/workflows/storage-witness-fast.yml`, не меняя существующий witness и загрузку артефакта `storage-witness-fast-metrics`. Продумать, как скомпилировать аннотированные TU с `M5_PREPARATION_MEMORY_WITNESS` (OBJECT-библиотека перед `core_dsp`, без linker-хаков) и проверить отсутствие duplicate symbols.
2. **Локальная верификация** (если хост отпустит): Release `-Werror`, `-j2` максимум, `ctest -j1`; RED-to-GREEN для 7 новых тестов (временно откатить неттестовые изменения, оставив тест). Если swap всё ещё ≥ 90% (сейчас ~99.7%, свободно ~5.1 GiB) — не запускать сборку, зафиксировать RED как UNVERIFIED и опираться на CI на точном SHA. Локальные санитайзеры запрещены.
3. **Объяснить 634 vs 635** в CTest manifest: локально максимум 642 тестов, ни одного манифеста с 634/635; между `af0348b` и `e3a2a05` файлы регистрации тестов не менялись, значит разница в 1 тест не может быть изменением регистрации. Точную причину можно установить только по CI-артефактам `qa-out` (`run_ctest_manifest.sh`); если артефакты недоступны (нет `gh`, 401/404), честно оставить UNVERIFIED.
4. **Санитизируй финальный diff**: `clang-format` через `~/.local/bin/clang-format`, `git diff --check`.
5. **Отправка**: обнови `HANDOFF.md`, `docs/tasks/M5-T7/STATUS.json` (`T7_3A_R3_SUBMITTED_FOR_CI`) и `docs/tasks/M5-T7/ACCEPTANCE.md`; коммит строго с сообщением `fix(m5): finalize preparation semantics and resource bounds (#T7.3a-R3) [verify-no-storage]`; push non-force; проверь точный remote SHA (`git ls-remote`). Не ждать CI, не мержить, не начинать T7.3b, не менять UI/schema.

Финальный отчёт: точный base/final SHA, изменённые файлы, RED-to-GREEN
доказательства (или UNVERIFIED с причиной), контракт частоты дискретизации,
prefetch coverage в кадрах и мс, измерения аллокаций по категориям, reserved vs
measured peak, доказательства concurrent admission, выводы lifecycle-аудита,
объяснение разницы 634/635, оставшиеся UNVERIFIED критерии.

Инварианты: RT-callback без аллокаций/локов/IO/JNI; `core-dsp` без Android
SDK/Oboe; generation 0 запрещена; Ready только после finalize всех stores и
полного initial window; retired освобождать только после detach читателя.
