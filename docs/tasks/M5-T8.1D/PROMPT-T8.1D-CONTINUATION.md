# Prompt для новой сессии — M5-T8.1d (продолжение)

Скопировать в новую сессию целиком. Документ самодостаточен и не требует
предыдущего диалога. Он не заменяет исходное задание и не расширяет его.

## 0. Роль и проект

- Роли: Lead C++/Android Audio Architect, Senior DSP Engineer, Kotlin Software
  Architect, QA Lead.
- Project: MyAndroidDAW. Milestone: M5. Task ID: M5-T8.1d.
- Локальный репозиторий: `~/projects/android-daw`.
- Remote: `mygithub:obuhow/MyAndroidDAW.git` (`github.com/obuhow/MyAndroidDAW`).

## 1. Исходное задание и продолжение — не переписывать

Этот документ — resumable checkpoint для новой сессии, а не новое задание и не
запрос согласования. Он продолжает исходное делегирование и более позднюю
owner-инструкцию, не заменяя и не расширяя их.

Первоначальное делегирование `M5-AUTONOMOUS-COMPLETION` сохранено дословно:
`docs/tasks/M5-T8.1D/ORIGINAL-PROMPT.md`.

Более поздняя owner-инструкция (2026-12-22) фиксирует:

- «T8.1c Keys Routing acceptance acknowledged»; accepted integration base —
  `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6`.
- Продолжить `M5-AUTONOMOUS-COMPLETION` автономно: T8.1d, T8.1e и
  software-verifiable T9 obligations.
- Восстановить полный outstanding scope из repository, specifications,
  decision records и milestone acceptance matrices.
- **Не считать deferred требования выполненными.**
- Консолидировать только реально нерешённые product decisions.
- Следующий major deliverable — software-qualified M5 release candidate с APK
  и owner HIL checklist.
- No main merge, no release publication; `OWNER ACTION REQUIRED: NONE`, если не
  требуется genuine product decision или external dependency.

Для T8.1d обязательны:

- §7 «Internal package C» — полный список scope и утверждённые решения.
- §8 «End-to-end feature completeness» — путь
  spec → persistence → UI → transaction → JNI → native → DSP → Live → Export →
  witness; «A parameter that is merely serialized or displayed is not a
  completed feature».
- §9 «Software Release Qualification» — финальный аудит, parity, resource
  accounting, quota, PDC, stopped-seek, lifecycle, RT review, Mandatory и Full
  Extended CI, APK с digest/signing, owner HIL checklist с разделением
  объективных измерений и субъективного прослушивания.
- §10 «Architectural invariants» — RT-запреты, shared Live/Export path, Policy C
  fallback, stopped-boundary activation, immutable export snapshots, PDC,
  SPSC, atomic publication, requested/effective distinction; лимиты памяти и
  квоты не ослаблять.
- §11 autonomous correction loop, §12 CI-first/Resource Guard, §13 раздельная
  независимая приёмка и интеграция, §14 progress/handoff, §15 отчётность.
- §16 — финальный deliverable.
- Полный Task Metrics Report из конца исходного документа — обязателен, без
  замены компактной таблицей.

Нормативные источники (при конфликте — они, а не этот документ):

- `docs/specs/017-m5-timbral-mirror.md` — VoiceProfile/Register/calibration.
- `docs/specs/021-m5-signal-path-integration.md`.
- `docs/specs/M5-AUTHORED-CONFIGURATION-AMENDMENT.md` — VP-01/03, PR-03,
  preset schema, role-scoped EQ/Sends, factory/migration boundaries.
- `docs/specs/007-channel-eq-master-limiter.md`,
  `docs/specs/008-realtime-fx-ui-persistence.md`,
  `docs/specs/009-send-reverb-bus.md`,
  `docs/specs/014-smart-mixing-integration.md` — EQ/sends, preset portability,
  persistence.
- `docs/tasks/M5-T8.1A/M5-T8.1-DESIGN.md` — §2E VoiceProfile, §3 строка
  `T8.1d — VoiceProfile and Register`, §4.5 preset/EQ/sends.
- `docs/tasks/M5-T8.1A/M5-T8.1-DECISION-RECORD.md` — VP-01, VP-03, PR-03, §3
  VoiceProfile, §4 открытые решения.
- `docs/tasks/M5-T8.1A/STATUS.json` — P08 остаётся открытым для T8.1e.
- `docs/reports/M5-T8.1A-FINAL-ACCEPTANCE.md`,
  `docs/reports/M5-T8.1A-FINAL-R1.md` — историческая приёмка, не переписывать.
- `docs/handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md` — текущий статус и evidence.

## 2. Ветка и база

- Рабочая ветка: `feat/m5-t81d-voice-register`.
- Base: `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6` — accepted integration
  base после приёмки T8.1c Keys Routing.
- Tip на момент подготовки: `7fb8bcc5200eec7389ca11d488728b546979460a`.
- Точный SHA всегда проверять через Git; не доверять этому документу как
  источнику идентичности кандидата.
- `main` и релиз не затрагивать. Force-push, destructive reset, rebase
  принятой истории и merge в `main` запрещены.
- Изменение ASan build recovery живёт отдельно на `fix/asan-build-recovery`
  (`96718c18e81fa7eafbd22f4b88fc50daebe6b6b2`) и не входит в эту ветку; это
  инфраструктурное свидетельство, а не T8.1d evidence и не продвижение ветки.

## 3. Проверенное состояние (факты, не намерения)

| Checkpoint | SHA | Exact-SHA CI |
|---|---|---|
| Internal projection seam | `511b4b740caf2cca7380fa9575bcd53280af6e00` | 50937420193, 5/5 |
| Section policy | `613a39fd63b9d26a21dc401503638323f761d156` | 50941812076, 5/5 |
| Authored band transport | `cb2e6d491d8c925ef5ede63222a8b617ca9807a6` | 50945668383, 5/5 |
| Explicit mode intent | `19cdc396bd0ffdeb2d1b9ccdde4b683b5e113f24` | 50951069783, 5/5 |
| Project-only sections | `7bbb1a044e2b90fc619cb41fcbf47557b33a5e1e` | 50955573494, 5/5 |
| Manual-unspecified | `5b5625757542f8fc726e123539f676988ddf5f28` | 50965214922, 5/5 |
| Authored conversion | `bf9ed1c4cc0f2f24defa1356688577611e9b3d40` | 50968775603, 5/5 |
| Context-owned capture | `fbe2fcf90c1aa03341f6fc8f8a7bfd0e9d906160` | 50975431131, 5/5 |
| Coherent M4/voice capture | `b26ec61b38ade083fa8812cd7cf20ded7fc8b96b` | 50979013299, 5/5 |
| Calibration admission | `38dfc9678f83acdbe104e6cf605006b53cc0bd66` | 50986831466, 5/5 |
| Estimator Auto validity | `7fb8bcc5200eec7389ca11d488728b546979460a` | 50992087843, 5/5 |

Все перечисленные run — mandatory push runs на точном SHA (5/5 jobs). Это не
Full Extended CI; содержимое ZIP-артефактов не скачивалось и не проверялось.

Что реально реализовано (внутренние, host-side, **не production**):

- `VoiceProfileProjection`: stopped-prepared, sample-driven выбор base/Chest/
  Falsetto; Manual сохраняется в вокальной паузе; отсутствующий профиль даёт base
  без подстановки другого.
- Section override имеет приоритет над явным Manual/Auto; `active == null`
  означает unspecified, не Auto.
- Wire v10 передаёт authored bands, mode intent и project-only sections.
- `RegisterEstimator::Mode::ManualUnspecified` — отдельное состояние.
- Non-RT calibration и estimator admission ужесточены: 48 kHz, nonnegative
  строго возрастающие timestamps, одна revision, проверка rate до narrowing,
  сохранение `sourceRevision`; malformed Auto-признаки дают neutral и очищают
  dwell, не становясь валидным нулевым вектором.
- Eligibility/thresholds Spec 017 (≥100 eligible frames, ≥1 s, median/MAD,
  scale floors) не изменялись.

Ограничения этого evidence:

- Production renderer, Auto activation, production Live/Export consumer и
  Compose meter не подключены; projection seam выключен по умолчанию. Portable
  bands, mode intent и project sections проходят transaction codec, но не
  активируют production consumer.
- Full Extended CI не запускался. Содержимое артефактов не скачивалось и не
  валидировалось. Sanitizer/Android/device/HIL по каждому checkpoint
  подтверждаются только через CI, локально не заявляются.
- Ни один immutable acceptance ID не закрыт. T8.1e и software-verifiable T9
  obligations не завершены; этот документ их не закрывает.

## 4. Запрещено в этой сессии

- Подключать projection к production renderer до завершения ownership/
  preparation lifecycle и без соответствующего evidence.
- Включать Auto без валидной калибровки; трактовать `active == null` как Auto.
- Выводить calibration statistics из clip ID или придумывать portable
  calibration policy — это открытое решение владельца.
- Менять eligibility thresholds, формулы median/MAD, численные tolerances,
  resource limits и квоты ради зелёного CI.
- Смешивать M4/M5 конфигурации, вводить automatic hot recovery, менять
  stopped-boundary activation, ослаблять export immutability/PDC/SPSC.
- Заявлять Android, device, HIL, Live/Export или acceptance без evidence.
- Придумывать независимого ревьюера или результат приёмки.
- Создавать M6 payload; менять существующие factory presets или legacy M4
  поведение. Schema/migration/import-export работа должна сохранять их
  неизменными (M5 off при миграции, без M6 payload).

## 5. Авторизованная работа (порядок из handoff)

Полный scope пакета C (§7) этим порядком не сокращается. В дополнение к шагам
ниже T8.1d/T8.1e должны покрыть: VoiceProfile, Auto Register, Calibration,
classification и dwell, section overrides, Manual/Auto profile selection,
profile-dependent processing; preset schema и migration, user preset
persistence, import/export; portable role-scoped M3 EQ/Sends и P08 closure;
requested/effective configuration visibility; approved simple/advanced UI;
authored parameter integration verification. Пункты, не входящие в текущий
T8.1d checkpoint, остаются обязательными для T8.1e/пакета C и не считаются
выполненными по факту отсрочки.

1. Selected-clip calibration и явная Manual/Auto/section policy в authored
   Kotlin state → persistence → native transaction. Калибровка должна быть
   воспроизводимой из выбранного клипа, а не из ID; portable calibration
   statistics policy остаётся решением владельца.
2. Production section consumption и bounded prepared Auto decision events:
   sample-indexed, validity/revision spans, event-memory cap, cold-seek
   reconstruction.
3. Shared M4 ownership для vocal/Keys profile bands: intensity/bypass,
   aligned transitions, отсутствие дублирующей base/profile EQ или send
   обработки.
4. Mirror production feature input, project/bundle identity в observation,
   lifecycle-safe native status transport, JNI decode, Compose meter.
5. Authored production Live и pinned Export witnesses, затем T8.1e.
6. Mandatory и Full Extended CI на одном exact candidate, независимая
   architect/standards/spec приёмка.
7. APK, привязанный к exact release candidate: digest, build identity, signing
   certificate. Owner HIL checklist отдельно от software evidence.

Порядок можно менять только если зависимость блокирует шаг; тогда фиксировать
причину и продолжать независимую работу (исходные §4 и §7).

## 6. Требования к каждому checkpoint

- Одна связная правка; никаких «заодно».
- Сначала воспроизвести дефект regression-тестом (red), затем исправить.
- Локально: strict Release `-Wall -Wextra -Wpedantic -Werror`, focused CTest,
  `clang-format`, `git diff --check`.
- Тяжёлые локальные прогоны — только при разрешённом admission (Resource Guard).
- Commit в feature-ветку и push; exact-SHA CI — на значимых границах, без
  лишних полных прогонов после каждого мелкого коммита (§12).
- Handoff обновлять: SHA, CI run, что проверено, что нет, следующий шаг.
- Различать: implementation defect / test defect / coverage gap /
  infrastructure interruption / evidence unavailable / product decision
  required.

## 7. Приёмка

Immutable acceptance IDs для T8.1d (только ссылки, не новые критерии):
**T8-C01/C03/C07–C09/C11; T73C-C09/C11–C14; T74-C01/C02/C05/C07.**

Все они **NOT CLOSED** на текущем состоянии. Закрытие требует evidence на
exact candidate и отдельной независимой приёмки; unit-тесты этого пакета его не
заменяют. Исторические acceptance reports не переписывать.

## 8. Открытые решения владельца (не изобретать)

- Portable calibration statistics policy (что переносится между проектами).
- Численные factory recipes и M4 bases.
- Profile-specific Bass Follow representation.
- Новые send taps и неоднозначный many-to-one EQ/send mapping.
- Владение shared nonlinear inserts.
- Неоднозначное mixed-clip routing (deferred; не выбирать самому).
- Обработка уже сохранённых неподдерживаемых значений.
- Исключения из slew recovery.

Если решение блокирует шаг — предложить минимальные варианты с тестами,
продолжить остальную работу и явно указать `OWNER ACTION REQUIRED`.

## 9. Definition of done

### T8.1d

T8.1d завершён, когда одновременно выполнено:

- Каждый user-facing voice-параметр (VoiceProfile, Manual/Auto selection,
  section overrides, register classification/dwell, profile-dependent
  processing) проходит §8-путь до слышимого Live и pinned Export с
  не-нейтральными значениями и behavioral witness.
- Calibration воспроизводима из выбранного клипа и authored state; Auto
  недоступен без валидной калибровки. Portable calibration statistics либо
  утверждена владельцем, либо явно ограничена Manual-only import без
  изобретённых statistics.
- Production section/Auto decisions ограничены по памяти, sample-indexed,
  восстанавливаются при stopped-seek и не ломают validity.
- Unavailable profile behavior соответствует VP-01/VP-03: section precedes
  Manual/Auto, unavailable profile использует base bands без подстановки
  другого профиля, Manual не исчезает в паузе вокала.
- Mirror observation и Compose meter работают через lifecycle-safe transport.
- Mandatory 5/5 и Full Extended CI зелёные на одном exact SHA; артефакты
  проверены.
- Независимая приёмка получена; APK и owner HIL checklist подготовлены.

### Пакет C (T8.1d + T8.1e)

Пакет C не завершён, пока дополнительно не выполнены: preset schema и
migration; user preset persistence; import/export; portable role-scoped M3
EQ/Sends и P08 closure; requested/effective configuration visibility; approved
simple/advanced UI; authored parameter integration verification; T8.1e
witnesses (T74-C01–C10) и device acceptance at T9, где применимо.

До выполнения этих условий статус остаётся **PARTIAL / NOT ACCEPTED**.

## 10. Отчётность

- Краткий progress report на границе пакета, без запроса согласований на
  обычных шагах; итоговые отчёты — на русском (исходный §16).
- В конце задачи/пакета — полный **Task Metrics Report** со всеми разделами и
  полями исходного документа. Не заменять его компактной таблицей; недоступные
  значения — `UNKNOWN`, не нули; не выдумывать длительность, токены и
  стоимость; credentials/секреты не включать.
- Для каждого технического решения: решение, причина, ссылка на spec,
  evidence, последствия.
- Явно перечислять, что осталось deferred/blocked/unverified; не считать
  deferred выполненным.
- Консолидировать owner questions; не отправлять их по одной.
- Если действий владельца не требуется: `OWNER ACTION REQUIRED: NONE`.
