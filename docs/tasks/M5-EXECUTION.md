# M5 — журнал выполнения и приёмки

Снимок на 2026-12-22. Принятая вершина `feat/m5-adaptive-acoustics` после T8.1c — `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6` (по инструкции владельца, remote сверён). [Интеграционный CI 50920213287](https://github.com/obuhow/MyAndroidDAW/actions/runs/50920213287) завершился `success` на этом SHA.

| Пакет | Статус | Следующая граница |
|---|---|---|
| A — фундамент T8.1a | Независимый **GO**, fast-forward выполнен. Mandatory **5/5**, Full Extended **6/6**, [интеграционный CI 50794812974](https://github.com/obuhow/MyAndroidDAW/actions/runs/50794812974) **5/5** на принятом SHA. | Принято. |
| B — T8.1b/c | Работа интегрирована до `3fe6388`; приёмка T8.1c Keys Routing подтверждена владельцем. Ниже сохранены исторические записи по отдельным кандидатам. | Принятая база для C. |
| C — T8.1d/e | **PARTIAL / NOT ACCEPTED**. `d9068f529f00840a5d6f84beaa40a11cd8f59145`: AudioEngine передаёт авторскую политику в worker. Mandatory [51109267848](https://github.com/obuhow/MyAndroidDAW/actions/runs/51109267848) прошёл 5/5 на точном SHA. Последующий working-tree stopped-seek witness ещё не checkpointed. P08 и все T8.1d acceptance IDs открыты. | Завершить focused CTest, затем проверить Exact-SHA Mandatory нового checkpoint. Дальше связать шкалу с Live и pinned Export. |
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

## C — T8.1d, измерение регистра выбранного клипа

- Ветка `feat/m5-t81d-voice-register`, SHA `c43de02def7327747ce7ad48f6c4a783f51cfa2f`, дерево `626cab1f7925cc701d9c51fd49d0f07b81c36419`. [Handoff в ветке T8.1d](https://github.com/obuhow/MyAndroidDAW/blob/c43de02def7327747ce7ad48f6c4a783f51cfa2f/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).
- Решение по Spec 017 §3 и DESIGN §2E: анализировать текущий trim выбранного Vocal-клипа до фейдера, stereo → mono. Статистика выводится из PCM и получает `sourceRevision` фактически анализируемого проекта. Измерение отделено от полос и применения настройки: проверка исходного контекста не заменяет проверку при публикации.
- Владение: общий бюджет подготовки включает scratch и удержание исходного PCM. Анализ идёт вне control mutex; смена проекта/ресурсов отсекает результат на повторной проверке контекста. Тест удаления во время анализа подтвердил удержание PCM и возврат worker/PCM/aggregate ledger к исходным значениям. Это целевой тест жизненного цикла, не production resource witness.
- Проверено на хосте: разные trims одного PCM дают ожидаемые центры 220/440 Гц, тишина и недоступные клипы отклоняются, предыдущая ревизия не принимается, состояние не меняется. Строгий Release и **57/57** целевых CTest. Локальные логи: `/tmp/opencode/m5-t81d-calibration-{red-build,green-build,focused}.log`. CI-артефакты на этом SHA ещё не проверены.
- Открыто: Studio/JNI, project-only калибровка и доступность Auto, подготовленные решения для Live/Export и stopped seek, VoiceAnalyzer и владение профильными EQ, Mirror/Compose, authored audio witnesses; Package C: пресеты/миграция/import/export, role-scoped EQ/Sends и P08, requested/effective UI. Mandatory и Full Extended на кандидате пакета, независимый GO, пакет D и Android RC остаются впереди.
- Нерешённые продуктовые вопросы остаются в [Decision Record](M5-T8.1A/M5-T8.1-DECISION-RECORD.md) и в handoff T8.1d. Перенос статистики в пресет не нужен для следующего проектного шага. **OWNER ACTION REQUIRED: NONE** для продолжения этого чекпоинта.

### Task Metrics Report — чекпоинт T8.1d

#### Идентификация

- Project: MyAndroidDAW.
- Milestone: M5 — Adaptive Acoustics.
- Task ID: M5-T8.1d, native selected-clip measurement.
- Complexity: M (чекпоинт; исходная делегация XL).
- Model: GPT-6.2 Sol.
- Provider: OpenAI.
- Base SHA: `d6f44aa89ecd364967e0df88ac4dbb15944a2f91`.
- Final SHA: `c43de02def7327747ce7ad48f6c4a783f51cfa2f`.

#### Время

- Task created: UNKNOWN.
- Execution started: UNKNOWN; первое контрольное измерение 2026-12-22 15:00:50 +07:00.
- Execution finished: UNKNOWN; коммит исходников 2026-12-22 15:09:11 +07:00.
- Acceptance finished: UNKNOWN; приёмка открыта.
- Estimated duration: UNKNOWN.
- Actual elapsed time: UNKNOWN.
- CI waiting time: UNKNOWN; сессия не ожидала завершения CI.
- Blocked time: UNKNOWN.
- Rework time: UNKNOWN.
- Human intervention time: UNKNOWN.

#### Ресурсы

- Input tokens: UNKNOWN.
- Output tokens: UNKNOWN.
- Cached tokens: UNKNOWN.
- Compactions: UNKNOWN.
- Model switches: UNKNOWN.
- Provider errors: UNKNOWN.
- Actual cost: UNKNOWN.
- Ошибки инфраструктуры и инструментов: один неверный путь чтения исходника, исправлен; GitHub CLI не авторизован, статус CI получен через публичный API.

#### Качество

- Acceptance attempts: 0 для этого чекпоинта.
- First pass acceptance: UNKNOWN.
- Defects found: отсутствовал native путь измерения по выбранному клипу; это пробел реализации, а не результат независимого аудита.
- Defects fixed: добавлен и проверен выбранный вход PCM с валидацией и ресурсным резервом.
- Tests before: регрессия RED, 1 из 1 упала ожидаемо.
- Tests after: strict Release PASS; 57/57 целевых CTest (1,37 с), формат и diff PASS.
- CI status: Mandatory [51007409341](https://github.com/obuhow/MyAndroidDAW/actions/runs/51007409341) завершён, 5/5 задач на точном SHA; local sanitizer/Android и Full Extended не запускались, артефакты не проверены.
- Final status: **PARTIAL**.

#### Анализ

- Что заняло больше всего времени? UNKNOWN; основная инженерная работа — привязка анализа к существующему владению PCM и ревизии проекта.
- Какие действия пришлось повторять? Инкрементальная сборка и focused CTest на этапах RED/GREEN.
- Какие гипотезы не подтвердились? UNKNOWN.
- Что можно улучшить в спецификации или workflow? Закрепить формат проектной калибровки отдельно от переносимого пресета, чтобы один явный контракт проверял связь измерения с источником при сохранении и восстановлении.

## C — T8.1d, измерение регистра через Studio/JNI

- Ветка `feat/m5-t81d-voice-register`, SHA `1bcbe2981eba6e913bd7284ed34db48b9039a954`, tree `2d5c81304b57b0804ff8df396e34aad4e307892e`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/1bcbe2981eba6e913bd7284ed34db48b9039a954/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).
- Измерение Spec 017 §3 вызывает native-анализ выбранного клипа по ожидаемому контексту проекта. В существующем JNI registry указатель на движок удерживается до конца вызова; Studio не блокирует остальные команды на время IO-анализа. Kotlin получает четыре медианы и четыре масштаба в `Double` без преобразования через JSON или float.
- Версия повторно сверяется в Studio; публикация в будущей транзакции должна использовать ту же ожидаемую версию и проверку источника. Реализация не меняет принятый стиль и не включает Auto.
- Далее: Compose, проектное хранение и транзакция, затем prepared events, stopped-seek, применение полос и Live/Export. Никакой T8.1d acceptance ID не закрыт. **OWNER ACTION REQUIRED: NONE.**

### Task Metrics Report — Studio/JNI

#### Идентификация

- Project: MyAndroidDAW.
- Milestone: M5 — Adaptive Acoustics.
- Task ID: M5-T8.1d, измерение регистра через Studio/JNI.
- Complexity: M (чекпоинт; исходная делегация XL).
- Model: GPT-6.2 Sol.
- Provider: OpenAI.
- Base SHA: `c43de02def7327747ce7ad48f6c4a783f51cfa2f`.
- Final SHA: `1bcbe2981eba6e913bd7284ed34db48b9039a954`.

#### Время

- Task created: UNKNOWN.
- Execution started: UNKNOWN.
- Execution finished: UNKNOWN.
- Acceptance finished: UNKNOWN; приёмка открыта.
- Estimated duration: UNKNOWN.
- Actual elapsed time: UNKNOWN.
- CI waiting time: UNKNOWN; завершения CI не ожидали.
- Blocked time: UNKNOWN.
- Rework time: UNKNOWN.
- Human intervention time: UNKNOWN.

#### Ресурсы

- Input tokens: UNKNOWN.
- Output tokens: UNKNOWN.
- Cached tokens: UNKNOWN.
- Compactions: UNKNOWN.
- Model switches: UNKNOWN.
- Provider errors: UNKNOWN.
- Actual cost: UNKNOWN.
- Ошибки инфраструктуры и инструментов: первый syntax-check использовал JRE без `jni.h`; повторён с JDK 21.

#### Качество

- Acceptance attempts: 0 для этого чекпоинта.
- First pass acceptance: UNKNOWN.
- Defects found: отсутствовал интерфейс передачи измерения в Studio; не результат независимого аудита.
- Defects fixed: добавлен интерфейс и проверка валидности и версии результата.
- Tests before: Kotlin-тестов нового пакета данных не было.
- Tests after: 2/2 Kotlin JUnit декодера, 2/2 существующих CTest выбранного клипа; JNI strict C++20 syntax-check, JVM signature check, формат и diff прошли.
- CI status: Mandatory [51020977620](https://github.com/obuhow/MyAndroidDAW/actions/runs/51020977620) в очереди при регистрации; Android и Full Extended локально не запускались.
- Final status: **PARTIAL**.

#### Анализ

- Что заняло больше всего времени? UNKNOWN; ключевой вопрос — владение движком и привязка к версии при анализе вне `engineLock`.
- Какие действия пришлось повторять? JNI syntax-check с корректным JDK и Kotlin compilation после замены `data class` с закрытым конструктором на обычный класс.
- Какие гипотезы не подтвердились? UNKNOWN.
- Что можно улучшить в спецификации или workflow? Добавить runtime-свидетель для цепочки выбора клипа и атомарной публикации, когда появится проектная транзакция.

## C — T8.1d, проектная калибровка из панели Studio

- Ветка `feat/m5-t81d-voice-register`, SHA `0cf5e61a1e981f06db8208a6c6654570e0d47265`, tree `6f5251e99ecf6c683ff2cf94a688feb20d68a798`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/0cf5e61a1e981f06db8208a6c6654570e0d47265/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md#калибровка-в-studio-и-хранение-в-проекте).
- Studio запускает отдельное измерение каждого регистра для выбранного Vocal-клипа. Перед публикацией в проект повторно проверяются выбранный клип, состояние транспорта и точная версия проекта/движка. Результат входит в Undo/Redo и `project.json`, недопустимая или потерявшая связь с исходным диапазоном запись при открытии не используется. Пресет не переносит статистику.
- Неподтверждённое: замена WAV по тому же пути не обнаруживается сравниванием проектного дескриптора. Для Auto ещё требуется проверка фактического PCM и фиксация результата на актуальной ревизии в native transaction. Auto остаётся недоступен; section authoring, prepared decisions/stopped seek, профильные полосы, Mirror и Live/Export, T8.1e/P08 и T9 открыты.
- Historical Mandatory: нативное измерение на `c43de02` — [51007409341](https://github.com/obuhow/MyAndroidDAW/actions/runs/51007409341) **5/5**; Studio/JNI на `1bcbe29` — [51020977620](https://github.com/obuhow/MyAndroidDAW/actions/runs/51020977620) **5/5**. Для текущего кандидата это исторические результаты. Артефакты не инспектировались, Full Extended и независимая приёмка остаются открытыми. **OWNER ACTION REQUIRED: NONE** для следующего шага.

### Task Metrics Report — проектная калибровка

#### Идентификация

- Project: MyAndroidDAW.
- Milestone: M5 — Adaptive Acoustics.
- Task ID: M5-T8.1d, выбор клипа и хранение измерения в проекте.
- Complexity: M (чекпоинт; исходная делегация XL).
- Model: GPT-6.2 Sol.
- Provider: OpenAI.
- Base SHA: `1bcbe2981eba6e913bd7284ed34db48b9039a954`.
- Final SHA: `0cf5e61a1e981f06db8208a6c6654570e0d47265`.

#### Время

- Task created: UNKNOWN.
- Execution started: UNKNOWN.
- Execution finished: UNKNOWN; коммит исходников 2026-12-22 17:12:40 +07:00.
- Acceptance finished: UNKNOWN; приёмка открыта.
- Estimated duration: UNKNOWN.
- Actual elapsed time: UNKNOWN.
- CI waiting time: UNKNOWN; завершения CI в этой сессии не ожидали.
- Blocked time: UNKNOWN.
- Rework time: UNKNOWN.
- Human intervention time: UNKNOWN.

#### Ресурсы

- Input tokens: UNKNOWN.
- Output tokens: UNKNOWN.
- Cached tokens: UNKNOWN.
- Compactions: UNKNOWN.
- Model switches: UNKNOWN.
- Provider errors: UNKNOWN.
- Actual cost: UNKNOWN.
- Ошибки инфраструктуры и инструментов: самостоятельный `kotlinc` отсутствует в PATH; JVM-проверки выполнены через Gradle offline с локальным SDK.

#### Качество

- Acceptance attempts: 0 для этого чекпоинта.
- First pass acceptance: UNKNOWN.
- Defects found: ранее Studio не сохраняла измерение; regression fixture потеряла поле `m5VoiceCalibration` при повторном сохранении.
- Defects fixed: выбранный клип проходит через измерение и повторную проверку контекста в проектный снимок; сохранение/открытие фильтруют недействительный источник и недопустимые данные.
- Tests before: JVM-регрессия **1/1 RED**, поле терялось на round trip.
- Tests after: **67/67** JVM-тестов (ProjectStore, история Studio, decoder), **43/43** целевых CTest из strict Release, формат и diff PASS. Действия Compose на устройстве и новый APK этим не проверены.
- CI status: Mandatory [51031074405](https://github.com/obuhow/MyAndroidDAW/actions/runs/51031074405) в очереди при регистрации кандидата.
- Final status: **PARTIAL**.

#### Анализ

- Что заняло больше всего времени? UNKNOWN; основной вопрос — повторная проверка проекта и выделение проектной калибровки из данных пресета.
- Какие действия пришлось повторять? Targeted JVM suite на этапах RED/GREEN и после законченной проводки панели.
- Какие гипотезы не подтвердились? UNKNOWN.
- Что можно улучшить в спецификации или workflow? Закрепить свидетель идентичности открытого PCM для допуска Auto и отдельный Android runtime-тест цепочки «выбор → измерение → сохранение».

## C — T8.1d, проверка сохранённого измерения по PCM

- Ветка `feat/m5-t81d-voice-register`, SHA `0a5a25554c65acee44dbf266d056b75f4eeccc77`, tree `2eafdd200520bd355f91a12ef17452151fcc9adf`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/0a5a25554c65acee44dbf266d056b75f4eeccc77/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md#проверка-pcm-сохранённого-измерения).
- Отпечаток выбранного interleaved PCM вычисляется вне RT и control mutex, вместе с измерением. При транзакционной перезагрузке Studio проверяет диапазон в тех же immutable prepared payloads, которые передаются в движок; несовпавшая запись не попадает в опубликованный снимок. Запись из старого проекта без отпечатка требует повторного измерения.
- [Mandatory 51031074405](https://github.com/obuhow/MyAndroidDAW/actions/runs/51031074405) для предыдущего `0cf5e61`: **4/5**. В [ASan/UBSan job](https://github.com/obuhow/MyAndroidDAW/actions/runs/51031074405/job/157554971235) Build был `cancelled`, Test — `skipped`; аннотация `The operation was canceled.` Подтверждения sanitizer failure или зелёного результата нет. Публичный API логов вернул HTTP 403; точная первопричина отмены не установлена. Код C++ в том коммите не менялся.
- [Mandatory 51041602137](https://github.com/obuhow/MyAndroidDAW/actions/runs/51041602137) на точном SHA `0a5a25554c65acee44dbf266d056b75f4eeccc77`: публичный GitHub Jobs API подтвердил **5/5** `completed/success` — clang-format, strict Release, ASan+UBSan, TSan и Android debug APK.
- Открыто: Full Extended и проверка артефактов; native admission калибровки на текущей ревизии, включая пути обновления уже открытого PCM; Auto, section authoring, prepared decisions/stopped seek, профильные полосы, Mirror, Live/Export, независимая приёмка, T8.1e/P08 и T9/HIL.

### Task Metrics Report — проверка калибровки по PCM

#### Идентификация

- Project: MyAndroidDAW.
- Milestone: M5 — Adaptive Acoustics.
- Task ID: M5-T8.1d, проверка проектной калибровки по загруженному PCM.
- Complexity: M (чекпоинт; исходная делегация XL).
- Model: GPT-6.2 Sol.
- Provider: OpenAI.
- Base SHA: `0cf5e61a1e981f06db8208a6c6654570e0d47265`.
- Final SHA: `0a5a25554c65acee44dbf266d056b75f4eeccc77`.

#### Время

- Task created: UNKNOWN.
- Execution started: UNKNOWN.
- Execution finished: UNKNOWN; коммит исходников 2026-12-22 18:06:14 +07:00.
- Acceptance finished: UNKNOWN; приёмка открыта.
- Estimated duration: UNKNOWN.
- Actual elapsed time: UNKNOWN.
- CI waiting time: UNKNOWN; завершения нового прогона не ожидали.
- Blocked time: UNKNOWN.
- Rework time: UNKNOWN.
- Human intervention time: UNKNOWN.

#### Ресурсы

- Input tokens: UNKNOWN.
- Output tokens: UNKNOWN.
- Cached tokens: UNKNOWN.
- Compactions: UNKNOWN.
- Model switches: UNKNOWN.
- Provider errors: UNKNOWN.
- Actual cost: UNKNOWN.
- Ошибки инфраструктуры и инструментов: прерванный Build ASan/UBSan на предыдущем SHA, недоступные полные логи через анонимный GitHub API. На локальной сборке исправлена оставшаяся ссылка на `offset` после выделения общего вычисления отпечатка.

#### Качество

- Acceptance attempts: 0 для нового кандидата.
- First pass acceptance: UNKNOWN.
- Defects found: проектный дескриптор не различал прежний и заменённый PCM по тому же пути; независимый аудит не проводился.
- Defects fixed: сравнение отпечатков полного выбранного диапазона PCM при открытии и транзакционной перезагрузке; восстановление без отпечатка не подтверждает калибровку.
- Tests before: **1/1 RED** на контрольных случаях совпадающего диапазона и замены вне trim без проверки.
- Tests after: **76/76** строгих Release CTest (8,14 с), **67/67** целевых JVM-тестов, NDK syntax-check JNI для `arm64-v8a` и `x86_64`, формат и diff PASS. Локальные sanitizer и device/HIL не запускались.
- CI status: Mandatory [51041602137](https://github.com/obuhow/MyAndroidDAW/actions/runs/51041602137) **5/5 success** на точном SHA. Full Extended и целостность артефактов не проверены.
- Final status: **PARTIAL**.

#### Анализ

- Что заняло больше всего времени? UNKNOWN; основная инженерная работа — проверять ровно те prepared payloads, которые потребляет commit дорожек.
- Какие действия пришлось повторять? Strict Release после RED и поправки сборки, затем targeted CTest и JVM.
- Какие гипотезы не подтвердились? Регрессию ASan/UBSan в исходниках по предыдущему прогону подтвердить нельзя: тесты не стартовали.
- Что можно улучшить в спецификации или workflow? Зафиксировать native admission для каждого источника PCM на текущей ревизии и Android runtime-свидетель замены WAV по тому же пути.

## C — T8.1d, допуск калибровки на текущей native-ревизии

- Ветка `feat/m5-t81d-voice-register`, SHA `c55fe47fdba38a2d8c757faa90098eb3fa85f0e8`, tree `06c5190c0104df1de44be4a3a4f60d815a7f9aa4`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/c55fe47fdba38a2d8c757faa90098eb3fa85f0e8/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).
- Native допускает каждый регистр по отпечатку фактического диапазона Vocal-клипа и измеренным Spec 017 числу/охвату eligible frames. Новый замер публикуется в Studio после native ACK; Open/Undo/Redo проверяют подготовленный PCM. Замена PCM, trim и смена роли отзывают допуск. Перенос по времени и изменения пресета сохраняют допуск для того же диапазона. Старые записи без числа/охвата требуют повторного измерения.
- Проверки: строгий Release `-Werror`, **68/68** целевых CTest (4,56 с), **73/73** целевых Kotlin/JVM, NDK syntax-check `JniBridge.cpp` для `arm64-v8a` и `x86_64`, clang-format и diff PASS. Локальный Kotlin incremental compile не нашёл определения из неизменённых файлов; повтор с `-Pkotlin.incremental=false` прошёл. Локальные санитайзеры, runtime устройства и APK этого SHA не проверялись.
- [Mandatory 51084462073](https://github.com/obuhow/MyAndroidDAW/actions/runs/51084462073): на точном SHA публичный Jobs API подтвердил **5/5** `completed/success` (clang-format, strict Release, ASan+UBSan, TSan, Android debug APK). Full Extended, проверка артефактов и независимая приёмка открыты. Production Auto выключен; prepared decisions/stopped seek, section authoring, профильные полосы, Mirror, Live/Export, T8.1e/P08 и T9 (software RC и HIL) остаются открыты.

## C — T8.1d, подготовленная шкала решений в core-dsp

- Ветка `feat/m5-t81d-voice-register`, SHA `c88f0027d997abcebaac00c9fbe06561dc9cc4b3`, tree `cf6891f993207d6356706a9281924c4cc4b54448`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/c88f0027d997abcebaac00c9fbe06561dc9cc4b3/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).
- Шкала учитывает причинный hop, полуоткрытые секции и 150 мс непрерывного dwell. Решение доступно по абсолютному сэмплу независимо от порядка чтения. Строитель отвергает неверную ревизию признаков и превышение бюджета событий. Калибровка другой ревизии источника недоступна Auto; Manual с авторскими полосами сохраняется в паузе.
- Red: прежний путь с пустым состоянием при первом запросе на сэмпл 9248 потерял уже подтверждённый Chest. Green: строгий Release с `-Wall -Wextra -Wpedantic -Werror`, **105/105** целевых CTest (1,43 с), включая границу dwell внутри hop, инвалидность на границе dwell, секции, блоки 128/257, устаревший вход и точную границу бюджета. clang-format и diff PASS. Первый инкрементальный build завершился по таймауту; повтор с большим таймаутом прошёл.
- Exact-SHA [Mandatory 51093350594](https://github.com/obuhow/MyAndroidDAW/actions/runs/51093350594): Jobs API подтвердил **5/5** `completed/success` (strict Release, clang-format, ASan+UBSan, TSan и Android debug APK/Kotlin). Full Extended и содержимое артефактов не проверялись. На этом SHA шкала ещё не принадлежит production bundle; реальный stopped seek, Live/Export, T8.1e/P08, T9 и независимая приёмка открыты.

## C — T8.1d, страничная подготовка шкалы и владение bundle

- Ветка `feat/m5-t81d-voice-register`, SHA `5a361d4cb02272910c4e88fbc6c369700e4a102f`, tree `53d1b71efc50ea5fb739ffda3f5f8828ef181da0`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/5a361d4cb02272910c4e88fbc6c369700e4a102f/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).
- Вход worker — неизменяемая политика на ожидаемой ревизии и `PagedModulationProvider`. Сдвинутый кадр и отмена отклоняют шкалу целиком. Резерв событий входит в resident timeline и aggregate; при нехватке одного байта подготовка завершается до записи кэша. Ресурс Modulation удерживает шкалу и резерв до освобождения последней ссылки.
- Финальный строгий Release `-Wall -Wextra -Wpedantic -Werror`, **136/136** целевых CTest (6,27 с), `clang-format` и diff PASS. Первый прогон был также зелёным, но объект coordinator был старше последней правки; итог подтверждён после его пересборки. Два новых теста покрывают точный dwell при ненулевом начале диапазона и владение через реальный worker/coordinator.
- Exact-SHA [Mandatory 51102058138](https://github.com/obuhow/MyAndroidDAW/actions/runs/51102058138): Jobs API подтвердил **5/5** `completed/success` (strict Release, clang-format, ASan+UBSan, TSan и Android debug APK). Full Extended и содержимое артефактов не проверялись. На этом SHA Production Auto выключен; AudioEngine ещё не передаёт политику worker. Реальный stopped seek, аудиосвидетельства Live/Export, T8.1e/P08, T9 и независимая приёмка открыты.

## C — T8.1d, транзакционный захват авторской политики

- Ветка `feat/m5-t81d-voice-register`, SHA `d9068f529f00840a5d6f84beaa40a11cd8f59145`, tree `095e5c455b950c2ee6744f9511c547bdb1ce47a3`. [Handoff](https://github.com/obuhow/MyAndroidDAW/blob/d9068f529f00840a5d6f84beaa40a11cd8f59145/docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).
- AudioEngine захватывает профили, режим, секции и допущенную калибровку под control mutex одновременно со снимком PCM. Принятое изменение политики отзывает прежнюю подготовку, пригодные PCM и feature stores переиспользуются. Замена Vocal PCM отзывает калибровку.
- Red: после авторского изменения старая подготовка оставалась Ready, новый Export мог её захватить. Green: строгий Release `-Wall -Wextra -Wpedantic -Werror`, **272/272** целевых CTest (17,68 с), clang-format и diff PASS. Worker получает политику нового поколения и допущенный замер.
- Exact-SHA [Mandatory 51109267848](https://github.com/obuhow/MyAndroidDAW/actions/runs/51109267848) зарегистрирован. Локальные санитайзеры и Android не запускались. Production Auto выключен; Live, stopped seek, pinned Export, T8.1e/P08, Full Extended, T9 и независимая приёмка остаются открытыми.

## C — T8.1d, transport-bound stopped-seek lookup

- Working tree основан на `d9068f529f00840a5d6f84beaa40a11cd8f59145`; ещё не закоммичен. Добавлен lifecycle-safe read-only метод `captureM5VoiceDecisionAtStoppedPlayhead`: требует остановленный transport, текущие identity/generation и подготовленную decision timeline в том же modulation resource; sample берётся из playhead.
- Regression расширяет worker policy test: проверяет section override внутри секции, холодный stopped seek за секцию с абсолютным Manual Chest решением, отказ от stale identity и exclusive end. Первая версия focused Release: 27/27 CTest (9,09 с). После добавления двух отказных assertions запущен финальный повтор; результат ещё не получен. Формат и diff проверены до финального повторного теста.
- Этот host seam доказывает lookup после transport seek. Он не подключает timeline к callback graph или pinned Export и не является слышимым Live/Export witness. Production Auto выключен; T8.1d/T8.1e, P08 и T9 остаются открытыми.

## C — T8.1d, shared prepared decision consumers

- Candidate `94d537f40694c465714dc586fb38fa18334f424a`, tree `5ce3e684d1c8f13cc3caa7a9e23ff57afac7d108`, branch `feat/m5-t81d-voice-register`. Mandatory run [51122038681](https://github.com/obuhow/MyAndroidDAW/actions/runs/51122038681) completed with failure on the exact SHA: Release, ASan/UBSan and TSan all built successfully, then failed in CTest with exit code 8. Android debug APK and clang-format passed.
- Native CI logs returned 403 through the public API; GitHub web UI reported that the Test log could not be downloaded. ASan uploaded artifact `core-dsp-asan-ubsan-evidence` (17575164053), but artifact download returned 401. Failing native test names and diagnostics remain unknown. The Release failed-step annotation points to workflow line 1768 and contains only `Process completed with exit code 8`.
- Existing local Release build: full CTest **860/860 PASS** (69.34 s). `AudioEngineM5ProductionParity.*`: **25/25 PASS** over three full repetitions. `VoicePolicyReplacesBundleAndReusesUnchangedBackings`: **20/20 PASS**. `git diff --check` PASS; source worktree clean at `94d537f`.
- No speculative code change made. Exact-SHA Mandatory remains failed/unresolved; sanitizer evidence is not accepted. Next: retrieve the three native job logs or rerun with authenticated CI access and identify the failing CTest cases before a source correction. Live/pinned Export authored audio witnesses, Full Extended, independent review, T8.1e/P08, and T9/HIL remain open; Auto remains disabled.
- Follow-up candidate `bc7ebe260c1def7e1fc9e6f14e97be7cf83b1972`, tree `72804a7a7a100533ba152ef057a4b4071246cdf0`, Mandatory [51126181897](https://github.com/obuhow/MyAndroidDAW/actions/runs/51126181897) reached terminal `failure` on the exact SHA after 15m22s. `clang-format` and Android debug APK passed; Release, ASan/UBSan and TSan built successfully and failed in Test/CTest with exit code 8. The ASan/UBSan stopped-boundary repetition steps were skipped.
- The run page has only generic failed-step annotations. Unauthenticated job pages require sign-in to view logs; REST API is rate-limited (403, remaining 0). Artifact `core-dsp-asan-ubsan-evidence` exists (103 KB, SHA-256 `8daab307e0a52b6abf6f661bb9bb39473eadbf254f048ec96e32c72b94a4b6a6`) but is inaccessible in this session. Failing test names and diagnostics remain unknown; no source fix is justified. Local Release/parity repetitions recorded above remain green but do not satisfy exact-SHA Mandatory.
- No product gates advanced. Production Auto remains disabled. Next action is authenticated retrieval/reproduction of the native failures; only then proceed with production stopped-seek and shared Live/pinned Export witnesses. Full Extended, T8.1e/P08, independent review and T9/HIL remain open.
- Documentation-only candidate `d12d15520a180eb4c1c9b1a75238438c5c476aa9`, tree `b0e1ef5f8556c274de660231ade56b4576de3a92`, Mandatory [51130196071](https://github.com/obuhow/MyAndroidDAW/actions/runs/51130196071) completed with `failure` on the exact SHA. `clang-format` and Android debug APK passed. Release, ASan/UBSan and TSan builds passed and each failed in Test with exit code 8. The ASan/UBSan evidence artifact exists (103 KB, SHA-256 `22fadad76f63e4626c2e6f21dd322190c010721da8884df9779861a4f3178267`); stopped-boundary repeat steps were skipped. Public page gives only generic annotations, unauthenticated logs require sign-in, and REST is rate-limited; failed CTest names remain unavailable. No source change was included or justified. Mandatory is not green and no product gates advanced; Auto stays disabled.
- Documentation-only candidate `2c6ee1330b6319c1368dfbf12cdc4381f07234a2`, tree `57ece5bd32d98d231d97b4d282bf9318ce2994ad`, Mandatory [51133464317](https://github.com/obuhow/MyAndroidDAW/actions/runs/51133464317) completed with `failure` (15m29s) on the exact SHA. `clang-format` and Android debug APK/Kotlin tests passed. Release, ASan/UBSan and TSan builds passed; all three failed in Test with exit code 8. ASan/UBSan evidence artifact exists (103 KB, SHA-256 `dc983d623588d3b2e98654a0d7e9b012dffb412515e070e4b83431c131b5c9de`); stopped-boundary repeat steps were skipped. Job logs remain authentication-gated and annotations expose no failing test names/diagnostics. This candidate changed only the handoff; no source fix is justified. Mandatory remains failed, no product gates advanced, and Auto stays disabled.
- Documentation-only candidate `172283505d43f0c9dc60022637f89d01faf231e9`, tree `6efc64e0aa65db0ee1da0f8e798056a0db2a26ae`, Mandatory [51137383397](https://github.com/obuhow/MyAndroidDAW/actions/runs/51137383397) completed with `failure` (12m56s) on the exact SHA. `clang-format` and Android debug APK/Kotlin tests passed. Release, ASan/UBSan and TSan builds passed, then all three failed in Test with exit code 8. ASan/UBSan evidence artifact exists (103 KB, SHA-256 `2f36f20c22c9c15de6d769569c918773b97d6fc8f4d42794b3c88d18d88ab148`); stopped-boundary repeat steps were skipped. The public page still exposes only generic annotations and logs require authentication. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
- Documentation-only candidate `cf79d21a5b7c84b0e8628e3fcfb86d61472b2155`, tree `da9a1141ec79f8e037663ef7035d031de7206062`, Mandatory [51140781595](https://github.com/obuhow/MyAndroidDAW/actions/runs/51140781595) completed with `failure` (12m29s) on the exact SHA. `clang-format` and Android debug APK/Kotlin tests passed. Release, ASan/UBSan and TSan builds passed, then all three failed in Test with exit code 8. ASan/UBSan evidence artifact exists (102 KB, SHA-256 `474923104a016225aea4e8901d511334cd88a05c80add08e494ee7b038ecde5b`); stopped-boundary repeat steps were skipped. The public page still exposes only generic annotations and logs require authentication. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
- Documentation-only candidate `41e0c66b2d47fd6f66e4b029de0fd3570270e7ce`, tree `50d2c6fbee83e41444e37d90b0b7b41476a5c69e`, Mandatory [51145165977](https://github.com/obuhow/MyAndroidDAW/actions/runs/51145165977) completed with `failure` (9m23s) on the exact SHA. `clang-format` and Android debug APK/Kotlin tests passed. Release and TSan built successfully, then their Test steps failed with exit code 8. ASan/UBSan was cancelled during Build; its Test, evidence and stopped-boundary repetition steps were skipped, so no sanitizer artifact was produced. Public annotations are generic and job logs require authentication. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
- Documentation-only candidate `0055331559ce64b8ae3887ff0f2bc6170f0155ff`, tree `61c6cb0b3be8c5258efd7566ebdfe7ca68053759`, Mandatory [51147775624](https://github.com/obuhow/MyAndroidDAW/actions/runs/51147775624) completed with `failure` (16m00s) on the exact SHA, as confirmed by the GitHub Actions API. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan built, then Test failed with exit code 8. ASan/UBSan built, then Test failed with exit code 8; its evidence upload succeeded, with artifact size 105,238 bytes and API digest `sha256:44f7412728dc664de60cea56e992618da3d061bb30601dd67183a590231e42d2`; stopped-boundary repetition was skipped. Public annotations are generic and the Actions logs API returned 403, leaving exact failing tests unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
 - Documentation-only candidate `5760cb27453e012703723fd9fa6e99633650aafe`, tree `b3533b9aa9737935024a3d92d094c8fab8f6c266`, Mandatory [51154094938](https://github.com/obuhow/MyAndroidDAW/actions/runs/51154094938) completed with `failure` (15m33s) on the exact SHA. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan built, then Test failed with exit code 8. ASan/UBSan built, then Test failed with exit code 8; evidence upload succeeded, with artifact size 105,289 bytes and API digest `sha256:1d263760b66c35cccd22c68553646b3e74d6396395e74777218c3e9f4272fe7e`; stopped-boundary repetition was skipped. Public annotations are generic and the Actions logs API returned 403, leaving exact failing tests unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `a5239a674a402c36bce74b75f0b8efc267e6fb73`, tree `2f2cb793e120687c290393fb0d4412f33a19138a`, Mandatory [51158727553](https://github.com/obuhow/MyAndroidDAW/actions/runs/51158727553) completed with `failure` (46m05s) on the exact SHA. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan built, then Test failed with exit code 8. ASan/UBSan failed after 45m59s while still in Build because the hosted runner lost communication with the server; its Test, sanitizer evidence and stopped-boundary repetition steps were skipped. Only `app-debug-apk` (12,015,237 bytes, API digest `sha256:0f83fb7e004e118592a3993b6e422b6415fb03cf6735fb5cecbf95f6fa07acc1`) and `kotlin-junit-xml` (20,803 bytes, API digest `sha256:45043cb754c3dc1b74a37cbb7cbdf613c6623d338a83e0fd3afbb59b1518f407`) artifacts exist; no ASan/UBSan evidence artifact was produced. Public annotations expose no failing CTest names, and the Actions logs API remains authentication-gated. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `c49a88a7191a98e332310d07359e5314a8e253ae`, tree `8908f3e271c4b138fcef7b59fc012103092e17ce`, Mandatory [51168931644](https://github.com/obuhow/MyAndroidDAW/actions/runs/51168931644) completed with `failure` on the exact SHA. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release built then Test failed with exit code 8; TSan built then Test failed after 13m23s; ASan/UBSan failed during Configure with exit code 1. ASan Build/Test and stopped-boundary repetition were skipped; evidence upload found none of `build/tested-sha.txt`, `build/asan-ubsan-ctest.log`, or CTest last-test logs, and no sanitizer artifact exists. The only artifacts are `app-debug-apk` (12,015,232 bytes, API digest `sha256:a0f7a14ae19605ab1cdccae1dba3c0fa59197f7659723783c2d41c2703cf49e0`) and `kotlin-junit-xml` (20,709 bytes, API digest `sha256:ee1d9206e9ae89080b8fa4e0f230ccfb3031e03be5a108d64fbb4afab2050f4a`). Public annotations expose no failing CTest names; TSan has no public failure annotation. The Actions logs endpoint returned 403 and the UI requires sign-in, leaving Release/TSan diagnostics unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `c93e45d70983d045a3a1dfced68da8fc42b39ac5`, tree `3a8385c3c72210895f8ff957b4ce0a374e40c741`, Mandatory [51172511002](https://github.com/obuhow/MyAndroidDAW/actions/runs/51172511002) completed with `failure`. The GitHub Actions UI identifies run #379 on short commit `c93e45d`, matching this local exact HEAD; the unauthenticated Actions API returned 403, so the full `head_sha` could not be independently fetched. `clang-format` and Android debug APK/Kotlin tests passed. Release, TSan and ASan/UBSan built then Test failed with exit code 8. UI artifact digests: APK `sha256:2f24bc8c8e33e1504f453db8c133f00ccc58b6d87bf703281757b41293699534`; ASan/UBSan evidence (102 KB) `sha256:663e8b6a9abf26ed03b671ff3862b3f9450a516c86f24fabd63d06fb19cdce16`; Kotlin XML `sha256:aabfb77e9a979a313da8ea000d86c39da80cfada5c2c92794cf602e86f982124`. Public annotations expose only generic exit code 8; job logs require sign-in, so failing CTest names are unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `833acb18625d519b5e7f774bc2517bd556080c58`, tree `c8653de2c2d0bf80d4c9217abbb4a92e251cfe84`, Mandatory [51175328905](https://github.com/obuhow/MyAndroidDAW/actions/runs/51175328905) completed with `failure` on the exact SHA confirmed by API `head_sha`. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release, TSan and ASan/UBSan built, then Test failed with exit code 8. ASan/UBSan evidence artifact is 104,969 bytes, API digest `sha256:df405d6d5c0bbfb538a8cd367def2bf778002b2756091796358a3be9a20bc0df`; stopped-boundary repetition was skipped. Other artifacts: APK (12,015,236 bytes) `sha256:3b57f12ae8ff693b7a66d4d6a610c2650e28b76e43a7afc1bd50f1b2e513bc6d`, Kotlin XML (20,728 bytes) `sha256:b9274d1685924610185b52149558e3af568abf7b5402ee4eb7090f46faa6fef2`. Public annotations expose only generic exit code 8. Logs API returned 403 and artifact download returned 401, leaving failing CTest names unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `81648e2559c7d1794fd3b73b6c1ded7a83e2afaa`, tree `e21ddb6dfffcf4ae77865b03d168dacdc3abfe59`, Mandatory [51179600709](https://github.com/obuhow/MyAndroidDAW/actions/runs/51179600709) completed with `failure` on the exact SHA confirmed by API `head_sha`. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan built, then Test failed with exit code 8; ASan/UBSan built, then Test failed with exit code 8. ASan/UBSan evidence artifact is 105,068 bytes, API digest `sha256:f667322853b0c9f64cab4673cc06474415d5bc08fdab0f1711ce23aec11c96af`; stopped-boundary repetition was skipped. Other artifacts: APK (12,015,244 bytes) `sha256:a44640855b6309a69bb0c2fd40fa08c5e883d583d27db47113e5bb03f69a95a4`, Kotlin XML (20,718 bytes) `sha256:103d6eec402a9a2623c4634071fe81d41e32f97cceccfafd72088e51a21088c1`. Public annotations expose only generic exit code 8. Logs API returned 403, leaving failing CTest names unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `b02d319a30ec5718566d8e2c4b354eace1b4c2af`, tree `9462c801e63a09a67161e3328af1bc604bdcda81`, Mandatory [51182715910](https://github.com/obuhow/MyAndroidDAW/actions/runs/51182715910) completed with `failure` on the exact SHA confirmed by API `head_sha`. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan built, then Test failed with exit code 8; ASan/UBSan built, then Test failed with exit code 8. The ASan/UBSan evidence upload step succeeded; artifact metadata, annotations and logs endpoints returned 403, so artifact digests and failing CTest names are unavailable; stopped-boundary repetition was skipped. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `a64aab8e093001957c34f18f2f2fa414cb9498cd`, tree `b75b6ef60781909d0013cdee6eae04bf4c0c7601`, Mandatory [51185622316](https://github.com/obuhow/MyAndroidDAW/actions/runs/51185622316) is terminal `failure` in the Actions UI. The UI identifies pushed commit `a64aab8` on `feat/m5-t81d-voice-register`, matching local HEAD; unauthenticated Actions run/jobs/artifacts API calls returned 403 rate limit, so the full `head_sha` could not be independently confirmed. All five UI jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release, TSan and ASan/UBSan built, then Test failed with exit code 8. UI artifacts: APK (11.5 MB) `sha256:495934a11865dc5f99b08d9e133125875a4e221f76e11047d7376ec7a22c8b4f`, ASan/UBSan evidence (103 KB) `sha256:e2e686aaa6368bfeab197c4b72e782b949b45dc85d769a2983f6f4e61cd1a4c3`, Kotlin XML (20.2 KB) `sha256:5ab424fb0501df2d3b0c90731c7ce59f0522ffc2814b4ab8c776e031d19f1240`. UI annotations expose no failing CTest names and logs require sign-in. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `aa1b6e442da629d4ce747120e5aebb8e3115ac49`, tree `8411366b56f88db10f3b1415116c73ce91476488`, Mandatory [51189149289](https://github.com/obuhow/MyAndroidDAW/actions/runs/51189149289) completed with `failure` on the exact SHA confirmed by Actions API `head_sha`. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan built, then Test failed with exit code 8; ASan/UBSan failed during Build with exit code 143, so its Test and evidence upload were skipped. Uploaded artifacts: APK (12,015,234 bytes) `sha256:174fae3c9aa0e359106a72469b1bc2800c060e551d8abf89d0ee59d3009a425c`, Kotlin XML (20,747 bytes) `sha256:82bc9eb8451b4d83ebc771567c31165cd796fc31d9baa75e2cdfe0db9f14ee6f`; no sanitizer evidence artifact exists. Failed-job annotations expose only generic exit codes, and logs returned 403, so failing CTest names and the ASan/UBSan Build termination cause are unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `f40a634c4b1bdcad6bba6350daa1ae80a05f8fe7`, tree `ea49230dae6a566fe49867d512cbe2c075856549`, Mandatory [51191772898](https://github.com/obuhow/MyAndroidDAW/actions/runs/51191772898) completed with `failure` on the exact SHA confirmed by Actions API `head_sha`. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release, TSan and ASan/UBSan built, then Test failed with exit code 8. ASan/UBSan evidence artifact is 105,369 bytes, API digest `sha256:6abe0bcbcd577ef924f800cebb2a35bad98bda5882ee1ab272fbc30d67dfdf4e`; other artifacts are APK (12,015,232 bytes) `sha256:14c801ffaf64808c651dde5bbcc6fefe1eab9969916c66bc5ed2bb99ceffed7c` and Kotlin XML (20,749 bytes) `sha256:7e227d849efa2d2b25dc1e1a15c1f42e720921e6b5ca09c893c8201a8fe3e896`. Failed-job annotations expose only generic exit code 8; logs returned 403, leaving failing CTest names unavailable. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `6c144a930468a69ada5a8fc93f400e217d22e7d5`, tree `b7aa4740b6ed185039f84561cfec8c072e256da5`, Mandatory [51194967780](https://github.com/obuhow/MyAndroidDAW/actions/runs/51194967780). Actions API confirmed the full `head_sha` while queued and in progress; terminal run/jobs/artifacts requests hit unauthenticated rate limit 403. The Actions UI shows terminal `failure` for pushed `6c144a9` on the feature branch. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release and TSan failed at Test with exit code 8; ASan/UBSan was canceled (“The operation was canceled”). UI artifacts: APK (11.5 MB) `sha256:189ca71abde6f76a4564ffad1078ad81fe75e2cea5d803b6a4c10deda0f01603`, Kotlin XML (20.2 KB) `sha256:61eb2da56086ee01b70592026b84c4be5de2948161108d61b5faa724620f3008`; no sanitizer evidence artifact is available. Logs were unavailable; failing CTest names and cancellation cause remain unknown. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - Documentation-only candidate `0af6e8b856a413eea0d7cba37d8768d3344922ca`, tree `8165bbd96f8278e7c45dd7befc1aa76d2dee05c1`, Mandatory [51196866278](https://github.com/obuhow/MyAndroidDAW/actions/runs/51196866278). Actions API confirmed the full `head_sha` while queued and in progress; terminal run/jobs/artifacts requests returned unauthenticated rate limit 403. The Actions UI shows terminal `failure` for pushed `0af6e8b` on the feature branch. All five jobs are terminal: `clang-format` and Android debug APK/Kotlin tests passed; Release, TSan and ASan/UBSan failed at Test with exit code 8. ASan/UBSan evidence artifact is about 102 KB, UI digest `sha256:33b4cb76eae74fa93879f917d4066f67835fa18ba05562132a33ee21d23b12c0`; other UI artifacts: APK (about 11.5 MB) `sha256:9eb8e71646e936899c1d6b2c13faa3eca883e5c55d08d46ffc43b4a9d80507b0`, Kotlin XML (about 20.2 KB) `sha256:6506c70f93f6009e61056af43d751256c29abc61c9bbfce76c3cd9609227fa33`. UI annotations expose only generic exit code 8; logs and terminal API responses were unavailable, so failing CTest names are unknown. No source changes were present or justified. Mandatory remains failed; Auto and all remaining product/acceptance gates stay open.
  - User-provided logs and sanitizer evidence for run [51196866278](https://github.com/obuhow/MyAndroidDAW/actions/runs/51196866278) identify tested SHA `0af6e8b856a413eea0d7cba37d8768d3344922ca` (matching API-confirmed `head_sha`). Release, TSan and ASan/UBSan each failed only CTest #103 `OfflineMixdownTest.VoiceProfileExportRequiresMatchingPreparedDecisionTimeline` (861/862 passed). The two assertions were masked by an invalid test fixture: its snapshot end was 100 while the WAV/export span was 400 frames, so validation correctly returned `Invalid M5 export snapshot` first. Corrected only the test snapshot/identity end sample to 400. Focused Release test-target build passed; the named CTest passed 1/1; `clang-format --dry-run --Werror` and `git diff --check` passed.
  - Source candidate `6bc2b0a943b2e3ed9d2e2436c82613be9d8e33d8`, tree `f8400aa09f4766cee9dd3e5c9e3f9e107ca8ea31`, Mandatory [51204214342](https://github.com/obuhow/MyAndroidDAW/actions/runs/51204214342) completed `success` on exact SHA confirmed by Actions API. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`, and Android debug APK/Kotlin. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `badb7a6885fdb7dfb6de4966da2ac9bda9268f19`, tree `65f399d97c0a43e1d2f43a0a84088a23994ccb3d`, Mandatory [51206802479](https://github.com/obuhow/MyAndroidDAW/actions/runs/51206802479) completed `success` on exact SHA confirmed by Actions API. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`, and Android debug APK/Kotlin. No production behavior changed; Full Extended exact-SHA and all remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `e5131127e1c4f162bc980b9c9d7398fdc30c850b`, tree `796d793ec493f3a7bb08cd6e250caa4783d1f284`, Mandatory [51208951635](https://github.com/obuhow/MyAndroidDAW/actions/runs/51208951635) was confirmed by Actions API on the exact SHA. Successful rerun attempt 2 is terminal `success` in the Actions UI; all five jobs passed, including ASan/UBSan Test, evidence upload and stopped-boundary repetition. Evidence artifacts: `core-dsp-asan-ubsan-evidence` `sha256:5dc6759052bad88a476872aa13a4f523bf535faea826fbc6cb4fda457159128a`, and `core-dsp-asan-ubsan-stopped-boundary` `sha256:43374eca0bea211f4110ce350de15e1bccd8cece6c152005c3ab286d1fe67931`. Final REST status query was rate-limited after terminal UI confirmation; no production behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `b14aa2535e0c7202331b3e61452eef93264079c3`, tree `1024e6bdb7a1b14bf59263ea5aec2b464e3bce07`, Mandatory [51218427741](https://github.com/obuhow/MyAndroidDAW/actions/runs/51218427741) was located on the exact pushed SHA. The terminal Actions UI reports `success`; all five jobs passed, including ASan/UBSan Test, evidence upload and stopped-boundary repetition. Final REST status query was rate-limited after terminal UI confirmation; no production behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `41bcfbc19d7f18b17d0499a26d72091241d085db`, tree `7bc996efac7ab0fa27e5015234912f3b404ed0a3`, Mandatory [51221131457](https://github.com/obuhow/MyAndroidDAW/actions/runs/51221131457) was located on the exact pushed SHA. The terminal Actions UI reports `success`; all five jobs passed, including ASan/UBSan Test, evidence upload and stopped-boundary repetition. Final REST status query was rate-limited after terminal UI confirmation; no production behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `7e07c3e3bd479e2f436df478ace7c6f407c9cd4c`, tree `1daa52dbf51ca6165eed4c332ae148b8eeeaa962`, Mandatory [51223531698](https://github.com/obuhow/MyAndroidDAW/actions/runs/51223531698) completed terminal `success` in the Actions API on the exact full `head_sha`. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`, and Android debug APK/Kotlin tests. No source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `852b0b80383f08009a0661223b2e194e6b572b18`, tree `2a5c22387c93210e3273a2e05cf052243ad85472`, Mandatory [51225947018](https://github.com/obuhow/MyAndroidDAW/actions/runs/51225947018) was confirmed by Actions API with the exact full `head_sha` while in progress, then reached terminal `success` in the Actions UI. All five jobs passed, including ASan/UBSan Test, evidence upload and stopped-boundary repetition. Final REST query was rate-limited after terminal UI confirmation; no source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `49c62fdebd26ced93dcda9846fa8af562b11ce81`, tree `342fda9cabf0a77052377cc4605736e9c4154e17`, Mandatory [51228973735](https://github.com/obuhow/MyAndroidDAW/actions/runs/51228973735) was located on the exact pushed commit. The terminal Actions UI reports `success`; all five jobs passed, including ASan/UBSan Test, evidence upload and stopped-boundary repetition. REST API terminal checks were rate-limited; no source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `7802977d25b03cc7a5c7555bbf9f969807494b97`, tree `61dab5c0b7ea02e2b1f0ac6741abde7d05305e0f`, Mandatory [51231329805](https://github.com/obuhow/MyAndroidDAW/actions/runs/51231329805) was located on the exact pushed commit. The terminal Actions UI reports `success`; all five jobs passed, including ASan/UBSan Test, evidence upload and stopped-boundary repetition. REST API terminal checks were rate-limited; no source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `73c3f88bdb63568ad5fa8712a6550f3ceb8fe9f6`, tree `e7c61b27a0c467af0fc38c1803f23901566a1419`, Mandatory [51234048430](https://github.com/obuhow/MyAndroidDAW/actions/runs/51234048430) completed `completed/success` in the Actions API on the exact full `head_sha`. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`, and Android debug APK/Kotlin tests. No source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `334ade0b27e7d762e5c544ff8ab77e34547482bf`, tree `3ce73b313df94ea0e06626fa9eab9382625e8d68`, Mandatory [51236700987](https://github.com/obuhow/MyAndroidDAW/actions/runs/51236700987) was located on the exact pushed commit. The terminal Actions UI reports `success`; all five jobs passed, including ASan/UBSan evidence upload and stopped-boundary repetition. REST API terminal queries were rate-limited; no source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `c020536326dbe80719fbda606fd783e88657b8d8`, tree `fd87e19b1baabd3d4c9e4ceb7aaa24121a33604f`, Mandatory [51239434962](https://github.com/obuhow/MyAndroidDAW/actions/runs/51239434962) was located on the exact pushed commit. The terminal Actions UI reports `success`; all five jobs passed, including ASan/UBSan evidence upload and stopped-boundary repetition. REST API terminal queries were rate-limited; no source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
  - Documentation candidate `a17101df1b455878366fd91b2f7d272eff60bf72`, tree `c15df3400b3286d017eeb13fedb0f26d7cd93eb5`, Mandatory [51242123432](https://github.com/obuhow/MyAndroidDAW/actions/runs/51242123432) completed `completed/success` in the Actions API on the exact full `head_sha`. All five jobs passed: Release, ASan/UBSan, TSan, `clang-format`, and Android debug APK/Kotlin tests. No source behavior changed. Full Extended exact-SHA and remaining product/acceptance gates stay open; Auto remains disabled.
## C — T8.1d, authored Manual/section consumption in Live and pinned Export

- Feature branch `feat/m5-t81d-voice-register`, source candidate
  `1e7ff1e7ccea72489744af7ae9167fa850eff51e`, tree
  `df6d7106331014a78ecd8ea0e843d8da19a32d36`. The checkpoint adds
  `AudioEngineM5ProductionParity.AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport`
  and records the result in the handoff.
- The witness uses the normal AudioEngine configuration/preparation path, creates
  a baseline and an authored Manual/section snapshot, and compares Live callback
  output with pinned OfflineMixdown output from the same settings/source revision
  on the same absolute project-sample scale. Live blocks are 128 frames; Export
  blocks are 257 frames.
- Focused Release CTest passed **4/4** in 1.81 s, including the new witness and
  three stopped-seek/voice lifecycle cases. Standalone XML evidence passed **1/1**
  in 0.428 s: 47-frame effective latency, 32,674 aligned samples, zero
  non-finite values, zero bit differences, zero maximum absolute error and zero
  RMS error for Live versus pinned Export. The authored policy changed both Live
  and Export versus baseline by max absolute difference `0.2641612664`.
- This closes the authored Manual/section prepared-decision consumption witness
  for Live and pinned Export. Production Auto remains disabled; T8.1e/P08, Full
  Extended, exact-SHA Mandatory, independent review and T9/HIL remain open.
- Required next step at registration was to run Mandatory once for exact
  `head_sha` `1e7ff1e7ccea72489744af7ae9167fa850eff51e` and record terminal
  job status; that run is recorded below as failed due to ASan/UBSan
  cancellation.

- Mandatory [51249643725](https://github.com/obuhow/MyAndroidDAW/actions/runs/51249643725)
  reached terminal `failure` on exact candidate SHA
  `1e7ff1e7ccea72489744af7ae9167fa850eff51e`. The Actions UI identified the
  pushed commit on `feat/m5-t81d-voice-register`; all five jobs are terminal:
  `clang-format` passed (19s), `core-dsp Release` passed (4m41s), `core-dsp
  TSan` passed (13m30s), and `Android debug APK` passed (3m24s). The only
  failed job was `core-dsp ASan + UBSan` (2m44s), with the sole public error
  annotation `The operation was canceled.`
- No failing CTest name or sanitizer diagnostic is exposed publicly; the
  canceled ASan/UBSan job did not provide test, evidence-upload, or
  stopped-boundary repetition evidence. This does not reproduce a source
  failure, so no source correction is justified. Mandatory remains not green;
  no product gate advanced, Auto remains disabled, and Full Extended,
  T8.1e/P08, independent review and T9/HIL remain open. The next required
  action is an exact-SHA Mandatory success or authenticated diagnostic of a
  reproducible source failure.

- Mandatory [51254337448](https://github.com/obuhow/MyAndroidDAW/actions/runs/51254337448)
  completed terminal `success` on exact candidate SHA
  `0f1e0234c7e0ae018829a94e7e65e842fd211744` for
  `feat/m5-t81d-voice-register`. The run lasted 15m38s; all five jobs passed:
  `clang-format` (19s), `core-dsp Release` (4m23s), `core-dsp ASan + UBSan`
  (15m33s), `core-dsp TSan` (9m15s), and `Android debug APK` (2m24s,
  including successful `assembleDebug` and `testDebugUnitTest`).
- Four artifacts were produced: `app-debug-apk`, `kotlin-junit-xml`,
  `core-dsp-asan-ubsan-evidence`, and
  `core-dsp-asan-ubsan-stopped-boundary`. Mandatory is now green for this
  candidate. The product gates remain open in order: production stopped seek,
  shared sample-indexed Live/pinned Export evidence, Full Extended exact-SHA,
  T8.1e/P08, independent review and T9/HIL; Auto remains disabled and no
  acceptance is claimed.
