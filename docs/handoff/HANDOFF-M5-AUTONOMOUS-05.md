# M5-AUTONOMOUS-05 — локальный чекпоинт T8.1a

**PARTIAL / SELF-VERIFIED.** Ветка `feat/m5-t8-atomic-combined`; база этого прохода `a86d9507521bf00ff091d98221dcab35cb5265c4` (`61611788399c9ef8551ebac0753ac95f06ce3859`). Принятый T7.4 `bcea61e` уже включён; повторная приёмка T7.4 не требуется. Итоговые SHA/tree — `git rev-parse HEAD HEAD^{tree}` в чекпоинте, содержащем этот handoff.

## Матрица свидетельств A–R

Это хостовые свидетельства. Инъекция `Error` прекращает транзакцию и проверяет её через новые экземпляры `StylePresetStore`, `ProjectStore` и `PresetDeletion`; Kotlin-тесты используют тестовый аналог native ack. Фактическое поколение Ready проверяет отдельная C++-фикстура.

| ID | Условие и свидетельство | Граница доказательства |
|---|---|---|
| A | Потерянная библиотека: `missingUnreadableAndMalformedLibraryEntriesPreserveEmbeddedStyleAcrossRestartAndSave` | Сохраняет embedded стиль при пересохранении. |
| B | Недоступная библиотека: тот же тест | Хостовая инъекция, не Android permissions. |
| C | Некорректный JSON: тот же тест | Не интерпретируется как удаление. |
| D | Явный tombstone: тот же тест | Очищает сохранённый стиль при чтении. |
| E | Неизменяемость factory: `presetDeletionRejectionAndPrecommitFailureKeepDurableStateAndDistinguishNativeRestoration` | До native apply. |
| F | До записи intent и после записи до ack: `presetDeletionReconstructsFromBothSidesOfCommitAndRetriesEachDurablePhase` | Fresh stores оставляют прежний проект. |
| G | Native reject: `presetDeletionRejectionAndPrecommitFailureKeepDurableStateAndDistinguishNativeRestoration` | Манифест, запись библиотеки и publish не затронуты. |
| H | Ack до rename: `presetDeletionReconstructsFromBothSidesOfCommitAndRetriesEachDurablePhase` | Fresh stores игнорируют неподтверждённый intent. |
| I | Ошибка rename и исход восстановления native: `presetDeletionRejectionAndPrecommitFailureKeepDurableStateAndDistinguishNativeRestoration` | Статусы restored и recovery-required различаются. |
| J | После rename, до sync: `presetDeletionReconstructsFromBothSidesOfCommitAndRetriesEachDurablePhase` | Хост видит rename; power-loss в этом окне отдельно не доказан. |
| K | После sync, до манифеста: тот же тест | Roll-forward из нового экземпляра хранилища. |
| L | Ошибка установки манифеста и повтор восстановления: тот же тест | Intent сохраняется, повтор идемпотентен. |
| M | Между манифестом, историей и финализацией: тот же тест | Проверяет стартовое восстановление; Undo/Redo между процессами не хранится. |
| N | Autosave и ожидание редактора: `appliedPresetDeletionOrdersAutosaveAndEditorReadsAcrossCommitAndRecoveryGate` | Запись старой ревизии отклоняется, при отказе после коммита доступ закрывается. |
| O | Open/Undo и native Ready: `openAndUndoWithRejectedPreviewKeepTheCommittedResourceBoundary` и `AuthoredConfigurationRejectsWithoutLosingReadyOrExport` | Native preview не отзывает Ready; отказ после начала замены дорожек ещё может отозвать поколение. |
| P | Play/Export изолированы editor mutex; штатное `addAndPlayWaitForOpenCommitOrRollback` | Нет полного D8-свидетельства для каждой пары операций и retirement. |
| Q | Host restart и отдельная реконструкция native при Open | Нужны проверка Android process death/FS (T9) и сквозная D8→JNI фикстура. |
| R | `m5_preparation_memory_witness`: admission, lifecycle, export-only, повтор cleanup | Metadata backing зарезервированы до аллокации; отделены от Live. Полное покрытие всех worker/control-plane аллокаций ещё проверяется. |

## Риск-регистр и решения

| Риск | Статус / условие закрытия |
|---|---|
| D8: native ack без долговечной фиксации | [ADR-M5-13](../specs/ADR-M5-13.md): при восстановлении авторитетен tombstone; ack сам по себе ничего не коммитит. Ошибка синхронизации после rename блокирует новое редактирование. Проверка файловой системы устройства — T9. |
| D8: блокировки хранилищ | Редактор и восстановление используют coroutine mutex; callback в них не входит. `ProjectStore.installPresetRemoval` и `StylePresetStore.validateDeletion` всё ещё держат монитор хранилища во время синхронизации файлов. Требование об отсутствии блокирующих lock на I/O этим чекпоинтом не закрыто. |
| O: отказ после начала разрушительной lane-операции | Полный rollback Ready остаётся приёмочным блокером. Preview защищает только ошибки, которые обнаруживаются до lane-мутаций; поздние I/O, отмена и потеря контекста требуют границы, на которой lane publish не может частично завершиться. |
| R: ownership, включая переменный cache path и cleanup | Алиасные экспортные pins удерживают свой shared backing и диск. Пулы, prefetch и resident providers остаются у Live. Нельзя считать совпадение backing-заряда с export-only доказательством покрытия всех одновременных аллокаций. |
| C: selective PCM reuse | Остаётся **приёмочным требованием**, заданным поправкой. Консервативная инвалидизация при реальном изменении Glue сохраняется; смена wire version сама по себе не меняет algorithm/cache versions. |
| V: неподтверждённые параметры | Glue Mix имеет production A/B. Авторский Follow остаётся saved-only; Vocal — референс, исходный PCM не изменяется; zero Follow identity подтверждается на tuner seam. |
| E: отсутствует точный удалённый run | Не использовать CI другого SHA или метаданные артефакта в качестве свидетельства. Нужны SHA/tree, mandatory и extended `full`, содержимое отчётов и ответ независимого рецензента. |

## Локальные проверки

- Gradle `:app:testDebugUnitTest`: 244/244, 28 suites. В D8 проверены восемь точек прерывания, включая окно между `rename` и подтверждением синхронизации каталога, а также ожидающие autosave и редактор. Отдельный Linux/JDK 21 syscall probe подтвердил последовательность `fsync(файл) → rename → fsync(каталог)` на хостовой файловой системе; это не проверка сохранности при потере питания на Android.
- Строгий Release: 788/788, 60,75 с; повторное измерение production parity: 8/8. Glue Mix 0/62,5%: peak A/B `0,17891037464141846` в Live и Export; Live↔Export побитово совпали для каждого Mix. PDC 47 кадров; sample rate 48 кГц, остановленный seek на кадр 10, блоки Live/Export 128/257.
- Сравнение R: на `a86d950` короткий production witness оставляет 3 551 B запрошенных heap-аллокаций Export с нулём зарезервированных байт. Новый критерий требует равенства запрошенных и зарезервированных байт в состоянии export-only, нулевых worker/PCM/timeline категорий, неизменного заряда при копировании pin и освобождения только после последнего владельца. Границы для переменных путей: доступно на байт меньше, ровно и на байт больше. Пределы 128/64/32/224 MiB и 1 GiB сохранены.
- Короткий R-прогон на чекпоинте: export-only `1 815 B` запрошено и зарезервировано, диск `274 128 B`, после последнего владельца и повтора cleanup — ноль. Это доказательство узкой границы export-only. После остановки worker отдельный активный Live удерживал `6 245 033 B` запрошенных аллокаций при `6 238 727 B` в ledger; полный R остаётся открытым из-за разницы `6 306 B`.
- C: `StudioSession.updateM5Configuration` подаёт preview и commit в один native-валидатор. Версионный ack проверяется перед публикацией; NoOp и отклонение сохраняют settings revision и подготовку; Accepted увеличивает ревизию один раз. Подготовка может провалиться после Accepted, сохраняя принятые настройки и прежний export pin. Policy C проверяется сравнением `DisabledAndCacheFailureMatchCompleteM4`. Не закрыты selective PCM reuse и сохранение Ready при позднем отказе lane replacement.

## Публикация и запрос независимой приёмки

SSH preflight: `no such identity: /home/obuhow/.ssh/gh` → `Permission denied (publickey)`. HTTPS: `could not read Username for 'https://github.com'`. Из целевого worktree с действующей авторизацией:

```sh
GIT_SSH_COMMAND='ssh -o BatchMode=yes' git push origin HEAD:refs/heads/feat/m5-t8-atomic-combined
```

Push с `[full-ci]` запускает `core-dsp Linux CI` и `DSP Extended Verification`. Сверить `head_sha` обоих прогонов и SHA/tree в extended report. Проверить содержимое APK, Kotlin XML, строгого Release, ASan/UBSan, TSan, preparation memory и storage (5 и 30 минут). В `release-manifest` лежат `t8.1a-revision.txt` и `t8.1a-numerical.xml` с production parity, Glue A/B и Export pin. Численные допуски не менять.

**Запрос независимому рецензенту:** проверить точный опубликованный SHA по матрице A–R, особенно состояние после `rename`/`fsync` ошибки, реальные Ready identity на обоих путях Open/Undo, агрегатный бюджет и финальное освобождение pin, согласованность статуса зафиксированной конфигурации и PCM reuse. Вернуть GO/NO-GO с конкретными проверенными артефактами и указанием оставшихся непроверенных границ. Запрос подготовлен локально; доставка и независимый результат отсутствуют. Интеграция требует отдельного GO архитектора.
