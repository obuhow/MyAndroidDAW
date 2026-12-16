# M5-AUTONOMOUS-01 — контрольная точка 2026-12-16

**Решение: NO-GO для интеграции.** Независимые проверки исходников T7.4-R1 и T8-R1 нашли незакрытые критерии. Точечные исправления опубликованы на исходных feature-ветках; их локальная проверка — SELF-VERIFIED. Статусы GitHub Actions проверены отдельно через REST по точному `head_sha`. Ни один из исправленных кандидатов не получил независимую приёмку.

## Этапы и CI

| Этап | Точный SHA | Evidence и решение |
|---|---|---|
| A: T7.4-R1, исходный | `8830030d54178be8edd378ef6291fde9bcd9e461` | [Mandatory 5/5](https://github.com/obuhow/MyAndroidDAW/actions/runs/49745314404), [Full extended 6/6](https://github.com/obuhow/MyAndroidDAW/actions/runs/49745314385). Независимый аудит: HOLD. |
| A: коррекция | `1beee25c0a76689a6a3496d0e9861b88195f0f59` | [Mandatory 5/5](https://github.com/obuhow/MyAndroidDAW/actions/runs/49760605756), [Full extended 6/6](https://github.com/obuhow/MyAndroidDAW/actions/runs/49760605942). Пять и тридцать минут storage, preparation memory и aggregate report — успешные шаги. Исправление утечки дисковой квоты при неудачном удалении и независимая формула для Tremolo; HOLD сохраняется. |
| B: T8-R1, исходный | `5b3e9a097735a1c261afc259f06258213855ecce` | [Mandatory 5/5](https://github.com/obuhow/MyAndroidDAW/actions/runs/49751387394). Независимый аудит: NO-GO. |
| B: коррекция | `112616d60da40bb11f7fb2235e4dae398b445c14` | [Mandatory](https://github.com/obuhow/MyAndroidDAW/actions/runs/49774885103) на момент записи: clang-format PASS, остальные четыре задания выполняются. 53 host-теста PASS; D8 и проверка реального восстановления после отказа rollback открыты. |
| C: combined | — | BLOCKED на приёмке A/B. Remote `feat/m5-adaptive-acoustics` на `0f658a858e58537a32932a4af9256429acae314c`; remote `main` на `8e4b0454335d7c4005952a02d694ab482914a09b`. |
| D: нормативное уточнение | `45ec654f77835dd3f26263672a6c3a2d6644b842` | [Mandatory 5/5](https://github.com/obuhow/MyAndroidDAW/actions/runs/49758762783). [Поправка](../specs/M5-AUTHORED-CONFIGURATION-AMENDMENT.md) связывает решения владельца с требованиями и свидетелями. Открытые значения из DESIGN не утверждены этой поправкой. |
| E: T8.1a, входные документы | `cfa24b375f135255f5de9f08e4da24ec9ef981bb` | [Mandatory 5/5](https://github.com/obuhow/MyAndroidDAW/actions/runs/49742059705); заданные SHA-256 документов совпали. Реализация BLOCKED до принятого combined base. |
| F: T8.1b | — | BLOCKED до принятой T8.1a. Конфликт slew 40 центов/с и исходного 400 мс witness нельзя разрешать ослаблением критерия или новым исключением без решения владельца. |

## Матрица приёмки

Статусы ниже сохраняют исходные ID. PASS с оговоркой означает проверенный объём, а не приёмку этапа.

| T7.4 | Результат |
|---|---|
| T74-C01 | PARTIAL — текущий witness обходит production capture/worker; одновременная ownership/reservation в 234 881 024 байтах не доказана. |
| T74-C02 | PARTIAL — admission границы 128/64/32 МиБ проверены синтетически; классификация prefetch в измерении и admission расходится. |
| T74-C03 | PARTIAL — границы 1 ГиБ и pin test покрыты; cleanup при ошибке исправлен, длительный witness использует отдельную квоту. |
| T74-C04 | FAIL — ошибка удаления больше не снимает заряд преждевременно; экспортный pin всё ещё удерживает worker и несвязанные resident-резервы поколения. |
| T74-C05 | PARTIAL — fixture Live/Export проходит, но не доказывает вклад harmonic return при фактическом возбуждении; нужна привязка допуска к порядку вычислений. |
| T74-C06 | PASS в проверенных host-сценариях — отсутствующий, усечённый и некорректный wet cache: полный Policy C bitwise равен экспорту M4. |
| T74-C07 | PARTIAL — off-hop Tremolo теперь сравнивается с аналитическим законом; холодный seek с возбуждённым harmonic return остаётся открытым. Утверждение аудита об отсутствии `reverbDelay_.reset()` опровергнуто исходником `8830030`. |
| T74-C08 | PASS в проверенных host-сценариях — сбои подготовки/cache, отсутствие hot recovery, восстановление на stopped boundary. |
| T74-C09 | PARTIAL — обязательные длительные шаги на точном SHA прошли; 1:1 сверки production ownership/reservation нет, содержимое архивов недоступно. |
| T74-C10 | PASS по mandatory CI на точном SHA. |

| T8 | Результат |
|---|---|
| T8-C01 | PARTIAL — Ghost defaults/ranges покрыты, полный v5 payload открыт. |
| T8-C02 | PASS, host — исходные v4 fixtures с M5 off. |
| T8-C03 | PARTIAL — последовательность Clear/Open на успешной записи покрыта; failure записи и authored activation при Open открыты. |
| T8-C04 | PARTIAL — rewrite включает pending tempo/gesture baseline; совместная native acknowledgement остаётся открытой. |
| T8-C05 | FAIL — удаление применённого пресета остаётся недоступным. |
| T8-C06 | PARTIAL — host JSON transfer проверен, role-scoped EQ/Sends и SAF открыты. |
| T8-C07 | FAIL — нет атомарного M4+M5 commit и сквозного native consumer parity. |
| T8-C08 | PARTIAL — saved/accepted/effective различимы, нет per-module/register evidence. |
| T8-C09 | BLOCKED — effective controls, calibration/register и устройства. |
| T8-C10 | PARTIAL — host M4/v4 и bypass покрыты; combined/device verification отсутствует. |
| T8-C11 | PARTIAL — Stop против suspended Play и Clear/Open проверены host-тестами; Android gesture, реальный repair, combined и HIL открыты. |

**Дельта D1–D8:** D1/D4 — исправлены удерживаемые baselines; D2 — упорядочены успешная запись Clear/Open и смена поколения для жестов, repair после отказа rollback открыт; D3 — ограничения JNI v1 и невозможность восстановить прежний Ready bundle сохраняются; D5 — Stop отзывает оба пути Play, тест с барьером проверяет восстановление, чтение/воспроизведение WAV на Android не проверялось; D6 — повторный Apply без изменений остаётся no-op; D7 — ET по умолчанию и сохранение legacy без скрытой миграции; D8 — inactive tombstone покрыт, active delete не закрыт.

## Task Metrics Report (XL)

| Этап | Измерено в этой сессии | UNKNOWN / ограничение |
|---|---|---|
| A | 2 CI workflow для коррекции, 11/11 jobs; 10 lightweight QA tests и storage regression PASS; cleanup witness RED на `8830030` → GREEN с исправлением. | Exact-SHA peak RSS, ownership/reservation bytes и численные ошибки Live/Export. Локальные архивы `60c5a1d` — исторические. |
| B | 53 целевых JVM-теста PASS, включая Play/Stop и Clear/Open. | Полный JVM count для новой коррекции, APK/runtime/HIL outcome. 236 тестов из прежнего handoff — заявленная историческая цифра. |
| C | 0 combined кандидатов. | Combined regression matrix. |
| D | 3 файла нормативной поправки, 5/5 CI. | Измеренный эффект DSP: документация его не устанавливает. |
| E/F | 0 implementation commits; 5/5 CI на документации T8.1a. | JNI, consumer, numerical и device witnesses. |
| Итого | 3 опубликованные feature-ветки с изменениями, 2 независимых аудита исходных кандидатов, 0 независимых приёмок. | CPU/RSS сессии, расход токенов/стоимость, полные суммы native/JVM tests и покрытие — UNKNOWN. |

REST вернул HTTP 403 для raw logs и HTTP 401 для ZIP артефактов при анонимном доступе. Проверены метаданные, включая `verification-report` 16985432032, `witness-metrics` 16984926638 и `m5-t7.4-numerical-evidence` 16981541447; содержимое этих архивов не проверено. Отдельно: значимых ошибок LLM-провайдера не зафиксировано. Resource Guard: 1 736/2 047 МиБ swap (84,8%) при последней проверке, поэтому тяжёлые локальные сборки и длительные witnesses не запускались. Неотслеживаемый файл владельца в T8 не трогали.

## Следующая verification/implementation сессия

1. Повторно запросить mandatory CI `112616d` по точному SHA; получить результаты артефактов через авторизованный доступ, если он доступен.
2. Для T7.4 привязать заряды RAM к фактическим владельцам с освобождением временного заряда на барьере, сверить категории и байты production capture/worker/export pin, добавить возбуждённый harmonic witness на off-hop seek. Проверить exact-SHA mandatory + full extended.
3. Для T8 закрыть D8 для поддерживаемого JNI v1 пути: единая операция редактора, отказ очистки/rename, reopen/restart и история; проверить реальный repair после отказа rollback и Android gesture. Не обходить ограничение совместного M4/M5 commit. Запросить повторную независимую проверку обоих кандидатов.
4. Только после приёмки A/B создать combined candidate, восстановить provenance T8.1a, выполнить обязательную и full extended CI и повторить регрессионную матрицу. Продвижение `feat/m5-adaptive-acoustics` возможно после приёмки combined SHA и проверки ancestry и remote refs. Затем открыть T8.1a; T8.1b — условно по решению и свидетельствам.
