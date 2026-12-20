# M5-AUTONOMOUS-06 — четыре поправки T8.1a

Ветка `feat/m5-t8-atomic-combined`. База `0539a221de3d3341de7dfb5825372c579fa0f276`, дерево `994e01684cb45ae22c195d35ab543d25a82a2f93`. Кандидат — коммит с этим документом; SHA и дерево: `git rev-parse HEAD HEAD^{tree}`.

## Границы реализации

- **R1.** До поправки в состоянии Active свидетель измерил `6 245 033 B` запрошенной памяти при `6 238 727 B` в ledger. Разница `6 306 B`: worker, его очереди и размещение объекта (`6 064 B`); provenance проекта (`82 B`); блоки владения shared pointer (`120 B`); delay line с нулевой задержкой (`40 B`). Это разница после вычета уже учтённых пулов, ресурсов, cache path, хранилищ и блоков disk reservation.
- **R1, переход владения.** Снимок заимствует исходный PCM; его переменные списки, provenance и владельцы выделяются через существующий aggregate allocator. Рабочая область держится от admission до остановки конкретного worker-запроса; очереди и их блоки также заряжаются по фактическому запросу. После остановки запрос и callback освобождаются, idle worker с очередями уничтожается. Пулы и обёртки Live живут до снятия ссылки callback и reclamation. Блок, через который completion передаёт владение в bundle, заряжается до перемещения ресурса. Delay lines заряжаются при подготовке до запуска callback и освобождаются при detach; нулевая задержка буфера не требует. Export держит только backing и диск через aliasing pins; при ошибке удаления каталога счёт за диск и путь остаётся у cleanup до успешного повтора. Лимиты: **128/64/32/224 MiB** worker/PCM/timeline/aggregate и **1 GiB** disk. `m5_preparation_memory_witness --short` требует точного равенства после остановки worker, покрытия во время его работы и нулевого остатка после последнего владельца. Накладные расходы аллокатора вне запрошенного размера не измерены; служебные поля инструмента учитываются отдельно.
- **O1.** Open, Undo и Redo декодируют и проверяют WAV до admission. Native проверяет идентичность проекта и сессии, epoch, source/settings revisions, M4/M5 и геометрию всей подготовленной передачи, прежде чем остановить транспорт и заменить дорожки. Отказ не вызывает очистки/восстановления старых дорожек. После принятия Kotlin завершает публикацию и переход истории; последующая ошибка подготовки остаётся Policy C. Host Kotlin и native C++ покрывают разные стороны границы.
- **C1.** Идентичность подготовки меняется вместе с входными данными и требуемыми потоками. Ревизия runtime-конфигурации растёт и для Glue Mix, который применяется после готового PCM. `AuthoredGlueMixChangesLiveAndExport` проверяет один worker capture, тот же PCM и generation, новый config identity и повторное чтение старого export pin с прежним звуком. `AuthoredConfigurationRejectsWithoutLosingReadyOrExport` отключает stream KeysWet как несовместимый контроль и проверяет новый запрос с отказом подготовки и сохранением прежнего pin.
- **D1.** ADR-M5-13: native ack существует в процессе; после rename + успешного fsync каталога действует roll-forward. При исключении после rename, но до подтверждения fsync, редактор блокируется, intent сохраняется. Recovery синхронизирует наблюдаемый tombstone и идемпотентно восстанавливает манифест либо отбрасывает intent, если tombstone не виден. `ProjectStore` резервирует установку на коротком мониторе, выполняет sync вне его и отбрасывает устаревшие ревизии. Проверка файла пресета больше не удерживает монитор библиотеки во время file/directory fsync. Coroutine mutex сохраняет владение протоколом между исходящей и входящей Activity, ожидающие операции на нём приостанавливаются. Проверка retirement повторяется на границе перед rename.

## Матрица A–R

Сокращения относятся к точным методам в `app/src/test/java/com/daw/ui/studio/ProjectStoreRevisionTest.kt`:

- **Library** — `missingUnreadableAndMalformedLibraryEntriesPreserveEmbeddedStyleAcrossRestartAndSave`.
- **Phases** — `presetDeletionReconstructsFromBothSidesOfCommitAndRetriesEachDurablePhase`.
- **Reject** — `presetDeletionRejectionAndPrecommitFailureKeepDurableStateAndDistinguishNativeRestoration`.
- **Editor** — `appliedPresetDeletionOrdersAutosaveAndEditorReadsAcrossCommitAndRecoveryGate`.
- **Isolation** — `presetDeletionOrdersPlayExportOpenAndCompetingDeletionDuringRetirement`.

| ID | Тест и инъекция | Состояние и исход | Граница |
|---|---|---|---|
| A | Library: отсутствует JSON/каталог | Tombstone нет; при чтении и пересохранении сохраняется embedded стиль | Хост, native не вызывается |
| B | Library: путь библиотеки недоступен как каталог | Как A | Хостовая ошибка пути, не Android permissions |
| C | Library: испорченный JSON | Как A; ошибка разбора не превращается в удаление | Хостовый parser |
| D | Library: явный `.deleted` | Пересохранённый проект теряет ссылку и M5-запрос пресета | Проверка чтения, без native ack |
| E | Reject: ID заводского пресета | Отказ до intent/native apply, исходный манифест и пресет остаются | Тестовый native |
| F | Phases: `BeforeIntent`, `IntentWritten` | До ack native и проект прежние; существующий intent удаляется при recovery | `Error` и новые экземпляры, без выключения питания |
| G | Reject: отказ preview или native apply | Native и манифест прежние, tombstone не существует; preview не пишет intent | Тестовый native |
| H | Phases: `BeforeCommit` | Native уже принял очищение, но манифест и библиотека прежние; fresh recovery отбрасывает intent | Принятие native после смерти процесса не восстанавливается из intent |
| I | Reject: JSON перемещён перед rename; `restore-failed` | Отказ rename восстанавливает native при успехе rollback; при сбое rollback остаётся intent и нужен recovery; манифест прежний | Ошибка хостового rename; native restore смоделирован |
| J | Phases и Editor: `Renamed` | Хост уже видит tombstone, манифест прежний. При исключении установка и история не публикуются, редактор закрыт; fresh recovery завершает | Инъекция между rename/fsync, не имитация потери питания |
| K | Phases: `Committed` | После library fsync tombstone виден, манифест ещё прежний; recovery ставит новый | Хостовый fsync |
| L | Phases и Editor: `Project`/`ManifestRenamed`, повтор `Project` при recovery | До rename манифест прежний, после rename виден новый; intent остаётся, последующие recovery доводят оба случая до одного результата | Хостовая инъекция на границах I/O |
| M | Phases: `History`, `Finalize` | Манифест очищен, история очищается до удаления intent; повторы recovery не меняют результат | История живой сессии, история между процессами не хранится |
| N | Editor и `manifestSyncDoesNotHoldTheSaveRevisionMonitor`: autosave ожидает транзакцию, либо попадает в окно после rename манифеста | Устаревший autosave отклонён; reserve не ждёт fsync, competing rename/delete манифеста не допускаются | Barrier вместо медленного физического `fsync` |
| O | `failedProjectOpenPreservesCurrentState`, `supersededOpenLeavesNativeUntouchedBeforeLatestCommit`, `lateUndoOrRedoRejectionLeavesNativeAndPersistenceUntouched`; C++ `AuthoredConfigurationRejectsWithoutLosingReadyOrExport` | Поздние отказ/отмена/смена запроса сохраняют старую публикацию, историю и сохранение; C++ stale/invalid сохраняют Ready identity/generation и pin | Host-стыки проверяются раздельно; сквозной Android JNI не запускался |
| P | Isolation: barrier `BeforeCommit`, Play/Export/Open/второе Delete и recovery новой Activity ожидают; retirement в том же окне | При успехе видна очищенная публикация, старый pin сохраняется, второе Delete сериализовано. При retirement редактор и capture закрыты; без tombstone fresh recovery видит прежний проект | Токен жизненного цикла и native ack моделируются на хосте |
| Q | Phases: новые экземпляры после фаз; Isolation: fresh recovery после retirement, затем проверка манифеста | Fresh Open получает проект согласно видимому tombstone; прежнего process-only Ready нет | Фактические Android process death, power loss и сквозная D8→JNI — T9 |
| R | `m5_preparation_memory_witness`: перекрытие refresh/retirement, deferred cancel, export-only, сбой и повтор cleanup, граничная admission | Ledger покрывает удержание и освобождается с последним владельцем; старый Export не держит Live | Короткий хостовый witness; длительные прогоны нужны в Extended CI |

В рабочем UI Play и Export capture используют тот же `clipCommitMutex`, что Open, применённый стиль, rename и Delete. Export после capture читает удерживаемый снимок. Панель пресетов сериализует create/import с остальными действиями через `busy`; при смене Activity входящая сессия ждёт восстановления до показа редактора. Phases и Isolation проверяют протокол и точки инъекции на хосте; UI-блокировка панели проверена по месту вызова.

## Локальные результаты

- Strict Release `-Wall -Wextra -Wpedantic -Werror`: **788/788**. Численные native fixtures: **8/8**. В первой серии тестовый `weak_ptr` удерживал 72 B control block после освобождения Export; fixture теперь явно проверяет `expired()` и сбрасывает наблюдателя перед проверкой нулевого остатка.
- Gradle `:app:testDebugUnitTest`, offline, JDK 21, один worker: **246/246**, 28 suites, без пропусков. Строгая Linux JNI syntax check прошла.
- Целевые ASan/UBSan и TSan: **134/134** в каждом прогоне. Инструментированы затронутые native runtime-файлы; TSan также инструментировал тестовые единицы после предупреждения в первом прогоне со смешанным инструментированием теста записи. Остальная часть `core-dsp` взята из строгой Release-сборки; полное покрытие санитайзерами требуется в CI.
- Короткий production witness: `SHORT_PASS`. Active requested/reserved **6 238 998 / 6 238 998 B**, peak requested/reserved **12 494 931 / 16 679 262 B**; Export-only **1 790 B** requested/reserved и **274 128 B** disk; disk peak **548 256 B**. Финальные удержание, резервы и диск **0 B**. RSS witness **33 992 KiB**. Накладные расходы аллокатора вне размера запроса и RSS приложения: **UNKNOWN**.
- Glue Mix 0% → 62,5%: один prepared generation; peak A/B `0.17891037464141846` в Live и Export, Live RMS A/B `0.050940454566156597`, max abs Live↔Export `0` в обоих режимах. Старый pin воспроизводит прежнюю конфигурацию.

## CI и независимая приёмка

Preflight GitHub недоступен: SSH — `Permission denied (publickey)`; HTTPS — `could not read Username`. Удалённого прогона и артефактов на SHA кандидата нет. Команда для публикации после восстановления доступа:

```sh
GIT_SSH_COMMAND='ssh -o BatchMode=yes' git push origin HEAD:refs/heads/feat/m5-t8-atomic-combined
```

Сообщение `[full-ci]` запрашивает `core-dsp Linux CI` и `DSP Extended Verification` (`full`). Независимой проверке нужны совпадающие `head_sha` и SHA/tree из `t8.1a-revision.txt`, содержимое APK, Kotlin XML, strict Release, ASan/UBSan, TSan, preparation memory и 5/30-минутных storage-отчётов, включая `t8.1a-numerical.xml`. Запрос рецензенту: подтвердить матрицу, проверить отказ на границе Open/Undo/Redo, повторное использование PCM и длительные ресурсные измерения, дать GO/NO-GO с указанием точных артефактов. Статус интеграционной приёмки остаётся открытым.

## M5-T8.1A-CI-FIX-01 — evidence contract

Исправлены две подтверждённые ошибки обработки evidence из независимой приёмки T8.1a. Production audio behavior, политика владения ресурсами, лимиты и численные допуски не менялись.

- **CI-D1 (memory witness schema).** `M5MemoryReservation::Ledger::Usage` теперь отдельно учитывает aggregate-only metadata reservation: live metadata bundle и charges `M5MetadataAllocator` (`metadata`). Witness печатает `metadata_reserved_bytes`; `witness_metrics.py` schema 2 требует точный баланс `aggregate = worker + pcm + timeline + metadata` и сохраняет проверки лимитов категорий и aggregate. Evidence schema 1 остаётся читаемой по прежнему трёхкомпонентному контракту. Authentic hosted measurements: `4 194 304 + 8 403 424 + 4 067 680 + 14 084 = 16 679 492 B`; aggregate reservation `16 679 492 B` совпадает.
- **CI-D2 (duplicate numerical aggregation).** `generate_report.py` принимает явные роли `--primary-junit` и `--numerical-junit`. Только designated primary JUnit сопоставляется с CTest manifest; numerical executions отчитываются отдельно, их failures входят в обязательный gate. Duplicate/ambiguous primary evidence отклоняется. Replay структуры Extended CI attempt 1: primary expected/executed/not_run `788/788/0`, auxiliary numerical executed `8`.
- **Регрессии.** `scripts/qa/test_witness_metrics.py` покрывает nonzero/zero metadata, несогласованный aggregate, missing component по версии схемы, отрицательные значения, лимиты категорий/aggregate и ownership/release проверки. `scripts/qa/test_generate_report.py` покрывает primary+auxiliary counts, missing/failed primary, failed/missing numerical, ambiguous primary и прежние профили. Оба набора запускаются в `storage-witness-fast` regression job.
- **Exact-SHA CI.** Evidence SHA `1d148e97d179dd68f82a8adace4faf208380177f`, tree `303aac4ba81a78c7d39eea9895f64567a5b3cab5` (минимальная коррекция после `6c30d9f`: resident-токен освобождает весь aggregate, metadata-счётчик остаётся только бухгалтерским). Mandatory: [core-dsp Linux CI 50628779936](https://github.com/obuhow/MyAndroidDAW/actions/runs/50628779936), attempt 2, **success** (5/5). Extended: [DSP Extended Verification 50628780046](https://github.com/obuhow/MyAndroidDAW/actions/runs/50628780046), **success**: Strict Release + manifest, ASan + UBSan, TSan, Storage Witness (5 и 30 минут, preparation memory), Aggregate report. Артефакты Extended: `verification-report` `sha256:6a4ef9ca…`, `witness-metrics` `sha256:66fde019…`, `release-manifest`, `asan-logs`, `tsan-logs`.
- **Статус.** CI-D1 и CI-D2 закрыты на exact SHA. Независимая приёмка не заявляется; запрошено её возобновление.
