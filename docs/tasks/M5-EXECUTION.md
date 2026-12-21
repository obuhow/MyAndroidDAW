# M5 — журнал выполнения и приёмки

Снимок на 2026-12-21. Ветка `feat/m5-adaptive-acoustics` продвинута fast-forward с `0f658a858e58537a32932a4af9256429acae314c` до принятого `d3a75d80eeedfe2ead5d53d2c6358f7ebca7d234`.

| Пакет | Статус | Следующая граница |
|---|---|---|
| A — фундамент T8.1a | Независимый **GO**, fast-forward выполнен. Mandatory **5/5**, Full Extended **6/6**, [интеграционный CI 50794812974](https://github.com/obuhow/MyAndroidDAW/actions/runs/50794812974) **5/5** на принятом SHA. | Принято. |
| B — T8.1b/c | Ghost Harmony: [CI 50808339084](https://github.com/obuhow/MyAndroidDAW/actions/runs/50808339084) **5/5**. MicroTuner: [CI 50815325849](https://github.com/obuhow/MyAndroidDAW/actions/runs/50815325849) **5/5**. Авторский хвост Keys: [CI 50821574635](https://github.com/obuhow/MyAndroidDAW/actions/runs/50821574635) **5/5**. Breath group: [CI 50838309342](https://github.com/obuhow/MyAndroidDAW/actions/runs/50838309342) выполняется на точном SHA. Независимая приёмка открыта. | Сверить CI Breath group на точном SHA. Остаются production routing Keys Bass/Riff и независимые вердикты. |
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

- Ветка [`feat/m5-t81b-ghost`](https://github.com/obuhow/MyAndroidDAW/tree/feat/m5-t81b-ghost), SHA `9219ae1281bbeebab8f06d71e1f7605bb4c129d8`, tree `e19ef0f2c8c9e28167c37e7f96837aa080a99a58`. В [первом прогоне 50805127055](https://github.com/obuhow/MyAndroidDAW/actions/runs/50805127055) сборка ASan/UBSan была отменена до тестов. [Повтор 50808339084](https://github.com/obuhow/MyAndroidDAW/actions/runs/50808339084) завершился **5/5** на исходном SHA: Release, ASan/UBSan, TSan, Android APK с Kotlin unit tests и clang-format.
- Атомарный путь пресет/UI → Kotlin → JNI → native → Live/pinned Export передаёт enable, level, cutoff, sustain, JI, `allowSixths` и ограничение интервалов. При JI используется приобретённый фильтрованный центр T2, связанный с конкретной нотой и ревизией анализа вокала. Настройки Ghost не пересоздают совместимую подготовку PCM.
- Локально: **54/54** целевых native/DSP, включая измеримое изменение Live и pinned Export с проверкой прежнего pin; **3/3** RT-проверки. JNI прошёл `-fsyntax-only -Werror` для `arm64-v8a` и `x86_64`. Полный Android билд и санитайзеры выполняются в CI.
- Независимый вердикт по Ghost остаётся открытым. Factory-таблицы требуют отдельного согласования.

## B — T8.1b, чекпоинт production MicroTuner

- Ветка [`feat/m5-t81b-microtuner`](https://github.com/obuhow/MyAndroidDAW/tree/feat/m5-t81b-microtuner), SHA `c47936fafc746e790c1043a40c36774b6388d440`, tree `56d8a34e67405f8f95d09d388dec9f4e2133fa05`, поверх Ghost `9219ae1`. Mandatory [CI 50815325849](https://github.com/obuhow/MyAndroidDAW/actions/runs/50815325849) **5/5** на точном SHA: clang-format, Release, ASan/UBSan, TSan и Android debug APK. Extended и независимый вердикт остаются открытыми.
- Авторские параметры доходят через Kotlin/JNI до неизменяемого снимка фоновой подготовки баса. Live и pinned Export читают один подготовленный PCM; смена эффективной настройки заменяет Bass backing и сохраняет совместимые modulation/harmonic/Keys-wet backings. Прежний export pin воспроизводит прежний результат. Нулевой Follow даёт побитовый bypass; эффективный NoteEvent JI отклоняется. Эффективный slew=0 отклоняется с сохранением авторских данных: ни freeze, ни unlimited не определены контрактом.
- DSP использует текущую опору `ValidBass`, затем явную `ValidKey` из harmonic timeline, иначе ET. В Android-проекте нет источника явной тональности; fallback `ValidKey` проверен на DSP-входе. Fusion в контроллере ретаргетится линейно за 100 мс; постоянное авторское значение инициализируется при старте подготовки.
- Локально: **36/36** целевых DSP, **12/12** production parity, **3/3** RT, **23/23** JVM-тестов без Android runtime. Проверка, требующая Android `Looper`, оставлена Android Gradle CI. JNI `-fsyntax-only -Werror` прошёл для `arm64-v8a` и `x86_64`.
- Portamento по `docs/TEST_STRATEGY.md`: 200¢ за 120 мс и 2 с на новой ноте, с одним и тем же интонационным отклонением +17¢ на обеих устойчивых нотах. Изменение команды на слайде **0,00048¢**, ошибка через 400 мс **−0,605¢**, пик перепада соседних семплов **1,0004×** перепада устойчивого тона. Пределы исходного witness сохранены; исключение из slew не вводилось.
- Интеграция `feat/m5-adaptive-acoustics` остаётся на принятом `d3a75d8`. До продвижения нужны exact-SHA результаты и независимый GO. Android RC, USB HIL и слуховая приёмка учитываются отдельно.

## B — T8.1c, чекпоинт авторского хвоста Keys

- Ветка [`feat/m5-t81c-keys-tail`](https://github.com/obuhow/MyAndroidDAW/tree/feat/m5-t81c-keys-tail), SHA `54ef3e85c1fd9e41f5055a5b8b8791b9e0510c55`, tree `decd0bd976a96eb1491ef88698c95fda992d0185`, поверх MicroTuner `c47936f`. [Mandatory CI 50821574635](https://github.com/obuhow/MyAndroidDAW/actions/runs/50821574635) поставлен в очередь на этом SHA.
- Follow, предел сдвига, удержание и уровень возврата из UI/пресета передаются через wire v5 в снимок фонового рендера. Версии алгоритма и формата кеша сохранены. Изменение уровня с −6 до −24 дБ дало ожидаемое ослабление в wet PCM; Bass и обе линии анализа переиспользованы, Live совпал с Export, прежний export pin побитово воспроизвёл исходный результат. Повтор идентичного запроса — no-op, невалидный hold отклонён, изменение на активном транспорте возвращает Busy.
- Локально: **95/95** native M5 (в том числе **13/13** production parity), **16/16** Keys Routing/Tail DSP, **6/6** RT, **24/24** JVM с Compose Desktop. JNI `-fsyntax-only -Werror` для `arm64-v8a` и `x86_64` прошёл. Независимая приёмка и ветка интеграции остаются на прежней границе.

## B — T8.1c, чекпоинт authored Breath group

- Ветка [`feat/m5-t81c-keys-tail`](https://github.com/obuhow/MyAndroidDAW/tree/feat/m5-t81c-keys-tail), SHA `f5089108c5266abcce0f26a67bf1cb88a2a8fc00`, tree `e55c1231dd722ad5f99afd2f754d526a46b00de1`, поверх Keys tail `54ef3e8`. [Mandatory CI 50838309342](https://github.com/obuhow/MyAndroidDAW/actions/runs/50838309342) выполняется на этом SHA.
- Авторские `enabled`, `maxDuckDb`, `bellowsPolarity`, `tremoloDepth`, `tremoloDivision`, `stereoPhaseDeg` и `microDetuneMs` проходят через wire v6: Kotlin → JNI → native stopped configuration → Live/pinned Export. Частоты, attack/release и filter bounds остаются DSP defaults, поскольку для них нет отдельного authored UI-контракта. Никаких новых PCM streams, cache identity или factory recipes не добавлено.
- Изменения группы меняют только stopped graph/configuration identity: подготовленные Bass, modulation, harmonic и Keys-wet backings переиспользуются. Новый production witness подтвердил изменение результата, Live/Export parity, прежний export pin и отсутствие смены PCM generation. Невалидный `maxDuckDb` отклоняется до мутации.
- Локально: полный native `799/799`, authored Breath production parity **1/1**, Keys tail RT **3/3**, Android `assembleDebug`, targeted JVM M5 tests **2 suites**, JNI `-fsyntax-only -Werror` для `arm64-v8a` и `x86_64`, clang-format и `git diff --check` прошли. Независимая приёмка, exact-SHA CI и интеграционная ветка остаются открытыми.
