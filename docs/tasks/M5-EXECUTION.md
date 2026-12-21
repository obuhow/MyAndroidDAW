# M5 — журнал выполнения и приёмки

Снимок на 2026-12-21. Ветка `feat/m5-adaptive-acoustics` продвинута fast-forward с `0f658a858e58537a32932a4af9256429acae314c` до принятого `d3a75d80eeedfe2ead5d53d2c6358f7ebca7d234`.

| Пакет | Статус | Следующая граница |
|---|---|---|
| A — фундамент T8.1a | Независимый **GO**, fast-forward выполнен. Mandatory **5/5**, Full Extended **6/6**, [интеграционный CI 50794812974](https://github.com/obuhow/MyAndroidDAW/actions/runs/50794812974) **5/5** на принятом SHA. | Принято. |
| B — T8.1b/c | Первый чекпоинт T8.1b — Ghost Harmony. [Повтор CI 50808339084](https://github.com/obuhow/MyAndroidDAW/actions/runs/50808339084) запущен на том же SHA после отмены сборки ASan/UBSan. | Проверить чекпоинт на точном SHA; затем закончить MicroTuner и production routing Keys Bass/Riff, Breath и Glue. Исходный 400 мс witness и полный M4 fallback остаются обязательными. |
| C — T8.1d/e | Реализация впереди; P08 остаётся открытым. | Калибровка выбранного вокального клипа, проектные Manual/Auto/Section и профильные полосы; затем атомарный ролевой перенос EQ/Sends и совмещённые behavioral witnesses. |
| D — T9, Android RC | Программная квалификация ожидает объединённого кандидата. | Проверить Android persistence/UI → JNI → Live/Export, совместимость с M4, восстановление проекта, SAF, APK и его ABI на exact RC SHA. |
| T9 — физические проверки | HIL на Xiaomi Pad 7 и Scarlett Solo 3rd Gen и прослушивание ожидают доступа к устройствам и владельца. | Отдельно зафиксировать результаты USB/аудио, нагрузки и прослушивания перед продуктовой приёмкой. |

Нормативная опора: [Decision Record](M5-T8.1A/M5-T8.1-DECISION-RECORD.md), [поправка к контракту](../specs/M5-AUTHORED-CONFIGURATION-AMENDMENT.md) и [матрица authored response](M5-T8.1A/M5-T8.1-DESIGN.md#authored-response-witnesses). Для C сохранять статистику Auto в проекте, переносить полосы для Manual, отклонять неоднозначное сопоставление EQ/send до мутации, различать отсутствующую и явно пустую группу полос. Это рабочие границы реализации до решения открытых вопросов из Decision Record.

## A — exact-SHA evidence

- Принятый коммит `d3a75d80eeedfe2ead5d53d2c6358f7ebca7d234`, tree `877805f61f4be5331fd173bf221756703c5b12e4`. [Чеклист дельты](../reports/M5-T8.1A-FINAL-R1.md) и [архив предыдущей приёмки](../reports/M5-T8.1A-FINAL-ACCEPTANCE.md).
- [Mandatory 50784604804](https://github.com/obuhow/MyAndroidDAW/actions/runs/50784604804), attempt 1: **5/5**. Объявлены ASan+UBSan `17431910848`, десятикратный stopped-boundary `17430464369`, Kotlin JUnit `17431220577`, Android APK `17431700033`.
- [Full Extended 50784604819](https://github.com/obuhow/MyAndroidDAW/actions/runs/50784604819), attempt 1: **6/6**; launcher `34874d555b4836927fac1ce86ace0a9660d92ccb`, receipt `full/both`. Успешны оба длительных прогона и preparation memory в [Storage Witness](https://github.com/obuhow/MyAndroidDAW/actions/runs/50784604819/job/156719506993), а также Aggregate report. Объявлены Release `17430582405`, ASan+UBSan `17432161052`, TSan `17430239506`, `witness-metrics` `17432788500` и `verification-report` `17432878304`.
- Владелец передал оба архива workflow-логов и девять оригинальных ZIP. Их SHA-256, размеры и происхождение сверены с GitHub API и журналами публикации, ZIP CRC проверены. Журналы подтверждают четыре скачивания артефактов в Aggregate. Проверенные копии сохранены в `~/projects/ci-evidence/m5-foundation/<run_id>/<artifact_id>.zip`; соответствие исходным файлам — в `final-artifact-registry.json`, разбор workflow-логов — в `final-workflow-logs-audit.json` рядом.
- По workflow-логам Release, ASan+UBSan и TSan в обоих запусках выполнили одинаковые **797/797** identities, включая P16-A. В Extended отдельно прошли **17/17** обязательных численных identities. Mandatory: **10/10** stopped-boundary, QA-05 PASS. Kotlin JUnit из оригинала: **250/250** в 28 suites без ошибок и пропусков. В оригинальном APK: `d3a75d8` в DEX и `libdaw_engine.so` с ELF64 ABI `arm64-v8a` и `x86_64`.
- Preparation: **16** пар фаз, watchdog exit `0`, остатки `0 Б`, пик production owned/reserved **12 561 718 / 16 680 566 Б**, пик disk **548 256 Б**. Storage: **14 400 000** кадров и **244 349 888 Б** пика за 5 минут; **86 400 000** кадров и **1 466 099 888 Б** за 30 минут. Строгий parser подтвердил замеры по workflow-логам. Оригинальный Aggregate `17432878304`: **PASS**, `missing_evidence=[]`; это автоматический гейт.

### P16-A — повторный trace на дереве кандидата

Три единицы трансляции (`M5CacheRootRollbackTest.cpp`, `M5CacheStore.cpp`, `M5RenderCoordinator.cpp`) и их заголовки взяты через `git archive` exact SHA. Целевая сборка: GCC 11.4, `-std=c++20 -g -O0 -Wall -Wextra -Wpedantic -Werror`, с локальным GoogleTest. GDB 12.1 останавливается на отказе `chargeMetadata` и читает поля ledger, stack и Linux `/proc/<pid>/fd/<fd>`.

| Точка | Наблюдение |
|---|---|
| До второй попытки | `disk=200`, metadata `277 Б`, первый root удерживается. |
| Отказ роста vector `CacheRoot` | `508 + 128 > 635 Б`; `reconcile → push_back → _M_realloc_insert → allocate → chargeMetadata`. Ledger `457 Б`, включая `257 Б` второго root; FD `4` открыт и указывает на `second-cache`. |
| Откат и заблокированный cleanup | Оба раза `disk=200`, metadata `277 Б`. Тест подтверждает, что первый lease удерживается, а второй освобождён. |
| Retry и освобождение | Cleanup повторён успешно; отдельная регистрация второго root обнаруживает `257 Б`. Финальные `disk=0`, metadata `0`; GoogleTest **1/1 PASS**. |

Пакет локального свидетельства: `~/projects/ci-evidence/m5-foundation/p16-a-d3a75d8/` (`provenance.txt`, `p16-trace.gdb`, `p16-gdb.log`, `p16-focused.xml`, бинарник и `SHA256SUMS`). SHA-256 raw trace: `bfd7c191dadc55f11e57d3bbc2a1d8ecaf5e9552b246c6f8c0a5d12183c6cad0`. Это целевая диагностика на exact source tree; итоговые Release и sanitizer logs проверяются отдельно.

### Независимая приёмка и продвижение

Независимый вердикт от 2026-12-21: **GO** на указанную пару SHA/tree. Закрыты все гейты [финального чеклиста](../reports/M5-T8.1A-FINAL-R1.md): P16-A с промежуточным `457 → 200 Б`, исторический P16-B RED/GREEN, QA-05 и контроль QA-06. Все 17 identities сверены в manifest и обоих JUnit; хеши трёх raw witness logs совпали с metrics JSON и агрегатом. Строгий повтор агрегации дал **PASS**. P08 остаётся задачей T8.1e.

После записи GO в `bf5053e` выполнен fast-forward до принятого SHA без launcher. Удалённый ref сверён; [интеграционный CI 50794812974](https://github.com/obuhow/MyAndroidDAW/actions/runs/50794812974) завершился **5/5** на том же SHA. Для следующих пакетов повторять exact-SHA проверку и независимую приёмку. Main и публикация релиза требуют явного решения владельца.

## B — T8.1b, чекпоинт Ghost Harmony

- Ветка [`feat/m5-t81b-ghost`](https://github.com/obuhow/MyAndroidDAW/tree/feat/m5-t81b-ghost), SHA `9219ae1281bbeebab8f06d71e1f7605bb4c129d8`, tree `e19ef0f2c8c9e28167c37e7f96837aa080a99a58`. [Mandatory CI 50805127055](https://github.com/obuhow/MyAndroidDAW/actions/runs/50805127055): форматирование, Release, TSan и Android APK прошли; [сборка ASan/UBSan](https://github.com/obuhow/MyAndroidDAW/actions/runs/50805127055/job/156788815512) отменена до тестов. [Повтор 50808339084](https://github.com/obuhow/MyAndroidDAW/actions/runs/50808339084) запущен через `feat/m5-t81b-ghost-ci-retry` на исходном SHA, без изменений исходников.
- Атомарный путь пресет/UI → Kotlin → JNI → native → Live/pinned Export передаёт enable, level, cutoff, sustain, JI, `allowSixths` и ограничение интервалов. При JI используется приобретённый фильтрованный центр T2, связанный с конкретной нотой и ревизией анализа вокала. Настройки Ghost не пересоздают совместимую подготовку PCM.
- Локально: **54/54** целевых native/DSP, включая измеримое изменение Live и pinned Export с проверкой прежнего pin; **3/3** RT-проверки. JNI прошёл `-fsyntax-only -Werror` для `arm64-v8a` и `x86_64`. Полный Android билд и санитайзеры выполняются в CI.
- Чекпоинт не закрывает весь T8.1b. Остаются production MicroTuner, отдельное согласование factory-таблиц и независимый вердикт перед продвижением интеграционной ветки.
