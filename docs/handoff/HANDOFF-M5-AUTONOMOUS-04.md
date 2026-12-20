# M5-AUTONOMOUS-04 — совмещённый кандидат

**Статус: PARTIAL / SELF-VERIFIED.** Ветка разработки `feat/m5-t8-atomic-combined`, worktree `../android-daw-t8-atomic-combined`. Для интеграции требуется независимая приёмка.

## Stage B — состав и происхождение

Базовое дерево `8a7d162a389453b96cadbf86f69f2d6d280fd08d`, коммит `06c674635792aa7111941b43665a34690c8b10ba`. Оба merge-коммита сохраняют родителей:

- `80af366a10d6ead698c0e83b467a9ff5d7db0184`: T7.4 `bcea61ed19e26654a12984c74e0d52a3c4d7fe36` и T8 `112616d60da40bb11f7fb2235e4dae398b445c14`.
- `06c674635792aa7111941b43665a34690c8b10ba`: `80af366`, дизайн и Decision Record `cfa24b375f135255f5de9f08e4da24ec9ef981bb`, утверждённая поправка `45ec654f77835dd3f26263672a6c3a2d6644b842`.

На совмещённой базе C++/CI совпадают с T7.4, Kotlin — с T8. Независимый GO T7.4 разрешает разработку на этой базе. [Успешный run T7.4](https://github.com/obuhow/MyAndroidDAW/actions/runs/49984705957/attempts/2) проверен по метаданным `head_sha`; содержимое архивов недоступно через анонимный REST (HTTP 401). Незакоммиченные handoff в исходных T8 и T8.1a worktrees сохранены.

## Stage C — транзакция и вертикальная проверка

- `StudioSession.updateM5Configuration` — общая точка отправки пресета M4/M5, intensity и A/B bypass в JNI. C++ валидирует версии, контекст/ревизии и весь переданный поддерживаемый payload до публикации; `Accepted` поднимает settings revision один раз, `NoOp` сохраняет ревизию и подготовку, отказы возвращаются до мутаций. Подготовка запрашивается отдельной командой и может завершиться `Failed` после `Accepted`. Ack несёт ключ проекта, поколение сессии, исходную и ожидаемую/принятую ревизии и идентификатор принятой конфигурации (settings revision в пределах контекста). Wire/algorithm/cache версионируются отдельно: `2/1/1`.
- Ресурсный барьер Open/Undo допускает M4 на текущем контексте, если принятая проекция M5 не меняется. Open при выключенном M5 сохраняет authored-параметры проекта; включение — отдельный запрос. Откат применения параметров Open передаёт предыдущий bypass в составе той же транзакции. Барьер изменения дорожек из T8 способен отозвать Ready до попытки применения параметров; откат дорожек не восстанавливает прежний подготовленный объект. Гарантия «отказ сохраняет Ready» проверяется для самой конфигурационной команды.
- Поддерживаемая проекция: M5, подготовленный Keys wet и Glue (`enable`, `driveDb`, `bias`, `mix`, фиксированные 2×). Live сообщает эффективный Mix только после успешного аудиоблока; Export использует pin той же принятой конфигурации. Остальные authored-значения сохраняются штатным T8 путём. Существующий MicroTuner использует Vocal как опору, не переписывает исходный PCM; регрессия нулевого Follow относится к DSP-шву. Проекция авторского Follow в этом кандидате отсутствует.
- Wire v2 сам по себе не повышает algorithm/cache version. Для реального изменения Glue по-прежнему действует консервативная инвалидация по settings revision; reuse PCM между ревизиями Glue отдельно не доказан. По этому чекпоинту нельзя принять полный критерий совместимого selective reuse.

## D8 — spec gate, удаление применённого пресета

Неактивный пользовательский пресет удаляется атомарным переименованием в `<id>.deleted`; метка даёт сохранённому проекту однозначное восстановление при повторном открытии. Ошибка переименования сохраняет запись. Удаление применённого пресета пока требует отдельного снятия.

У одного запроса «удалить применённый» две независимые границы: native ack снятия стиля и долговечная фиксация удаления. Если сначала получить ack, сбой до долговечной записи оставляет проект и библиотеку без признака принятой операции; вернуть прежние поля Kotlin недостаточно для возврата Ready. Если сначала фиксировать намерение, при перезапуске нельзя узнать, принял ли native команду или отклонил её, если процесс завершился до записи исхода.

**Решение владельца:** перезапуск в этом окне должен завершить удаление или сохранить пресет и проект? Минимальный протокол после выбора: один долговечный intent по идентификаторам проекта/пресета и ожидаемой ревизии; при подтверждённом отказе снять intent, при подтверждённом снятии стиля — повторяемо перевести запись в существующий tombstone. При открытии tombstone уже очищает сохранённую ссылку и embedded style. Остаточный intent без известного исхода обрабатывается по правилу владельца. До выбора протокол не включён. Приёмочные инъекции: native reject, отказ записи/rename, аварийный выход по обе стороны ack и tombstone, повторный запуск восстановления, Undo/Redo и повторное открытие проекта.

## R — владение и резервирование

- Лимиты admission: worker/temp 128 MiB, PCM/prefetch 64 MiB, timeline/prefetch 32 MiB, суммарно 224 MiB, диск 1 GiB.
- `M5PcmStore`/`M5TimelineStore` удерживают общий `M5BackingStore` и `M5CacheDirectory`. После ухода worker/Live reservations остаются реально запрошенные heap-байты метаданных, в том числе у Export при нулевой worker/Live reservation. Export pin продолжает удерживать disk reservation.
- Измерение разбивает отслеженные байты на malloc-requested, заголовки witness и выравнивание. Метаданные уже входят в соответствующий домен; добавлять их повторно к prep total или к резервам нельзя. Пики доменов берутся в разные моменты; для общего пика берётся одновременное значение. Служебные байты аллокатора и весь RSS приложения здесь не измеряются. Изменений admission/лимитов нет; доказательство покрытия каждого байта на пределе и изменение срока удержания reservation остаются открыты.

| Состояние | Зарезервировано, B | Запрошено, B | Заголовки witness, B | Отслеживаемое владение, B | Disk reservation, B |
|---|---:|---:|---:|---:|---:|
| Active | 6 235 360 | 6 247 080 | 35 288 | 6 282 368 | 274 128 |
| Active + running / cancelled-running + deferred | 16 665 024 | 12 490 154 | 70 488 | 12 560 642 | 548 256 |
| Retiring + Ready | 12 470 720 | 12 488 038 | 68 992 | 12 557 030 | 548 256 |
| Export-only | 0 | 3 870 | 2 992 | 6 862 | 274 128 |
| Replacement + cleanup pending | 6 235 360 | 6 247 670 | 34 848 | 6 282 518 | 548 256 |
| Released | 0 | 0 | 0 | 0 | 0 |

Выравнивание в приведённых срезах Strict Release — 0 B. На Active разница запрошенного и резервированного: 11 720 B (11 528 вне PCM/timeline + 192 timeline); на Retiring + Ready: 17 318 B (16 934 + 384); на Replacement: 12 310 B (12 118 + 192). У Export-only из 3 870 B запрошенных 3 742 относятся к категории metadata и уже включены в итог. В пересчёте с заголовками witness разницы составляют 47 008 / 86 310 / 47 158 / 6 862 B соответственно. В первом запуске, с другим временным путём cache, Export-only составил 3 793 B запрошенных. Пиковая разница категории не вычитается из резерва другого момента.

## Проверка и запрос независимой приёмки

Нужны отдельные результаты [CI](../../.github/workflows/ci.yml) и [DSP Extended Verification](../../.github/workflows/dsp-extended.yml) для одного `head_sha`. Оба запускаются push на `feat/m5-t8-atomic-combined`; сообщение коммита с `[full-ci]` выбирает `full` с обоими санитайзерами по умолчанию. Используем push-триггер, поскольку на `main` нет extended workflow для ручного запуска. Сверить manifest SHA/tree и скачать артефакты. Локальный короткий witness не заменяет 5/30-минутные прогоны.

Запрос рецензенту: проверить транзакцию и failure-after-accept, точку отсчёта в Glue Live/Export, PCM pin после изменений, границы Undo/Open, справедливость вывода об ownership и решение D8. До доставки запроса и независимого ответа результаты остаются SELF-VERIFIED. Интеграция требует отдельного GO архитектора.

В принятом дереве T7.4 проверка замены координатора называется `M5RenderCoordinatorTest.ProductionLimitsIncludeDeferredLiveResources`; она и `AudioEngineM5ProductionParity.ExportPinReleasesPreparationOnlyDisk` прошли в локальном Release. Имя `ProductionLimitsIncludeExportPinsAcrossCoordinatorReplacement` из DESIGN в исходниках отсутствует.

## Task Metrics Report

| Поле | Значение |
|---|---|
| Project / Milestone | MyAndroidDAW / M5 |
| Task ID / Complexity | M5-AUTONOMOUS-04 / XL |
| Model / Provider | GPT-6.2 Sol (`gpt-6.2-sol`) / OpenAI |
| Base SHA | `06c674635792aa7111941b43665a34690c8b10ba` |
| Final SHA | SHA checkpoint-коммита, содержащего этот handoff; полный идентификатор — в итоговом отчёте сессии |
| Task created | UNKNOWN |
| Execution started | UNKNOWN |
| Execution finished | UNKNOWN; время локального checkpoint доступно в Git |
| Acceptance finished | UNKNOWN — приёмка открыта |
| Estimated duration | UNKNOWN |
| Actual elapsed time | UNKNOWN |
| CI waiting time | 0 — CI кандидата не запущен |
| Blocked time | UNKNOWN |
| Rework time | UNKNOWN |
| Human intervention time | UNKNOWN |
| Input tokens | UNKNOWN |
| Output tokens | UNKNOWN |
| Cached tokens | UNKNOWN |
| Compactions | UNKNOWN |
| Model switches | UNKNOWN за полную историю |
| Provider errors | UNKNOWN за полную историю |
| Actual cost | UNKNOWN |
| Tool errors | Промежуточная C++ сборка не прошла; повторная строгая Release сборка прошла. Gradle восстановлен после выбора установленного SDK/NDK и полного JDK 21 вместо JRE 17. SSH/HTTPS push заблокирован на preflight, анонимное скачивание CI-архивов вернуло HTTP 401. |
| Acceptance attempts | 0 |
| First pass acceptance | UNKNOWN |
| Defects found | UNKNOWN по количеству; раздельное применение M4/M5, недостающее покрытие ownership, окно D8 |
| Defects fixed | UNKNOWN по количеству; единый путь M4/M5 и связанных style-команд, проверка no-op, проекция Glue и эффективный статус |
| Tests before | UNKNOWN для совмещённого дерева; T7.4 GO — отдельное историческое свидетельство |
| Tests after | Strict Release 788/788, 0 пропусков, 67,65 с; Kotlin/Gradle `:app:testDebugUnitTest` 240/240, 28 suites, 0 пропусков; 2 новых authored host-теста; `clang-format`, строгая синтаксическая проверка `JniBridge.cpp`/`AudioEngine.cpp` на Linux и short memory witness |
| CI status | BLOCKED до публикации кандидата; артефакты Android APK, Kotlin/Gradle в CI, ASan/UBSan, TSan и 5/30-минутное покрытие на точном SHA — UNKNOWN |
| Independent review | UNKNOWN — запрос подготовлен, рецензия не получена |
| Final status | PARTIAL / SELF-VERIFIED; интеграционная приёмка открыта |
| Glue A/B | 48 kHz, начало сэмпл 10, 16 384 кадров и 32 768 отсчётов на режим, 47 кадров PDC, Live/Export блоки 128/257; Drive 9 dB, Bias 0,12, Mix 0% и 62,5%; peak A/B 0,17891037464141846 в каждом тракте, Live RMS A/B 0,050940454566156597. Peak сигнала 0,50118720531463623; max abs/RMS Live↔Export 0, битовых различий 0, non-finite 0 для каждого режима. |
| Worker/PCM/timeline / simultaneous aggregate peaks (owned incl. witness) | 1 400 254 / 8 458 168 / 4 088 984 / 12 568 922 B |
| Worker/PCM/timeline / simultaneous aggregate peaks (requested) | 1 389 518 / 8 411 616 / 4 075 872 / 12 498 346 B |
| Worker/PCM/timeline / aggregate reservation at production peak | 4 194 304 / 8 403 424 / 4 067 296 / 16 665 024 B |
| Disk peak / export pin / fully released | 548 256 / 274 128 / 0 B |
| Capture owned peak / borrowed source peak | 1 948 / 393 912 B |
| Witness RSS / retained | 33 612 KiB / 0 B; allocator overhead вне witness и RSS приложения — UNKNOWN |

**Анализ.** Точное распределение времени — UNKNOWN; основная проверка пришлась на связь принятой конфигурации с Live/Export и сроки владения ресурсами. Повторили Release после исправления промежуточного линкования. Гипотеза «расхождение исчерпывается заголовками witness» не подтвердилась. Для следующего прохода нужны идентифицируемый CI-артефакт, явное правило восстановления D8 и отдельная проверка повторного использования совместимого PCM.
