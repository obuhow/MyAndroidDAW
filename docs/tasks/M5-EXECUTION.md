# M5 — журнал выполнения и приёмки

## M5-FINAL-COMPLETION — активная очередь

Проверено 2026-12-24: опубликованный source checkpoint ветки
`feat/m5-final-rc-candidate` — `23aa5a1bc2c02d103fc59330edf2722b7a1b72c9`,
tree `b52eecef4113e217b53f308c158383dca480288c`. Принятый удалённый integration
ref `feat/m5-adaptive-acoustics` на `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6`
(предок кандидата, CI `50920213287` 5/5). Локальная integration-ветка
отстаёт от remote. Существующие изменения AGENTS, handoff и журнала сохранены.
Исходный текст этого журнала совпал с durable worktree
`/tmp/opencode/android-daw-m5-execution-record`; дальнейшие записи в текущей
копии, отдельный журнал не создаётся.

| Задача | Статус | Зависимости | Кандидат / принятый SHA | Свидетельство, остаток и следующее действие |
|---|---|---|---|---|
| M5-F01 State Recovery | ACCEPTED | — | `aa50416` (восстановленный checkpoint) / `3fe6388` (integration) | Remote и ancestry проверены. Mandatory `51280384140` 5/5; Full Extended `51280453337` 6/6, отчёт совпадает с SHA/tree: 864/864, 17/17 numerical, `missing_evidence=[]`, PASS. Исторический APK artifact `17639977137`; локальный APK от 21 декабря не аттестован. GitHub public API доступен, независимые reviewer contexts запущены. |
| M5-F02 T8.1d Foundation | ACCEPTED | F01 | `23aa5a1` / — | Chest→base: 494 битовых расхождения ранее, 0 после; RT 0/0. Production Vocal-send delta и complete-M4 gap fallback прошли focused Release; Full Extended exact-SHA PASS. Физический HIL остаётся F10. |
| M5-F03 Production Auto | ACCEPTED | F01; F02 GO для интеграции | `23aa5a1` / — | Host test и обе Android-калибровки на предыдущем аттестованном APK прошли; effective Live Auto и побитный cold Export подтверждены. Exact-SHA software gate PASS; owner attestation текущего APK остаётся F09. |
| M5-F04 P08 | IN_VERIFICATION | F03 | `23aa5a1` / — | Source GO на `11fb371`; на предыдущем APK прошли P08/custom/fallback, Undo/Redo, SAF cancel/invalid/save и отказ провайдера на чтении. Физическое Oboe contention относится к HIL. |
| M5-F05 T8.1e | ACCEPTED | F03, F04 | `23aa5a1` / — | Source delta закрывает Mirror/Resonator production transaction, snapshot identity, invalid-admission и 10 independent Live/Export A/B; 23/23 `Authored*` inventory. Full Extended exact-SHA PASS: 894/894 primary and 17/17 numerical. |
| M5-F06 Deferred Scope | ACCEPTED | F05 | рабочая реализация / — | Владелец утвердил четыре v5 factory recipes, их M4 bases и authored fields; project-local Auto calibration остаётся непереносимой. Оставшийся deferred scope явно не входит в этот acceptance. |
| M5-F07 Final Integration | NOT_AUTHORIZED | F02–F06 | — / — | Проверка объединённого кандидата идёт на feature-ветке; продвижение integration требует отдельного GO. |
| M5-F08 T9 Software Qualification | ACCEPTED | F02–F06 | `23aa5a1` (feature) / — | Mandatory `51584265910` PASS 5/5; Full Extended `51584352320` PASS 6/6. Aggregate `final_automated_verdict=PASS`, `missing_evidence=[]`, 894/894 tests, 17/17 numerical, sanitizers/leak detection/storage/preparation PASS. [RC qualification report](../reports/M5-RC-QUALIFICATION.md). |
| M5-F09 RC and HIL Package | PENDING | F08 | `23aa5a1` / — | [Русский протокол HIL](../HIL_CHECKLIST.md#7-m5-adaptive-acoustics--hil-протокол-для-rc) подготовлен; APK owner attestation follows terminal software qualification. |
| M5-F10 Device HIL | OWNER_REQUIRED | F09 | — / — | Xiaomi Pad 7 + Scarlett Solo 3rd Gen. |
| M5-F11 Release Authorization | OWNER_REQUIRED | F10 | — / — | Отдельное решение владельца. |

### Предыдущий software checkpoint `0288455`

- SHA `0288455c12f1cdf5f5b67eb41f0b8ab846675571`, tree
  `b536e6b57aff66640a12ac5de09fe70df4e50d0d`. Source-only commit опубликован.
- `ProfileToBaseAcrossGapMatchesLiveAndPinnedExport`: базовый Dynamic EQ
  сохранял состояние, но его хвост отбрасывался на тихом блоке. Это давало
  494 битовых расхождения на 6 144 PCM-значениях при Live 128 / Export 257.
  Исправленный M5 сохраняет хвост в blend и восстанавливает сухой сигнал
  для M4. После исправления 0 расхождений, PDC 47 сэмплов; 0 C++ allocations
  и frees на четырёх блоках разрыва. Локально `-Werror` и 78/78 focused.
  Red/green XML и логи сохранены под полным SHA `0288455`.
- [Mandatory 51500727379](https://github.com/obuhow/MyAndroidDAW/actions/runs/51500727379)
  PASS 5/5: strict Release и оба sanitizer jobs по 881/881, Kotlin 271/271.
  APK `17733201916`: подпись, ZIP digest и ELF64 обеих ABI проверены,
  [аттестация APK](../reports/M5-RC-QUALIFICATION.md#ci-и-apk-кандидата-0288455).
- [Full Extended 51500729496](https://github.com/obuhow/MyAndroidDAW/actions/runs/51500729496)
  (`full`, `both`) PASS 6/6: Release и оба sanitizer jobs по 881/881,
  numerical 17/17, leak detection PASS, `missing_evidence=[]`. Сверены
  SHA/tree и digest пяти артефактов, включая report `17738201966`.
  Storage 5/30 минут и preparation memory — PASS; production retained 0.
- APK `0288455` на AVD: EQ/send/explicit zero, custom range, холодное
  восстановление, явный M4 fallback, Undo/Redo, SAF cancel/invalid/save
  и отказ провайдера на чтении проверены. Обе калибровки Auto сохранились,
  Live подтвердил effective Auto, Export до/после холодного запуска
  совпал побитно. Хеши 222 файлов сверены.
  [Android evidence](../reports/M5-RC-QUALIFICATION.md#android-0288455).

### Исторический checkpoint `11fb371`

- SHA `11fb3719179d2cacfbac15773e590ddf9a53ed26`, tree
  `137baa74e8731a8aaf2a48cf41f960b4f21ac338`; feature branch,
  [Mandatory 51496245785](https://github.com/obuhow/MyAndroidDAW/actions/runs/51496245785),
  [Full Extended 51496249320](https://github.com/obuhow/MyAndroidDAW/actions/runs/51496249320)
  (`full`, `both`). Пакет:
  `~/projects/ci-evidence/m5-final/11fb3719179d2cacfbac15773e590ddf9a53ed26/`.
- На `4006f30` компонентный witness дал 24/24 теста; независимый обзор
  оставил F02 NO-GO из-за отсутствия общего production witness gap/replay.
  Новый тест на исходном движке дал peak error `0,166954` (допуск
  `2e-6`), 554 битовых расхождения. Live исключал дорожку с профилем в
  пустых блоках, а SignalPath отбрасывал выход её EQ по пику всего блока.
- `11fb371` подаёт нулевые блоки в активный профильный insert и выводит его
  фильтровый хвост на общей шкале Live/Export. В production witness
  профиль меняется в разрыве, аудио возвращается вторым клипом, оба пути
  повторены с ненулевого seek. Diff/clang-format PASS, strict focused
  host 41/41, включая calibrated Auto, M4 silence threshold и RT allocation
  probe. В XML: 12 194 сравниваемых PCM-значения, 0 побитовых расхождений,
  разница от замены только выбранных полос на reentry — 0,145433.
- Повторный независимый обзор: F02 scoped source GO, F03 focused host GO,
  F04 source GO сохранён. Отдельно открыты neutral/base Dynamic EQ переход,
  профильный Vocal send и scoped RT свидетель для новой ветви пустого блока.
  Окна Live/Export совпали побитно; допуск witness оставлен `2e-6`.
- Mandatory завершён PASS 5/5: format, strict Release `-Werror`,
  ASan/UBSan и TSan (по 880/880), Android APK/Kotlin. ASan/UBSan
  stopped boundary — 1/1 отдельно.
  Kotlin JUnit `17729949883`: 271/271, 31 suite; digest проверен. APK
  `17731217236`: ZIP digest, подпись, ELF64 для двух ABI и build SHA
  проверены; [аттестация APK](../reports/M5-RC-QUALIFICATION.md#исторический-android-11fb371).
- Android P08 на этом APK: EQ −9,868 дБ на 440 Гц; send `0,65` добавил
  23 320 кадров хвоста. Явный ноль, ограниченный custom range, cold restore
  и Undo дали те же WAV, что EQ без send. Redo вернул WAV с хвостом.
  При недоступном cache WAV сохранён только после явного выбора M4
  (`Missing`, configuration `3`). XML, JSON, WAV и хеши — в `android-p08/`.
- SAF: import/export отменяются, malformed JSON отклоняется, валидный
  JSON сохранён; данные проекта идентичны без `updatedAt`. Android Auto:
  две проектные калибровки через UI, effective Auto после холодного запуска,
  два одинаковых 5-секундных M5 Export. Полосы профилей в fixture пусты.

### Проверенный checkpoint `ff13576`

- [Mandatory 51389935203](https://github.com/obuhow/MyAndroidDAW/actions/runs/51389935203)
  и [Full Extended 51389939411](https://github.com/obuhow/MyAndroidDAW/actions/runs/51389939411)
  (`profile=full`, `sanitizer_profile=both`) завершились PASS (5/5 и 6/6)
  на точном SHA. Extended: 878/878 core-dsp, 17/17 numerical, ASan/UBSan/TSan,
  leaks и оба storage witness PASS; Mandatory: 271/271 Kotlin.
  Receipts, XML/логи, provenance и Android fixtures:
  `~/projects/ci-evidence/m5-final/ff13576f7b31694085cbf8fccf68377fa11dd749/`.
- Stop и take bookkeeping сериализованы отдельно от send и M5 pump.
  Stop, Play, Record и Seek выполняют длительные native вызовы вне UI-монитора.
  `StopSupersedesKeysSendDuringDeviceStart` подтверждает, что explicit Stop
  отменяет уже начатый provisional restart после правки Keys send.
- Export продолжает ждать в пределах срока при утрате Ready между проверкой
  и захватом. Native результат отдельно отмечает возможность M4 при
  недоступном или повреждённом M5 backing; ошибки source/worker не дают
  такой возможности. Проверки сохранения прежнего WAV при ошибке остаются.
- Focused C++20 `-O1 -DNDEBUG -Werror`: 220/220 (16,128 с), Kotlin 32/32,
  strict syntax JNI/AudioEngine/OfflineMixdown arm64-v8a и x86_64, format/diff
  PASS. Независимый обзор: F04 source GO; F02 NO-GO по production witness.
- Android 15 на APK из artifact `17687900389`: SAF P08, EQ −9,868 дБ,
  send дал хвост в 23 320 кадров, явный нулевой send вернул EQ PCM побитно.
  Custom 1–3 ограничен 144 000 кадрами, M5. Cold restore дал Active M5,
  базовый Voice Status и побитно совпадающий Export. При недоступном cache
  пользователь получил отдельный выбор M4, WAV появился лишь после выбора
  (Missing, configuration 3). Артефакты в `android-p08-final/`.

### Исторический checkpoint `21b59e5`

- [Mandatory 51387297821](https://github.com/obuhow/MyAndroidDAW/actions/runs/51387297821)
  и [Full Extended 51387306501](https://github.com/obuhow/MyAndroidDAW/actions/runs/51387306501)
  (`profile=full`, `sanitizer_profile=both`) зарегистрированы на точном SHA.
  Receipts, XML/логи и fixtures:
  `~/projects/ci-evidence/m5-final/21b59e57f42e44995e780f07e6596c060b09c486/`.
- Export ожидает активную подготовку до 5 с без удержания project/Java locks,
  предлагает Retry M5 или явный M4 для соответствующего отказа. M4 указывает
  ревизию захваченной конфигурации; ошибки источника и занятость worker не
  приводят к предложению fallback. Stop освобождает общий монитор перед JNI.
- Focused C++20 `-O1 -DNDEBUG -Werror`: 219/219 (17,829 с), Kotlin 28/28,
  strict syntax AudioEngine/JNI arm64-v8a и x86_64, format/diff PASS.
  Бинарник переиспользует незатронутые DSP/GTest объекты.
- Повторные независимые обзоры: standards NO-GO (Stop/Record ждали send
  до публикации competing intent; Play/Record и завершение take удерживали
  общий монитор при I/O); spec NO-GO (потеря Ready между наблюдением и
  capture завершала ожидание раньше срока; утрата backing файла не
  предлагала M4). Стабильный ID M4 и отсутствие fallback для общих
  ошибок подтверждены.

### Исторический checkpoint `844d210`

- [Mandatory 51383619573](https://github.com/obuhow/MyAndroidDAW/actions/runs/51383619573)
  и [Full Extended 51383625005](https://github.com/obuhow/MyAndroidDAW/actions/runs/51383625005)
  (`profile=full`, `sanitizer_profile=both`) привязаны к exact SHA. Receipts,
  локальные XML/логи, provenance и Android fixtures:
  `~/projects/ci-evidence/m5-final/844d2109d64a57390993326f72c0334e748ce06d/`.
  При обновлении receipts 24 декабря оба workflow ещё выполнялись: Mandatory
  ждал ASan/UBSan; Full Extended — Storage Witness и aggregate report.
- `OfflineMixdownTest.M5PdcKeepsBothRangeBoundaryImpulses`: RED на `9172f96`
  для конца за границей проекта; GREEN на `844d210`. Проверка покрытия применена
  к фактическому диапазону. Export M4 сохраняет requested M5, причину,
  идентификатор неизменяемого M4 style capture; M5 bundle ID отсутствует.
  Отказ удержать snapshot отличается от отсутствия Ready.
- Focused C++20 `-O1 -DNDEBUG -Werror`: 219/219 (16,985 с) с переиспользованием
  незатронутых объектов; JNI strict syntax arm64-v8a/x86_64 PASS,
  Kotlin 28/28, format/diff PASS.
- Spec NO-GO: ID был токеном захвата, не ревизией; Export не ожидал Ready
  и предлагал M4 даже при generic `Unavailable`. Standards NO-GO: Stop
  удерживал `engineLock` при ожидании native stream operation.
- Exact APK Mandatory artifact `17684881703`, обе ABI, SHA‑256 APK
  `f4af2dd958e8f2f1cad024a4173238d9676fb1f7334604bdd5f731f741fb392b`.
  AVD Android 15: SAF import baseline/EQ/send/zero; четыре WAV через M5.
  Изолированное изменение EQ: −9,868 дБ на 440 Гц. Send 0,65: max abs delta
  0,000768676, хвост 23 320 кадров (stereo RMS 0,000669565). Explicit zero
  PCM совпал с EQ побитно. После перезапуска сохранённый проект открылся;
  M5 custom 1–3 экспортировал ровно 144 000 кадров. При временно недоступном
  cache явный M4 экспортировал WAV; UI указал requested M5 / M4 / Missing.
  При следующем Play на открытом проекте панель показала `M5 активен`
  с PDC 59 отсчётов. XML, JSON, WAV, сравнение и проверенные хеши
  `p08-evidence-sha256.txt` сохранены в `android-smoke/`. Это свидетельство
  относится только к `844d210`.

### Исторический checkpoint `9172f96`

- [Mandatory 51375397439](https://github.com/obuhow/MyAndroidDAW/actions/runs/51375397439)
  и [Full Extended 51375426130](https://github.com/obuhow/MyAndroidDAW/actions/runs/51375426130)
  (`profile=full`, `sanitizer_profile=both`): `head_sha` совпадает с checkpoint;
  Mandatory 5/5, Extended 6/6. Evidence:
  `~/projects/ci-evidence/m5-final/9172f9645b5152681c96056b327f3401f8d9de87/`.
- Диагностический RED на `7724a66`: повторная подача после send на Generic
  меняла request ID и новый ID уходил в Ready на Stop. Focused GREEN на
  `9172f96`: 179/179 host (16,535 с), Kotlin 28/28. Строгие флаги C++20,
  повторно использованы ранее собранные DSP/GTest объекты. Format/diff PASS.
- Send проходит вне общего Java-монитора; публикация pump синхронизирована
  с правкой. При Deferred панель одновременно показывает эффективный M5 и
  отложенную подготовку. Если requested M5 недоступен при захвате Export,
  пользователь может явно выбрать M4; успешный результат показывает путь DSP.
  Spec review: scoped GO для Live/Deferred, NO-GO для Export — проверка
  необрезанного диапазона и недостаточная provenance M4 fallback.
  Standards reviewer прервался на ошибке транспорта инструмента.

### Исторический checkpoint `7724a66`

- [Mandatory 51373803333](https://github.com/obuhow/MyAndroidDAW/actions/runs/51373803333)
  и [Full Extended 51373824727](https://github.com/obuhow/MyAndroidDAW/actions/runs/51373824727)
  привязаны к `7724a6663287eae288d5e333f8bc23b76b92cadd`. Mandatory 5/5;
  Extended отменён. Исходные receipts и focused logs сохранены под SHA.
- Независимый обзор подтвердил сохранение совместимого Active и выявил
  неверное сообщение Deferred, повторный ID при нерелевантном send и
  отказ Export без явного fallback. Standards: IO-путь Mixer send ещё
  удерживал `engineLock` через JNI.

### Исторический checkpoint `671b3d7`

- [Mandatory 51366450774](https://github.com/obuhow/MyAndroidDAW/actions/runs/51366450774)
  и [Full Extended 51366467188](https://github.com/obuhow/MyAndroidDAW/actions/runs/51366467188)
  (`profile=full`, `sanitizer_profile=both`): Mandatory 5/5, ASan/UBSan 876/876;
  Full Extended 6/6, report artifact `17679663735`: exact SHA/tree, 876/876,
  numerical 17/17, sanitizer PASS, `missing_evidence=[]`. Receipts,
  focused log/XML и provenance:
  `~/projects/ci-evidence/m5-final/671b3d73a995d33ae9b8803f496a5c16ce210d3b/`.
- Точечный send идёт через Studio → JNI; повторный submit при Keys Tail
  disabled или reverb Off сохраняет Ready/Active. Capture и edit predicate
  учитывают границы `[start, end)`. Исправлен срок жизни заимствованного
  project ID в тестах. Focused C++20 `-O1 -DNDEBUG -Werror`: 161/161 (15,525 с),
  с переиспользованием объектов. Format/diff PASS. Независимый обзор запрошен.
- APK artifact `17675753397`, SHA-256
  `ca3476f42c447186eeb4e5a6be3ad3b06b92a5bd0384ec60c32b4a08adc24896`:
  AVD Android 15, SAF EQ/send/zero, Live после EQ, четыре WAV, reopen с
  EQ −10 дБ на 440 Гц и send 0 на Keys 9. WAV send 0,65 — max abs delta
  0,000768676 в общем окне и 23 320 дополнительных кадров; zero побитно равен
  EQ. Сравнение с чистым baseline дало −5,221 дБ на 440 Гц; baseline имеет
  другой набор эффектов, поэтому оно не изолирует вклад EQ. UI XML, WAV,
  project JSON и хеши сохранены в `android-smoke/`.

### Исторический кандидат `5dcb066`

- [Mandatory 51349061065](https://github.com/obuhow/MyAndroidDAW/actions/runs/51349061065)
  и [Full Extended 51349200275](https://github.com/obuhow/MyAndroidDAW/actions/runs/51349200275)
  (`full`, `both`) привязаны к полному SHA через Actions API.
  Оба завершились FAIL: в Mandatory Release, format, Android и TSan PASS,
  ASan/UBSan FAIL; в Extended ASan/UBSan и Aggregate FAIL, остальные 4 jobs PASS.
- APK artifact `17669269202` аттестован для `5dcb066`: `com.daw`
  0.4.1-m4 (3), Target SDK 35, ELF64 arm64-v8a/x86_64, SHA-256 APK
  `685ce76969515e5f5b56c0ee10a2473667b5a99e7b4c4c58c8adb9e9cfe5c8b8`,
  SHA-256 сертификата
  `11bc341bbb3ca25b171fb7324c043a7dacae26752a02021de4eae845587d5c73`.
  Kotlin XML `17668488834`: 270/270, 31 suite. `apk-attestation.txt`
  содержит также SHA-256 ZIP и встроенный `BuildConfig`. Это APK
  проверяемого checkpoint, не квалифицированный RC.
  Оба независимых обзора завершены на `5dcb066`: scoped source GO для
  исправлений F02, Off/detector и учёта памяти, production F04 NO-GO.
- Standards: callbacks сохраняют bounded scratch; временный тег KeysTail
  не включает хранение Export. При выключенном Keys Tail `identity.tail`
  всё ещё зависит от `keysSendInput`/`wetInserts`, хотя прямая правка
  сохраняет preparation revision. Pump повторяет submit при изменении
  project settings revision, новый identity не coalesce. В controlled
  subrange edit-предикат проверяет наличие клипа, а capture — пересечение
  диапазона; вне диапазона возможна избыточная инвалидация.
- Spec: срез исправлений даёт нули в EQ на пустом Live-блоке, допускает
  Off без Keys и изолирует Smart detector. Обычный Android Mixer проходит
  через `StudioApp.updateTrack` → `StudioSession.updateTrackMix` →
  `beginM5ResourceUpdate`, который останавливает Active и отзывает Ready
  даже для нерелевантного send. Native direct tests не покрывают этот путь.
  Регрессии должны также покрыть фактический render Off без Keys,
  re-entry после gap и сохранение поколения после повторной подачи
  запроса, а не только сразу после setter.
- Локально: **156/156** (строгие флаги C++20, часть объектов
  переиспользована), format и diff PASS. `ChannelEqRunsThroughEmptyLiveBlocks`
  на 128/257 кадрах: M4 и M5, max abs 0, 0 битовых расхождений в общем окне.
- Учёт памяти: RED `export retains Live allocations` на `df4cbf4`,
  `SHORT_PASS` на `5dcb066`. Категория `KeysTail` теперь охватывает временные
  расходы `renderContinuous`, а не дисковый backing и pass-local reader.
  В локальном `full-2s`: 4 996 B метаданных остались доступны Export, 0 B
  live pool/prefetch и 0 B live reservation. Полный Storage Witness остаётся
  обязательным. Логи, XML, SHA/tree и receipts:
  `~/projects/ci-evidence/m5-final/5dcb06624e12ff3cdd59c24767b3788fafda08a7/`.
- Android 15/API 35, `emulator-5570`: fixture с дорожками Vocal 4, Bass 7,
  Keys 9, SAF import EQ/send/zero, role apply и четыре WAV Export.
  EQ на 440 Гц: −9,868 дБ к baseline; send 0,65: max abs delta 0,000768676
  в общем окне и 23 320 кадров дополнительного хвоста; явный ноль вернул
  побитно тот же PCM, а отсутствующий EQ в zero сохранил Keys EQ.
  M5 Active при запуске Play для EQ (`PDC=59`); WAV/JSON/UI XML и хеши в
  `android-smoke/`. Эти результаты относятся только к `5dcb066`.

### Независимые standards/spec review `537257a`

- F02: `PreparationPcm::readForRender` непрерывно продвигает EQ на нулях
  между клипами; Live пропускает дорожку при отсутствии overlap. Нужен null
  против существующего tap на разрыве и после возобновления. Прямой setter EQ
  также инвалидирует готовый bundle и сбрасывает reusable backings даже для
  нерелевантной дорожки; Spec 021 §7 требует затрагивать только зависимые узлы.
- F02, standards: cursor и фильтры принадлежат общему захваченному
  `PreparationPcm`, хотя контракт `M5PreparationPcmSource` описывает
  immutable source. После частичного render failure/cancel повторный проход
  того же запроса отклоняет чтение с начала диапазона. Повтор постановки в
  очередь до первого чтения не затронут. Нужен отдельный cursor/EQ на проход
  и проверка повторного запуска после частичного чтения.
- F03: source GO. Exact-SHA runtime должен покрыть calibrated/unavailable Auto,
  paused Manual, stopped seek и fallback; прежний SHA не заменяет результаты.
- F04/P08: optional mapping однозначен и различает absent/zero. Production
  preparation всё ещё подставляет Stereo независимо от effective reverb mode;
  prepared wet слышен при Off. Spec 020 §§36–43 требует Off без новой
  генерации, взаимоисключающие Stereo/Smart и Vocal только в Smart detector.
  Отдельно требуется связное Android свидетельство переноса.
- Standards review не обнаружил новых аллокаций, блокировок, I/O или JNI
  в callback. Свидетельство fallback проверяет отдельные активации; ещё
  нужен случай потери ресурса после нескольких Ready-блоков одной активации.

### Независимый обзор и CI `df4cbf4`

- Mandatory [51346760412](https://github.com/obuhow/MyAndroidDAW/actions/runs/51346760412)
  и Full Extended [51346845682](https://github.com/obuhow/MyAndroidDAW/actions/runs/51346845682)
  (`full`/`both`) завершились terminal FAIL. Mandatory: 4/5, включая TSan
  PASS, ASan/UBSan FAIL. Extended: 3/6 (resolve, Strict Release и TSan
  PASS; ASan/UBSan, Storage Witness и Aggregate FAIL). В отчёте
  `17670770569` `missing_evidence=[witness-30min-metrics, memory-evidence]`.
- ASan в обоих прогонах: `stack-use-after-scope` в
  `EqEditsOnSilentKeysKeepPreparedBackings` и
  `PreparedKeysWetFollowsEffectiveModeAndRetainsOldPins`. `authoredRequest`
  возвращал `string_view` в поле `projectId` временного `M5ProjectContext`.
  На `5dcb066` эта конструкция ещё есть в трёх fixtures. Рабочая копия уже
  хранит контекст до использования request, helper отвергает rvalue;
  strict `-fsyntax-only -Werror` и diff/format PASS. ASan исправления пока
  не проверен, evidence сохранён в `mandatory-asan/` и `asan-logs/` для `df4cbf4`.
- Full Extended Release artifact `17668404877` привязан к SHA/tree:
  872/872 CTest и 17/17 numerical. В `witness-metrics` (`17668049048`)
  5-minute storage отработал, memory witness снова упал в `full_preparation`
  с `export retains Live allocations`; 30-minute storage этим артефактом
  не подтверждён.
- Исторические Android артефакты сверены: JUnit `17667807733` — 270/270,
  31 suite; APK `17667298787` — SHA-256
  `9f8a32aca18169b244d2e04d2a834a668225df086278dc74c481385944608757`.
  Сверены run/SHA, `BuildConfig`, `com.daw` 0.4.1-m4 (3), обе ELF64 ABI
  и debug-сертификат. Подробности в `apk-attestation.txt` для `df4cbf4`.
- Целевая локальная проверка: 111/111 на C++20 с `-Werror`; сохранены XML,
  лог и SHA/tree в `~/projects/ci-evidence/m5-final/df4cbf48b3a3e93aea3639b327deb60325f4db91/`.
  Scope: pass-local replay, обычный post-EQ wet, Smart intensity ramp, Stereo
  bypass retirement, paused Manual, родственные AudioEngine/M5SignalPath тесты.
- Независимые standards и spec review: NO-GO по F02/F04, scoped GO по F03.
  Оба обзора нашли, что Live по-прежнему отбрасывает целиком пустые блоки,
  а Export подаёт нули через Channel EQ; оба нашли ошибочный отказ Off без Keys.
  Дополнительные findings: clipless EQ fingerprint, избыточная инвалидация
  прямого send, изменение входа Vocal независимо от конфигурации Smart,
  Android preset → JNI → audio witness. Новая проверка памяти воспроизводит
  исторический сбой `export retains Live allocations` в коротком режиме.
- Интеграция остаётся `3fe6388`. **OWNER ACTION REQUIRED: NONE** для
  следующего программного чекпоинта.

### Исторический кандидат `ff4e7b5`

- SHA `ff4e7b5e218b773332692e1dc8dbae1661d6592d`, tree
  `dbde76b7261ca1f35296ec3d20ac8734823fe10b`, удалённая ветка
  `feat/m5-t81d-voice-register`. Интеграция остаётся на `3fe6388`.
- Локальная целевая host-проверка: 67/67, тесты и затронутые объекты пересобраны
  с C++20 и `-Werror`, остальные объекты взяты из существующей библиотеки.
  Это не полная сборка кандидата. Android arm64-v8a и x86_64: strict
  syntax-only PASS. `clang-format` и `git diff --check` — PASS.
- `CapturedPreparationReplaysAfterPartialCancellationAndReadFailure`:
  один captured snapshot после частичного чтения, отмены и ошибки;
  повторы с разными partition сравниваются между собой и с эталонным
  обычным Stereo wet после Channel EQ, gain/pan и send, включая gaps.
  Production parity подтверждает tuned Riff + wet, Off/Stereo/Smart,
  старые export pins, Voice Auto и M4 fallback после Ready.
- [Mandatory 51343793122](https://github.com/obuhow/MyAndroidDAW/actions/runs/51343793122):
  clang-format и Android APK PASS; Release, ASan/UBSan, TSan FAIL. Release:
  `M5CaptureRejectsStaleIdentityGenerationAndSettings` и
  `M5CaptureRejectsMissingAndAmbiguousVocalMapping`. Kotlin JUnit:
  270/270, 31 suite. APK `17666733277` аттестован как исторический.
  [Full Extended 51343873527](https://github.com/obuhow/MyAndroidDAW/actions/runs/51343873527)
  (`full`/`both`): Storage Witness отказал в `full_preparation`
  (`export retains Live allocations`), после PASS на `length_scaling`.
  Локальные XML/log и dispatch receipts по SHA сохранены в
  `~/projects/ci-evidence/m5-final/ff4e7b5e218b773332692e1dc8dbae1661d6592d/`.

### Точные результаты предыдущих кандидатов

- `537257afcce41896c6c16a7711a8cb6b453d6d28`, tree
  `8d3477489e156105d1b1d3a17077809f071f8267`: Mandatory `51330874885` — 2/5
  (clang-format и Android APK PASS); Full Extended `51330964535` — 2/6
  (Resolve и Storage Witness PASS). В обоих запусках Strict Release,
  ASan/UBSan и TSan завершились failure. Общий сбой:
  `RoleMixRebuildsTunedRiffAndKeysWetWithoutReanalyzing` передал прежнюю
  source revision после смены роли и получил `Stale` на включении split roles.

- `52974356c0a1389b58b8ab879c98a4116ed67295`, tree
  `f71f63f0c72471fea50e92503b1e4dc7257ac68f`: оба независимых обзора
  завершены, F02 и F04/P08 получили NO-GO. F03 получил GO по
  исходному коду в spec review; программная приёмка и её coverage открыты.
- [Mandatory 51325761770](https://github.com/obuhow/MyAndroidDAW/actions/runs/51325761770):
  terminal FAIL, 2/5 (clang-format и Android APK PASS; Release, ASan/UBSan
  и TSan FAIL). В Release 864/866; упали
  `AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport` (граница секции
  в latency-aligned Export) и `ProjectBassAndWetOwnershipCommitOnlyOnSuccessfulBlock`
  (сравнение с историей переиспользованного M4-ревербератора).
- [Full Extended 51326204703](https://github.com/obuhow/MyAndroidDAW/actions/runs/51326204703):
  terminal FAIL, 1/6, verification report artifact `17661755161`.
  Storage Witness job `158561718660` завершился в `production_ownership`:
  сравнение после reclamation включало расходы уже освобождённого Active DSP.
- Findings: подготовленный tuned Riff заменял сигнал после Channel EQ;
  identity не различала выбранную роль dry backing; Mirror без authored
  policy или callback терял валидную Vocal envelope. Результаты и APK
  этого SHA не аттестуют следующий кандидат.

- `532ea755c191879fc1540b0f2b55b649419e3590`, Mandatory
  [51322556551](https://github.com/obuhow/MyAndroidDAW/actions/runs/51322556551):
  clang-format и Android PASS, Release, ASan/UBSan и TSan FAIL
  (865/866 в каждой матрице). Общий failure:
  `AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport`, Keys profile
  `attack=0.1ms` не проходит допускаемую нижнюю границу 0.5ms.
- Независимые findings на этом SHA: base Keys пропускались без split roles,
  профиль мог воздействовать на standalone Bass, M4 fallback наследовал
  M5 wet history, Manual Mirror требовал лишние признаки, а P08 batch
  инвалидировал неизменившуюся подготовку. Исправления в `5297435`
  прошли новый обзор и CI с результатами выше.

### F05 — карта проверки перед приёмкой

Ссылки в таблице указывают на реализацию или тест, а не на пройденный гейт.
Для принятых результатов нужны исходные отчёты того же SHA и tree.

| Критерии | Проверяемый путь | Остаток |
|---|---|---|
| T8-C01/C03 | Kotlin JUnit `0288455`: `M5StylePresetTest` 15/15, `ProjectStoreRevisionTest` 58/58, `M5SessionIntegrationTest` 14/14. AVD: явный ноль и побитный Export после холодного запуска с M5 в effective-состоянии. | Остальные authored параметры проверяются по карте ниже. |
| T8-C02/C04–C06/C10 | Factory v4 fixtures, `M5StylePresetTest` (CRUD, transfer, invalid import), Studio history и production M4 parity. AVD `0288455`: побитный Undo/Redo, отмена SAF import/export, отклонение malformed JSON, успешный export, явная ошибка провайдера на чтении JSON. | Legacy M5-off и восстановление за native ack проверяются отдельно; рецепты см. F06. |
| T8-C07; T73C-C13 | `StudioSession.updateM5Configuration` → `JniBridge.cpp` → `AudioEngine::updateM5Configuration`; `AuthoredConfigurationRejectsWithoutLosingReadyOrExport`, `RoleMixBatchChangesDryEqAndWetSendInLiveAndExport`, `RoleMixRebuildsTunedRiffAndKeysWetWithoutReanalyzing`. | Сверить атомарность, старый export pin, недопустимость повторного использования dry backing при смене роли и наблюдаемые dry/wet PCM; Kotlin role mapping и native PCM сейчас проверяются раздельно. |
| T8-C08/C09 | `M5PreparationStatus.kt`, `M5Panel.kt`, `M5SessionIntegrationTest` (decode/identity), native Voice status/Live tests. | Проверить согласованность requested/effective при заменах и останове; Compose/альбомная вёрстка/low signal требуют Android. |
| T8-C11; T73C-C11/C12 | `FullBundleAndNonzeroStoppedSeek`, `StoppedSeekMatchesPreparedDiskPcmAndColdDsp`, `CallbackDoesNotAllocateOrFreeCppObjects`, lifecycle/cancellation suites; `ProfileToBaseAcrossGapMatchesLiveAndPinnedExport` на `0288455` также проверяет 0 allocations/frees и повтор после ненулевого seek. | Остаток профильного сценария см. F02; Android capture/overdub отдельно. |
| T73C-C09; T74-C05–C08 | `AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport`, `CalibratedAuthoredAutoReachesLiveAndPinnedExport`, `IndependentlyExcitedHarmonicReturn`, `DisabledAndCacheFailureMatchCompleteM4`. | Измерить profile transition, paused Manual, neutral Auto и Keys/Vocal bands; сверить паритет и M4 fallback по production-артефактам. |
| T73C-C14; T74-C01–C04/C09 | `VoiceDecisionsUseReservedBundleMemoryAndPublishAtomically`, `ExportPinsDiskReservationUntilFinalRelease`, `ProductionLimitsIncludeDeferredLiveResources` прошли. Full Extended `0288455`: preparation, overlap/reclamation, замена координатора при старом export pin и storage 5/30 минут — PASS; production limit 1 GiB сверён, длинный witness использует повышенную тестовую квоту. | Отдельный замер voice trace/graph в максимально затратной authored конфигурации. |
| T74-C10 | Mandatory `51500727379` на `0288455`: PASS 5/5, package identity и обе ABI сверены. | — |

Полный список измерений параметров — [DESIGN §4](M5-T8.1A/M5-T8.1-DESIGN.md#authored-response-witnesses).
Карта оставшихся однофакторных проверок после сверки production fixtures
в `core-dsp/tests/AudioEngineRecordingTest.cpp`:

| Группа | Изолировано в production fixture | Что ещё предъявить для F05 |
|---|---|---|
| Tuner | `AuthoredTunerRepreparesBassForLiveAndPinnedExport`: Follow 0→0.5, ET→JI; эффективный NoteEvent отклоняется. Компонентные `MicroTunerControlTest.AuthoredFusionRetargetsLinearlyAndAgesWithInvalidPitch`, `AuthoredOffsetsFollowSlewThenClampAndFollow`, `VoiceMasterMicroTunerTest.AuthoredSlewIgnoresWholeTonePortamento` измеряют Fusion, clamp/slew и выходной pitch. | End-to-end authored production A/B Fusion, max shift и slew ещё не предъявлены; компонентные тесты не закрывают production path. |
| Mirror и профили | Production: Manual/Auto/section, Live/Export и пауза в `AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport`; `AuthoredVoiceGapMatchesLiveAndPinnedExportOnReplay` проверяет Vocal send и профильную реакцию на reentry; `ProfileToBaseAcrossGapMatchesLiveAndPinnedExport` — Chest→base. На `23aa5a1` Mirror fields проходят `M5ConfigurationRequest` через Kotlin/JNI/native, snapshot identity и dedicated independent production A/B; component `TimbralMirrorTest`/codec/UI остаются traceability evidence. | Source production scope и exact-SHA software gate закрыты; owner HIL остаётся отдельным гейтом. |
| Resonator | `IndependentlyExcitedHarmonicReturn` и на `23aa5a1` dedicated Mirror/Resonator production A/B проверяют harmonic-excited Keys A4/Vocal E5-подобные тоны, Keys/Riff routing и Live/Export parity. `Q`/`maxVoices` invalid-admission и snapshot identity проверены в native transaction; component `SympatheticResonatorTest`/codec/UI остаются traceability evidence. | Source production scope и exact-SHA software gate закрыты; owner HIL остаётся отдельным гейтом. |
| Breath, Tremolo, Detune | `AuthoredBreathChangesLiveAndExportWithoutReprepare` передаёт ненулевые значения всех трёх групп и проверяет end-to-end parity/суммарный A/B. Component tests: `BreathGrooveTest`, `TremoloTest`, `MicroDetuneTest` измеряют polarity/envelope, division/phase и delay/slew соответственно. | Нужны однофакторные authored production A/B для каждого значения, если утверждённый критерий требует response на production path; текущий групповой witness причинный вклад не разделяет. |
| Glue | `AuthoredGlueMixChangesLiveAndExport` изолирует mix 0→0.625, измеряет PDC и сохраняет старый pin. `GlueTest.RuntimeMixDriveBiasAndBypassAgainstSmoothReference` покрывает runtime drive/bias компонентно. | End-to-end authored drive/bias A/B не предъявлены; component result production parity не заменяет. Фиксированный 2× и отказ 1× относятся к validation/configuration witness, не к аудио A/B. |
| Ghost | `AuthoredGhostChangesLiveAndPinnedExport` измеряет enabled A/B на фиксированных level, cutoff, sustain, JI и interval mask. `GhostHarmonyTest`/`GhostHarmonySelectorTest` покрывают гармоники, gate, candidate selection и интервалы компонентно. | Отдельные production A/B level, cutoff, gate time, JI, sixths и interval filter не предъявлены. |
| Keys roles и Tail | `AuthoredKeysTailRepreparesOnlyWetForLiveAndPinnedExport` изолирует return level; `RoleMixRebuildsTunedRiffAndKeysWetWithoutReanalyzing` проверяет зависимости dry/wet. `M5SignalPathTest.BassProtectionIsVocalConditionedInDynamicMode`, `StaticRiffCarveNeverAttenuatesBass`; `KeysRoutingTailTest` измеряют routing/filter/return behavior компонентно. | Отдельные production A/B Bass protection, Riff cut/duck, Tail Follow/cap/hold и fixed release/filter не предъявлены. Для portable EQ/send нужен связный Android P08; уже пройденный P08 подтверждает другой критерий. |

На текущем Release build targeted production subset F02/F05 прошёл 12/12
(Glue, Breath, Ghost, Tuner, Keys Tail, role mix, profile decisions/Auto,
Vocal-gap send, Chest→base, harmonic return и complete-M4 fallback).
Групповые A/B и проверки раздельных компонент остаются полезными
свидетельствами; они не закрывают отсутствующие one-factor production
измерения из DESIGN. На `23aa5a1` Mirror и Resonator authored values входят в
production transaction и покрыты dedicated independent A/B. Полевая inventory production parity содержит
23/23 `Authored*` свидетеля (включая configuration, Live/Export, voice-policy
и lifecycle регрессии); это coverage inventory, а не утверждение, что каждый
сохранённый codec field уже имеет production audio consumer.
В `f05-release-test-inventory.txt` под `23aa5a1` сохранены exact-SHA
имена 47 production parity tests и результаты компонентных групп из
GitHub Release. Инвентарь `11fb371` сохранён отдельно с прежними 39 тестами.

### F06 — границы и открытые решения

| Пункт | Disposition до приёмки |
|---|---|
| NoteEvent JI | Зарезервировано Spec 021: effective-запрос отклоняется, historical NoteEvent witness остаётся deferred. Проверка TrackGlobal его не заменяет. |
| Portable Auto calibration | **Принято:** измерения остаются project-local и привязаны к выделенному клипу/ревизии. Portable Style Preset переносит authored bands, но не calibration statistics; Manual-only import не создаёт статистику. |
| Factory recipes / M4 bases | **Принято владельцем 2026-12-24:** четыре независимых v5 entry добавлены с отдельными ID и сохранением исходных v4 assets/IDs. Таблица ниже фиксирует mapping и authored values; F06 recipe disposition закрыт. |
| Profile-specific Bass Follow, новые send taps, неоднозначное many-to-one mapping, shared nonlinear inserts, mixed marked/unmarked routing | Решения из [Decision Record](M5-T8.1A/M5-T8.1-DECISION-RECORD.md#4-открытые-решения-и-границы) и продолжения остаются открытыми; не переносить выводы о существующем маршруте на эти варианты. |
| Сохранённые неподдерживаемые значения и исключения из slew recovery | Не объявлять новые эффективные значения или исключения. Требуются утверждённая семантика и отдельные свидетели. |
| Mix Radar, Sound Journey, Spectral Heatmap, Musical EQ, Spectrum Grab | Вне текущего M5 по исходному заданию §7. |

#### Принятая таблица factory recipes

| v5 ID / имя | Сохранённая v4 base | Fusion/Friction | Timbral Mirror override | Ghost | Ghost intervals |
|---|---|---:|---|---|---|
| `chest_felt` / Chest & Felt | `dry_punchy` | `+4¢` | `lowerMid=3.5 dB`, `articulation=2 dB` | `-30 dB`, enabled | `{3}` |
| `falsetto_air` / Falsetto Air | `intimate_vocal` | `+8¢` | `deepLow=3 dB`, `air=2.5 dB` | `-28 dB`, enabled | `{4}` |
| `ghost_duet` / Ghost Duet | `vintage_warmth` | `+10¢` | neutral: all four authored maxima `0 dB` | `-27 dB`, enabled | `{8,9}` |
| `bellows_room` / Bellows Room | `wide_ambient` | `+6¢` | `air=2.5 dB` | disabled | — |

Все остальные v5 fields берутся из текущих defaults, кроме явно указанных
значений и `enabled`/interval fields в таблице. Calibration statistics в assets
не добавляются. `M5StylePresetTest` сравнивает каждый entry с его v4 base,
проверяет IDs/значения/immutability, а `StylePresetRoundTripTest` проверяет
v5 round-trip без calibration payload. Existing v4 assets остаются byte-for-byte
неизменными.

Независимые от recipe решения (NoteEvent JI, новые send taps, shared nonlinear
inserts, profile-specific Bass Follow, mixed routing и миграция ранее сохранённых
неподдерживаемых значений) остаются deferred и не являются основанием для
переписывания этой таблицы или выдачи software acceptance.

### F08–F11 — артефакт, Android и HIL

- F08: exact-SHA Mandatory и Full Extended с `profile=full` и обоими
  санитайзерами. Сверить candidate SHA/tree, список job results, отчёт
  `final_automated_verdict=PASS`, пустой `missing_evidence`, JUnit, evidence
  ресурсоучёта и независимую программную приёмку.
- F09: APK из CI принятого SHA, `app-debug-apk`; зафиксировать run/artifact
  IDs, SHA-256 ZIP/APK, package/version/build SHA, обе ELF64 ABI и SHA-256
  сертификата из `apksigner verify --print-certs`. APK исторического
  `aa50416` не является RC. Текущий RC: **не квалифицирован**.
- Android software: проверить запуск exact APK, Studio → JNI, reopen/restore
  и Undo/Redo, SAF import/export (включая отказ провайдера и отмену), process
  death и восстановление, Voice Status и доступность Compose. AVD Android 15/API 35
  доступен (`emulator-5570`); физическое USB-устройство относится к F10.
- F10, [протокол измерений и прослушивания](../HIL_CHECKLIST.md#7-m5-adaptive-acoustics--hil-протокол-для-rc):
  Xiaomi Pad 7 + Scarlett Solo 3rd Gen, 48 кГц,
  256 кадров × 30 минут, все пять модулей: 0 xruns/underruns, CPU headroom
  ≥30%. Стресс 128 кадров × 10 минут: 0 xruns, записать результат деградации
  под нагрузкой. Зафиксировать маршрут USB, фактические rate/buffer, счётчики
  и журнал, проверить recording/overdub, stopped seek, USB reconnect и PDC.
- F10, прослушивание (отдельный вердикт): переход Chest/Falsetto и секции без
  щелчка или потери разборчивости, Keys дышат без раскачивания, Ghost
  не создаёт фальшивых нот, сравнить Live и Export на одном материале.
- К записи F10 приложить SHA APK, версии Android/устройства/USB-интерфейса,
  fixture и идентификатор настроек, фактические rate/buffer, длительность,
  счётчики до/после и логи. Для PDC: импульс на каждой дорожке, одинаковый
  диапазон Live/Export, измеренная задержка и ошибка выравнивания в сэмплах.
  Отдельно записать исход Android software smoke, стабильности, прослушивания
  и любые `UNKNOWN`; пустое поле не считается PASS.
- F11: только отдельная авторизация владельца после результатов HIL.

### Task Metrics Report — M5-FINAL-COMPLETION, текущий checkpoint

#### Идентификация

- Project: MyAndroidDAW.
- Milestone: M5 — Adaptive Acoustics.
- Task ID: M5-FINAL-COMPLETION (F01–F09).
- Complexity: XL.
- Model: GPT-6.2 Sol.
- Provider: OpenAI.
- Base SHA: `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6` (принятая интеграция).
- Final SHA: `23aa5a1bc2c02d103fc59330edf2722b7a1b72c9`; tree
  `b52eecef4113e217b53f308c158383dca480288c`.

#### Время

- Task created: UNKNOWN.
- Execution started: UNKNOWN.
- Execution finished: UNKNOWN.
- Acceptance finished: software qualification `2026-12-24T13:10:58Z` (Full
  Extended terminal report); overall product acceptance remains pending F07,
  F09 APK attestation, F10 device HIL and F11 release authorization.
- Estimated duration: UNKNOWN.
- Actual elapsed time: UNKNOWN.
- CI waiting time: UNKNOWN.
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
- Ошибки инструментов/инфраструктуры: `gh run watch` завершался по локальному
  timeout оболочки, пока Storage Witness продолжал 30-минутный сценарий;
  поэтому terminal Full Extended нельзя считать по промежуточному job list.
  Точные metadata и job conclusions получены через Actions API. Первый
  локальный прогон `5dcb066` выявил порядок designated initializers, второй —
  смешение двух ревизий в assertions и неполное общее окно Export. Исправлены
  fixtures, погрешности не ослаблены. Для `671b3d7` полный локальный CMake
  прерван по timeout; focused link потребовал актуальные DSP-объекты и
   объект с RT allocation probe. На AVD конфликт ADB daemon прервал одно
   скачивание WAV; файл получен через `exec-out`. В harness `ff13576` учтены
   системный диалог разрешения, старт с Timeline, ранее импортированный
   пресет, асинхронный Export и ожидание Ready после запуска. Для `11fb371`
   конфликт debug-подписей устранён отдельным AVD; после ANR Quickstep и
   повтора в альбомном режиме (180 dpi) P08 и Undo/Redo пройдены.

#### Качество

- Acceptance attempts: F02 — завершённые циклы на `e254c6d`, `532ea75`,
  `5297435`, `537257a`, `ff4e7b5` и `df4cbf4`; на `5dcb066` scoped
  source GO для исправлений. F04: повторный общий NO-GO на `5dcb066`;
  `7724a66` — NO-GO по Deferred/Export; `9172f96` — scoped GO Live/Deferred,
  NO-GO Export; `844d210` — standards NO-GO (Stop через общий монитор),
  spec NO-GO (ожидание, идентичность fallback, классификация отказа).
   `21b59e5` — standards NO-GO (очередь send и I/O под монитором),
   spec NO-GO (гонка при повторном захвате Ready и утрата backing).
   `ff13576`: F04 source GO, F02 NO-GO по недостающему production
   fingerprint. `4006f30`: standards GO, F02 spec NO-GO по clip gap/replay,
   F03 scoped source GO. `11fb371`: F02 scoped source GO, F03 focused host
   GO, вывод F04 source GO сохранён после независимой сверки diff.
- First pass acceptance: F02 — NO-GO.
- Defects found: гарантия отдельного бюджета voice trace, нейтральный Auto
  перед будущей секцией, Keys/Vocal profile routing и ramp; P08 witness
  сравнивал разные по длине хвосты. Последний review и Full Extended
  выявили расхождение EQ в целиком пустом блоке, избыточную инвалидацию,
  отказ Off и сбой учёта lifetime wet backing. Обзор `5dcb066` выявил
  зависимость full identity от отключённой wet-ветки, безусловный сброс
  на пути Mixer и edit-предикат вне текущего диапазона подготовки.
- Defects fixed in source: `537257a` восстановил legacy Mirror и identity
  dry backing по Bass/Riff; `ff4e7b5` добавил повторяемый pass-local Channel EQ,
  эффективный wet mode и избирательную инвалидацию. В Storage Witness baseline
  перенесён на Ready до активации live-графа. `df4cbf4` добавил Smart
  intensity ramp, bypass release в identity и проверку paused Manual.
  `5dcb066` добавил непрерывный EQ Live при наличии разрывов, разграничил
  wet invalidation и исправил scope временного Keys Tail учёта.
  `671b3d7` исправил путь Mixer, отключённую wet identity, scope capture/edit
  и ASan lifetime тестового контекста.
  `7724a66` сохранил совместимый Active при обновлении; `9172f96` сохранил
  Deferred ID и добавил явный выбор M4. `844d210` исправил край диапазона,
  причину отказа snapshot и идентичность эффективной конфигурации M4.
   `21b59e5` привязал конфигурацию M4 к committed settings revision, добавил
   ожидание Ready и Retry M5, убрал блокирующий Stop JNI из общего монитора.
    `ff13576` отделил transport/take mutex от send и preparation pump,
    продолжил ожидание при смене Ready и добавил признак явного M4 для
    отказов подготовленного ресурса M5.
   `11fb371` сохранил слышимый профильный EQ на нулевом входе между клипами
   и убрал привязку его хвоста к границам блоков.
- Tests before: `aa50416` — 864/864, numerical 17/17; `cda7d3d` — failure
  в Release `RoleMixBatchChangesDryEqAndWetSendInLiveAndExport`.
- Tests after: для `ff4e7b5` — format/diff, strict syntax arm64-v8a/x86_64,
  67/67 целевых host tests с переиспользованием части объектов. Свидетели
  tuned Riff role-mix и authored Keys Tail показали 0 расхождений в сравниваемом
  Live/Export окне. Для `df4cbf4`: 111/111 targeted host tests и Release CI PASS.
  Для `5dcb066`: 156/156 targeted host tests; local memory `SHORT_PASS`;
  0 битовых расхождений EQ-gap в M4 и M5; исторический Android P08 preflight.
  Для `671b3d7`: format/diff PASS и 161/161 targeted host tests (15,525 с).
  Для `9172f96`: format/diff PASS, focused host 179/179 (16,535 с), Kotlin 28/28.
  Для `844d210`: format/diff PASS, focused host 219/219 (16,985 с),
  Kotlin 28/28, JNI strict syntax для двух ABI PASS.
   Для `21b59e5`: format/diff PASS, focused host 219/219 (17,829 с),
   Kotlin 28/28, JNI и AudioEngine strict syntax для двух ABI PASS.
    Для `ff13576`: format/diff PASS, focused host 220/220 (16,128 с),
    Kotlin 32/32, JNI/AudioEngine/OfflineMixdown strict syntax для двух ABI PASS.
    Для `4006f30`: профильные тесты 24/24 (0,082 с). Для `11fb371`:
    format/diff PASS, focused host 41/41 (18,186 с), 0 битовых
    расхождений в production gap/replay. Красный и зелёный XML сохранены.
- CI status: `5297435` Mandatory `51325761770` и Full Extended `51326204703`,
  `537257a` Mandatory `51330874885` и Full Extended `51330964535` —
  terminal FAIL. `ff4e7b5`: Mandatory `51343793122` — FAIL, Extended
  `51343873527` — зафиксирован FAIL в Storage Witness. `df4cbf4`:
  Mandatory `51346760412` 4/5 и Full Extended `51346845682` 3/6, terminal
   FAIL. `5dcb066`: Mandatory `51349061065`, Full Extended `51349200275` —
    terminal FAIL (ASan/UBSan). `671b3d7`: Mandatory `51366450774` 5/5,
    Full Extended `51366467188` 6/6. `7724a66`: Mandatory `51373803333` 5/5,
    Full Extended `51373824727` cancelled. `9172f96`: Mandatory
    `51375397439` 5/5, Full Extended `51375426130` 6/6.
    `844d210`: Mandatory `51383619573` и Full Extended `51383625005`
    зарегистрированы по точному SHA; terminal verdict ожидается.
     `21b59e5`: Mandatory `51387297821`, Full Extended `51387306501`;
     terminal verdict ожидается.
      `ff13576`: Mandatory `51389935203` 5/5, Full Extended
      `51389939411` 6/6; reports и exact APK проверены.
       `4006f30`: Extended `51494897426` отменён, Mandatory `51494895899`
       не является гейтом текущего кандидата.
       `11fb371`: Mandatory `51496245785`, Full Extended `51496249320`;
         Mandatory PASS 5/5, Extended PASS 6/6, AVD P08/Auto PASS.
         `0288455`: Mandatory `51500727379` PASS 5/5, Full Extended
          `51500729496` PASS 6/6; focused host 78/78, AVD P08/Auto PASS.
          `23aa5a1`: Mandatory `51584265910` PASS 5/5. Full Extended
           `51584352320` exact-SHA PASS 6/6: Resolve, Strict Release + manifest,
           ASan/UBSan, TSan, Storage Witness and Aggregate report. Report:
           894/894 primary, 17/17 numerical, `missing_evidence=[]`, leak
           detection PASS, storage 300/1,800 seconds PASS and preparation
           memory PASS.
- Final status: SOFTWARE QUALIFIED (exact-SHA Full Extended PASS); owner APK
  attestation, F07 integration advancement, F10 device HIL and F11 release
  authorization remain open.

#### Current exact-SHA terminal evidence

- Full Extended run `51584352320` completed `success` with 6/6 jobs on
  candidate `23aa5a1bc2c02d103fc59330edf2722b7a1b72c9` and tree
  `b52eecef4113e217b53f308c158383dca480288c`. Job completion: Resolve
  `12:24:34Z`, Strict Release + manifest `12:29:20Z`, ASan/UBSan `12:35:52Z`,
  TSan `12:36:45Z`, Storage Witness `13:10:46Z`, Aggregate report
  `13:10:58Z` on 2026-12-24.
- Aggregate report `17770376435`: `final_automated_verdict=PASS`,
  `missing_evidence=[]`, failed tests `[]`, skipped tests `[]`; primary
  manifest 894/894 passed with no missing, unexpected, duplicate or ambiguous
  identities; numerical contract `m5-t8.1a-full-v2` 17/17 passed.
- Sanitizer jobs ASan/UBSan and TSan are `PASS`; leak detection is `PASS`.
  Storage Witness is `PASS` at 300 s and 1,800 s. Preparation memory is
  `PASS`; production owned/reserved peaks are `12,857,574 / 16,976,246` bytes,
  disk peak `548,256` bytes, retained after cleanup `0` bytes, lifecycle and
  cleanup retry both pass.
- Artifact ZIP SHA-256: verification report
  `52834316c2c7eb6039f61c0fa1670a9be6d175ece30f089031b1f097d81b251b`, witness
  metrics `e78b02b0e7d4f571b194fc304e3601afd3b1c24d9f6b30211c451abecc632d3f`,
  release manifest `f7771b57fc757a3107c51b3927f0135eef0562ca9e32977f69e3706bf093f83b`,
  ASan/UBSan `8be0378afaaec4c76fec22c9e3bfdf68538aff673e2285d296d1d817a5fca78b`,
  TSan `021eac69c4926e6becef2f1e93d0477731de55b331b6e3daa72d819d5f5088d0`.

#### Анализ

- Что заняло больше всего времени? UNKNOWN.
- Какие действия пришлось повторять? Независимый обзор после NO-GO;
  подготовка production parity witness после выявления экспортного хвоста.
- Какие гипотезы не подтвердились? Длина Export может меняться вместе с wet
  send; одинаковая длина не является инвариантом сравнения активного участка.
- Что можно улучшить в спецификации или workflow? Хранить в production witness
  отдельно сравнение общего окна, ожидания для хвоста и точный SHA.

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

- Mandatory [51260324483](https://github.com/obuhow/MyAndroidDAW/actions/runs/51260324483)
  reached terminal `cancelled` on exact candidate SHA
  `245fc5c3cfca240dd4ed4910b70e6f604ebdf108` for
  `feat/m5-t81d-voice-register`. The run lasted 22m51s. `clang-format`,
  `core-dsp Release`, `core-dsp TSan` and `Android debug APK` completed
  successfully. The only non-success was `core-dsp ASan + UBSan`, cancelled
  during `Build` after successful checkout and ASan/UBSan configuration; its
  test and evidence steps remained pending. The public log endpoint returned
  `403`, and no source diagnostic was exposed, so no source correction is
  justified. Mandatory remains not green and no product gate advanced.
- The failed job is being rerun on the same exact SHA before advancing to the
  next product gate. Auto remains disabled; Full Extended, T8.1e/P08,
  independent review and T9/HIL remain open.

- Mandatory [51260324483](https://github.com/obuhow/MyAndroidDAW/actions/runs/51260324483)
  attempt 2 completed terminal `success` on exact candidate SHA
  `245fc5c3cfca240dd4ed4910b70e6f604ebdf108` for
  `feat/m5-t81d-voice-register`. The Actions API verified the same full
  `head_sha` and five successful jobs: `clang-format`, `core-dsp Release`,
  `core-dsp ASan + UBSan`, `core-dsp TSan` and Android debug APK/Kotlin tests.
  ASan/UBSan test, evidence upload and stopped-boundary repetition all passed.
- The focused Release witness plus this exact-SHA Mandatory success closes
  the production stopped-seek and common absolute sample-indexed authored
  Live/pinned Export gates for this checkpoint. Production Auto remains
  disabled. Full Extended exact-SHA, T8.1e/P08, independent review and T9/HIL
  remain open; no acceptance is claimed. The next action is an explicit
  `dsp-extended.yml` `full` dispatch bound to this SHA with both sanitizers.
- No Full Extended run exists yet for exact SHA
  `245fc5c3cfca240dd4ed4910b70e6f604ebdf108`; the public Actions API lists
  only Mandatory run `51260324483` for it. The workflow has the needed
  `workflow_dispatch` inputs, but dispatch is blocked in this session because
  `gh auth status` reports no authenticated host, the public REST POST returned
  HTTP `401 Requires authentication`, and the UI does not expose `Run workflow`.
  No other-SHA run is substituted. Full Extended, T8.1e/P08, independent review
  and T9/HIL remain open; Auto stays disabled and acceptance is not claimed.

- Source checkpoint `66e697090eb50d09d7f350940db4431c02a9d524` advances T8.1e/P08
  by adding user-facing authored project voice-section editing to the M5 panel.
  Absolute sample intervals are validated with the existing native admission
  contract and committed atomically with M5 settings; Production Auto remains
  disabled.
- Mandatory [51268855203](https://github.com/obuhow/MyAndroidDAW/actions/runs/51268855203)
  completed terminal `success` on exact SHA
  `66e697090eb50d09d7f350940db4431c02a9d524`. The Actions API observed all
  five jobs terminal `success`: `clang-format`, `core-dsp Release`,
  `core-dsp ASan + UBSan`, `core-dsp TSan` and `Android debug APK`/Kotlin
  tests. The aggregate remained bound to the same full `head_sha` throughout;
  ASan/UBSan test and evidence steps completed successfully.
- The source checkpoint is green and the previously recorded production
  stopped-seek plus common absolute sample-indexed authored Live/pinned Export
  witnesses remain valid. Full Extended exact-SHA, independent review and
  T9/HIL remain open. Auto remains disabled and acceptance is not claimed.
- Full Extended [51272962997](https://github.com/obuhow/MyAndroidDAW/actions/runs/51272962997)
  was dispatched after authentication was restored and completed `failure`
  on exact SHA `66e697090eb50d09d7f350940db4431c02a9d524` (`full`, `both`).
  Strict Release + manifest, ASan/UBSan and TSan passed. Storage Witness
  failed in `production_ownership` at `detached resources dropped their charges
  before reclamation`. Aggregate report was `FAIL` with missing
  `witness-30min-metrics` and `memory-evidence` after the witness exited without
  preparation metrics. The report recorded 864/864 tests and 17/17 numerical
  tests passed.
- Witness-only checkpoint `aa50416aef9ff0cd74d8e0c692dedf9a6126ddef` replaces
  the doubled Active aggregate (which included DSP delay buffers released
  on stop) with direct PCM, timeline and disk retention checks for both
  generations. The failed run's log showed those reservations still present,
  no worker reservation, and exact reconciliation of aggregate with tracked
  allocations. `clang-format`, diff check and strict syntax check passed;
  focused CTest 21/21 passed against the existing Release binary. No patched
  witness run or heavy build was performed locally under RESOURCE-GUARD-02.
- Exact-SHA Mandatory [51280384140](https://github.com/obuhow/MyAndroidDAW/actions/runs/51280384140)
  completed terminal `success` on `aa50416aef9ff0cd74d8e0c692dedf9a6126ddef`;
  all five jobs passed (clang-format, Release, ASan/UBSan, TSan and Android
  debug APK/Kotlin tests). Full Extended
  [51280453337](https://github.com/obuhow/MyAndroidDAW/actions/runs/51280453337)
  completed terminal `success` on the same exact SHA with `profile=full` and
  both sanitizers. All six jobs passed. The downloaded verification report is
  bound to candidate SHA `aa50416aef9ff0cd74d8e0c692dedf9a6126ddef` and records
  `final_automated_verdict=PASS`, `missing_evidence=[]`, 864/864 tests passed,
  17/17 numerical tests passed, ASan/UBSan PASS, TSan PASS and leak detection
  PASS. Both 5-minute and 30-minute storage witnesses passed; the preparation
  memory witness passed with lifecycle and cleanup retry checks, and retained
  bytes equal to zero after cleanup. The 30-minute witness measured 86,400,000
  looped source frames, 420/420 wet transitions, bitwise equality for
  172,800,000 PCM values and repeated cross-page seek success.
- `adb devices -l` found no connected device in the session. Android/JNI/SAF,
  process-death, directory-fsync, power-loss and owner-device HIL remain open.
  Independent standards/spec review of the ownership correction found no
  issues; formal architect acceptance remains open. Production Auto remains
  disabled and acceptance is not claimed.
