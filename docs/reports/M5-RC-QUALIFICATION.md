# M5 Adaptive Acoustics — квалификация RC

**Вердикт: SOFTWARE QUALIFIED — OWNER HIL PENDING.** Кандидат feature-ветки:
`23aa5a1bc2c02d103fc59330edf2722b7a1b72c9`, tree
`b52eecef4113e217b53f308c158383dca480288c`. Mandatory и Full Extended
завершены на exact SHA; Full Extended `51584352320` — terminal `success`,
`final_automated_verdict=PASS`, `missing_evidence=[]`. F05
Mirror/Resonator production transaction и independent delta acceptance
закрыты на source checkpoint и подтверждены exact-SHA CI. P08 и
калиброванный Auto остаются аттестованными на предыдущем APK и не заменяют
owner APK attestation или F10 HIL. F06 recipe/calibration disposition принят
владельцем. Физический HIL и разрешение на релиз учитываются отдельно.

## Ревизии и источники

| Роль | Commit | Tree |
|---|---|---|
| Принятая интеграция `feat/m5-adaptive-acoustics` | `3fe6388bb895e5ec8a9161cba0c1859e40d9a8f6` | `cf038fbd3f0ef62c0bd4cad1aff7b2d3ccad77d4` |
| Проверенный production checkpoint | `ff13576f7b31694085cbf8fccf68377fa11dd749` | `2c6135561db3a6f78105c8dbb7f28b6ea714dd61` |
| Checkpoint компонентного F02 witness | `4006f30fef51945c908e104c9cbb96853dacba9c` | `7c81a25544ea33f341d92a3499589ebf045c15b6` |
| Production checkpoint Chest→Falsetto | `11fb3719179d2cacfbac15773e590ddf9a53ed26` | `137baa74e8731a8aaf2a48cf41f960b4f21ac338` |
| Предыдущий кандидат с исправлением Chest→base | `0288455c12f1cdf5f5b67eb41f0b8ab846675571` | `b536e6b57aff66640a12ac5de09fe70df4e50d0d` |
| Текущий RC-кандидат Mirror/Resonator | `23aa5a1bc2c02d103fc59330edf2722b7a1b72c9` | `b52eecef4113e217b53f308c158383dca480288c` |

Данные каждого SHA хранятся под `~/projects/ci-evidence/m5-final/<SHA>/`.
Требования и история решений — в [журнале выполнения](../tasks/M5-EXECUTION.md),
[матрице T8.1](../tasks/M5-T8.1A/M5-T8.1-DESIGN.md#4-acceptance-and-verification-matrix)
и [handoff](../handoff/HANDOFF-T8.1D-VOICE-PROJECTION.md).

## Матрица требований

| Гейт | Результат и доказательство | Остаток |
|---|---|---|
| F01 — исходная база | Принятая интеграция `3fe6388`; восстановление записано в ledger. | — |
| F02 — T8.1d | На `11fb371` scoped source GO: Chest→Falsetto, 12 194 PCM-значения без расхождений и A/B полос 0,145433 на reentry. На `0288455`: Chest→base, 6 144 значения; 494 битовых расхождения до исправления и 0 после. Vocal-gap production witness измеряет ненулевой send delta относительно zero-extended no-send export и сверяет complete-M4 fallback на том же gap fixture. Focused local Release subset 12/12 PASS; Full Extended exact-SHA PASS. | Физический HIL остаётся F10. |
| F03 — Production Auto | Независимый focused host GO на `11fb371`: neutral/calibrated Auto, dwell, секции `[start,end)`, stopped seek, Live status и pinned Export. Production Auto test прошёл на `0288455`; на AVD этого же SHA подтверждены обе калибровки, effective Live Auto и побитный cold Export. | Непрерывный Auto PCM на clip reentry и реакция authored bands в Android-прогоне не измерялись. |
| F04 — P08 | Source GO на `11fb371`: Stop выигрывает у restart после send, Stop/Play/Record не держат `engineLock` через I/O; Export повторяет Ready capture. AVD `0288455`: EQ/send/zero, custom range, холодное восстановление, явный M4, Undo/Redo, SAF export и отказ SAF-провайдера на чтении — PASS. | Физическое Oboe contention относится к HIL. |
| F05 — T8.1e | Source checkpoint `23aa5a1`: 47 production parity tests, 17/17 numerical identities and 23/23 `Authored*` inventory. Mirror/Resonator добавлены в `M5ConfigurationRequest`, Kotlin → JNI → native transaction, snapshot identity и native invalid-admission; 10 однофакторных production Live/Export A/B прошли. Full Extended exact-SHA подтвердил 894/894 manifest tests, 17/17 numerical tests и PASS aggregate. | Отдельные device listening/HIL результаты остаются F10. |
| F06 — deferred scope | **ACCEPTED в согласованном scope.** Владелец утвердил четыре v5 recipes, M4 bases, Fusion/Ghost/Mirror fields и project-local calibration policy; implementation и regression tests добавлены в рабочее дерево. | После source checkpoint требуется exact-SHA CI. Независимые deferred decisions (NoteEvent JI, новые taps, shared nonlinear inserts, mixed routing и т. п.) остаются вне этого acceptance. |
| F07 — продвижение integration | Не авторизовано; проверки идут на feature-ветке. | Отдельный GO. |
| F08 — T9 software qualification | [Mandatory 51584265910](https://github.com/obuhow/MyAndroidDAW/actions/runs/51584265910) PASS 5/5 и [Full Extended 51584352320](https://github.com/obuhow/MyAndroidDAW/actions/runs/51584352320) PASS 6/6 на exact SHA `23aa5a1`. Aggregate: `final_automated_verdict=PASS`, `missing_evidence=[]`, 894/894 tests, 17/17 numerical, ASan/UBSan + TSan PASS, leak detection PASS, storage 5/30 минут PASS и preparation memory PASS. | Software gate закрыт; APK attestation и F10 остаются отдельными owner gates. |
| F09 — RC и пакет HIL | [Чеклист для владельца](../HIL_CHECKLIST.md#7-m5-adaptive-acoustics--hil-протокол-для-rc) готов; Mandatory APK artifact `17767366637`, SHA-256 `ea2967ba7fcb5d2c5b0924e64d6c9f79c0098440f36e24c11d40a98b039b1ba8`. | Аттестовать APK перед F10. |
| F10 — device HIL | Требуется владелец Xiaomi Pad 7 + Scarlett Solo 3rd Gen. | USB, длительные прогоны, запись/overdub, PDC и прослушивание. |
| F11 — release authorization | Не выдана. | Отдельное решение владельца после HIL. |

## CI текущего кандидата `23aa5a1`

Mandatory `51584265910` завершён `success`, 5/5 jobs на exact SHA
`23aa5a1bc2c02d103fc59330edf2722b7a1b72c9`: Strict Release, clang-format,
Android debug APK/Kotlin, ASan/UBSan и TSan. Проверенные evidence: ASan/UBSan
`894/894`, stopped-boundary `1/1`, Kotlin JUnit `273/273` в 31 suite,
failures/errors/skipped `0`. APK artifact `17767366637`; SHA-256 APK
`ea2967ba7fcb5d2c5b0924e64d6c9f79c0098440f36e24c11d40a98b039b1ba8`.

Full Extended [51584352320](https://github.com/obuhow/MyAndroidDAW/actions/runs/51584352320)
запущен с `profile=full`, `sanitizer_profile=both` и candidate SHA выше и
завершён `success` с 6/6 jobs. Resolve, Strict Release + manifest,
ASan/UBSan, TSan, Storage Witness и Aggregate report завершены `success`.
`t8.1a-revision.txt` подтверждает candidate SHA и tree. Опубликованы Release
manifest `17767871477`, ASan `17767333963`, TSan `17769040432`, witness
metrics `17771300265` и verification report `17770376435`.

## Full Extended exact-SHA evidence

- Verification report ZIP SHA-256:
  `52834316c2c7eb6039f61c0fa1670a9be6d175ece30f089031b1f097d81b251b`.
- Witness metrics ZIP SHA-256:
  `e78b02b0e7d4f571b194fc304e3601afd3b1c24d9f6b30211c451abecc632d3f`.
- Release manifest ZIP SHA-256:
  `f7771b57fc757a3107c51b3927f0135eef0562ca9e32977f69e3706bf093f83b`.
- ASan/UBSan ZIP SHA-256:
  `8be0378afaaec4c76fec22c9e3bfdf68538aff673e2285d296d1d817a5fca78b`.
- TSan ZIP SHA-256:
  `021eac69c4926e6becef2f1e93d0477731de55b331b6e3daa72d819d5f5088d0`.
- Primary manifest: 894 expected, 894 executed, 894 passed, 0 failed,
  0 skipped, 0 missing or unexpected identities. Numerical contract
  `m5-t8.1a-full-v2`: 17 expected and 17 passed.
- Storage: 300 s and 1,800 s PASS; peak reserved disk
  `244,349,888` and `1,466,099,888` bytes. Preparation memory PASS;
  production owned/reserved peaks `12,857,574 / 16,976,246` bytes, disk peak
  `548,256` bytes, retained after cleanup `0` bytes, lifecycle and cleanup
  retry PASS.
- Report verdict: `final_automated_verdict=PASS`, `missing_evidence=[]`,
  failed tests `[]`, skipped tests `[]`.

## CI и APK предыдущего кандидата `0288455`

Mandatory `51500727379` завершён 5/5: strict Release, ASan/UBSan и TSan
по 881/881 тестов; ASan/UBSan stopped boundary 1/1; Kotlin 271/271,
31 suite; clang-format PASS. Артефакты с проверенными digest: ASan/UBSan
`17735170103`, stopped boundary `17734542274`, Kotlin `17733172048`.

Full Extended `51500729496` завершён 6/6 (`full`, `both`): Release,
ASan/UBSan и TSan по 881/881, numerical 17/17, leak detection PASS
(`detect_leaks=1`), `missing_evidence=[]`. Сверены SHA/tree и digest
пяти ZIP: manifest `17736475689`, ASan `17737180627`, TSan `17735987244`,
witnesses `17739155489`, итоговый report `17738201966`.

Storage witnesses 300/1 800 с — PASS; пиковый резерв диска
244 349 888 / 1 466 099 888 байт (длинный witness использует повышенную
тестовую квоту, production limit — 1 GiB). Production preparation:
peak owned 12 857 566 байт, reserved 16 976 238 байт, retained 0;
lifecycle, старый export pin при замене координатора и cleanup retry — PASS.

APK debug из artifact `17733201916`:

- SHA-256 APK: `8bb49ca6c5df0769d66c1881e31f14a7a6a78b4ad0c6af2cd4cf6b46c441d73d`.
- SHA-256 ZIP: `1e40dfc071dab1be464b042b23d8d309db37de82c3847b2eb29b6123c91b7491`.
- SHA-256 сертификата: `3bc15e5159d6aec0af111b9d7473812643f8eb3aadb4be3fde32713ad14c6960`.
- `com.daw`, versionName `0.4.1-m4`, versionCode `3`; `libdaw_engine.so`
  и `liboboe.so` — ELF64 для `arm64-v8a` и `x86_64`.

## Android: `0288455`

Чистый AVD Android 15/API 35 x86_64, 1600×900, 180 dpi;
в приложении `v0.4.1-m4 · 0288455`. SHA-256 установленного `base.apk`
совпал с APK из CI. Материалы: `android-p08/SHA256SUMS` (222 файла).

- P08: EQ изменил 440 Гц на −9,868 дБ, send `0,65` добавил хвост
  на 23 320 кадров. Явный ноль, custom range «бары 1–3», холодное
  восстановление и Undo дали тот же WAV, что EQ без send:
  `c12c040eace403b978788f401235a32f8754fb7acdeb73274f89c000c14882b5`.
  Send и Redo также совпали побитно:
  `3e5cbe65021f3cda79fcef2b7d837b6110049d1b8fc057a6278df9a572e6af72`.
- После холодного запуска Live показал активный M5 и базовый Voice
  Status. При недоступном cache приложение сохранило WAV только после
  явного выбора M4 (`Missing`, effective configuration `3`).
- SAF: отменены import и export, malformed JSON отклонён, валидный
  export сохранён и прочитан. Отдельный тестовый DocumentsProvider
  отказал в открытии JSON на чтение: приложение показало ошибку,
  библиотека пресетов и данные проекта не изменились (кроме `updatedAt`).
- Auto: Chest/Falsetto измерены через UI (278/184 пригодных кадров).
  Калибровки сохранены после холодного запуска, Live показал
  «Запрошен: Авто · Действует: Авто». Два пятисекундных Export совпали
  побитно, SHA-256 `b9fbfb7db0a388042645550958727a443a1fc3897c4dfe3688a94c6e9963e562`.
  Полосы профилей в fixture пусты, поэтому этот прогон проверяет UI,
  JNI, сохранение калибровок и effective status.

## Исторический CI: `11fb371`

[Mandatory 51496245785](https://github.com/obuhow/MyAndroidDAW/actions/runs/51496245785)
завершён PASS 5/5: strict Release, ASan/UBSan и TSan — по 880/880;
Android/Kotlin — 271/271 в 31 suite; clang-format — PASS. ASan/UBSan:
artifact `17730989180` и stopped boundary `17731732622` (1/1). ZIP digest
и `tested-sha.txt` сверены. Kotlin JUnit: artifact `17729949883`.
TSan: job log `159143764693`.
[Full Extended 51496249320](https://github.com/obuhow/MyAndroidDAW/actions/runs/51496249320)
завершён PASS 6/6 на `11fb371`: Release 880/880, numerical 17/17,
ASan/UBSan, TSan и leak detection PASS; `missing_evidence=[]`.
Сверены SHA/tree и digest всех пяти ZIP: manifest `17733630129`,
ASan `17733462149`, TSan `17733965099`, witnesses `17736240504`,
report `17734319354`. Storage 300/1 800 с — PASS; резервы диска на пике
244 349 888 / 1 466 099 888 байт (длинный witness использует повышенную
тестовую квоту). Production preparation: peak owned 12 857 566 байт,
reserved 16 976 238 байт, retained 0; lifecycle и cleanup retry PASS.

## Исторический CI: `ff13576`

| Workflow | Jobs | Артефакты |
|---|---|---|
| [Mandatory 51389935203](https://github.com/obuhow/MyAndroidDAW/actions/runs/51389935203) | 5/5: format, strict Release, ASan/UBSan, TSan, Android APK/Kotlin | ASan/UBSan `17688290939`, stopped boundary `17687926532`, APK `17687900389`, Kotlin XML `17687447014` (271/271, 31 suite) |
| [Full Extended 51389939411](https://github.com/obuhow/MyAndroidDAW/actions/runs/51389939411) | 6/6: resolve SHA, strict Release + manifest, storage, ASan/UBSan, TSan, aggregate | Report `17693175076`, witness `17691747285`, ASan `17690176585`, TSan `17688298733`, manifest `17686859626` |

В verification report: exact SHA/tree, 878/878 без пропусков,
17/17 numerical, leak detection PASS, `missing_evidence=[]`, итоговый PASS.
Storage witness 300 и 1 800 с — PASS; пиковый объём резервирования диска:
244 349 888 и 1 466 099 888 байт соответственно. Для удлинённого сценария
используется повышенная aggregate квота тестового хранилища; это не отменяет
production limit 1 GiB. Production preparation: 12 857 578 байт peak owned,
16 976 248 reserved, 0 retained после очистки, lifecycle/cleanup retry PASS.

## Исторический Android: `11fb371`

APK из Mandatory artifact `17731217236`, SHA-256
`c14525b8887e52ba5d9f2f3d2d08f4075a25a4c8510498d1c43250566d3b4513`.
SHA-256 ZIP
`83d3191e47221b5f7e752f5a6dd06a3d62083cc39ef9106cb61b2f0e0e9acbfa`
совпадает с digest Actions. `com.daw`, versionName `0.4.1-m4`,
versionCode `3`; `libdaw_engine.so` и `liboboe.so` подтверждены как ELF64
для `arm64-v8a` и `x86_64`. SHA-256 debug-сертификата
`00c66f9cb535101d118a5b9c31a98dc0be742081befcaa94e6cc882fd1e7f7c2`.

Android 15/API 35 x86_64: отдельный чистый AVD принял APK и показал
`v0.4.1-m4 · 11fb371`. Прежняя установка была подписана другим debug-ключом;
её данные сохранены в отдельном AVD. Прогон прошёл в альбомном режиме,
1600×900, 180 dpi. Артефакты и их SHA-256 — `android-p08/SHA256SUMS`.

- Четыре JSON-пресета прошли SAF import. В M5 Export EQ изменил 440 Гц
  на −9,868 дБ; send `0,65` дал хвост на 23 320 кадров, явный ноль
  вернул побитно тот же WAV, что и EQ без send.
- Custom range «бары 1–3» ограничен концом проекта: 144 000 кадров,
  48 кГц, stereo float32, effective M5. После холодного запуска
  подтвердились Active M5, базовый Voice Status и тот же WAV.
- При недоступном cache WAV не появился до явного выбора M4.
  Экспорт M4: `Missing`, effective configuration `3`, 144 000 кадров.
  Cache восстановлен после проверки.
- Undo восстановил WAV с нулевым send, Redo — WAV с хвостом. Оба WAV
  побитно совпали со своими референсами. SHA-256 EQ/zero/custom/reopen/undo:
  `c12c040eace403b978788f401235a32f8754fb7acdeb73274f89c000c14882b5`.
  SHA-256 send/redo:
  `3e5cbe65021f3cda79fcef2b7d837b6110049d1b8fc057a6278df9a572e6af72`.
- SAF: отменены import и export, синтаксически неверный JSON отклонён
  с сообщением парсера, валидный export сохранён и прочитан. Данные проекта
  после операций совпали без учёта `updatedAt`. Ошибка чтения у стороннего
  провайдера отдельно не воспроизводилась.
- Auto: через UI сохранены калибровки Chest/Falsetto из двух клипов с
  тестовыми тонами (278/184 пригодных кадров). После холодного запуска
  Live показал «Запрошен: Авто · Действует: Авто». Два M5 Export по 5 секунд
  совпали побитно, SHA-256
  `b9fbfb7db0a388042645550958727a443a1fc3897c4dfe3688a94c6e9963e562`.
  В этом Android-проекте полосы профилей пусты: прогон проверяет UI, JNI,
  хранение и effective status, без измерения обработки authored bands.

## Исторический Android: `ff13576`

APK `ff13576` из Mandatory artifact `17687900389`, SHA-256
`75d04a430df513212dccd4a28ad876b05d10cf0777705a551ebf10cded0eb209`;
SHA-256 ZIP
`79936d4a8031916e769cbb513d25777453112a041e40a8da456c0ccc86e26e43`
совпадает с digest Actions. `com.daw`, versionName `0.4.1-m4`,
versionCode `3`, ABI `arm64-v8a` и `x86_64`.
SHA-256 debug-сертификата
`e16b86c650bb8a17408bf318487729f380e6e25e87fbaca101c37a380838d833`.
Чистая установка на Android 15 x86_64 и диалог разрешения на запись
подтверждены. После загрузки тестового проекта приложение показало
`v0.4.1-m4 · ff13576` и три ожидаемые дорожки. В `android-p08-final/`
сохранены JSON fixtures после импорта и восстановления, XML, WAV и хеши:

- SAF импортировал четыре варианта пресета. В M5 Export EQ уменьшил
  компоненту 440 Гц на 9,868 дБ, send `0,65` дал хвост на 23 320 кадров,
  явный ноль восстановил побитовое совпадение PCM с EQ без send.
- Диапазон «бары 1–3» ограничен концом проекта: 144 000 кадров, 48 кГц,
  stereo float32, effective M5. После холодного запуска тот же проект
  восстановил пресет, показал активный M5 и базовый Voice Status; новый WAV
  побитно совпал с Export явного нуля.
- При недоступном cache первый Export не сохранил WAV и показал отдельный
  выбор M4. После явного выбора получены 144 000 кадров, `Missing` и
  идентификатор effective-конфигурации `3`. Cache восстановлен.

Результаты `ff13576` не аттестуют `11fb371`. Неудачные попытки harness
(permission UI, дубликат имени, ожидание рендера и Ready) сохранены в
каталогах исходного SHA.

## Task Metrics Report

Полный [Task Metrics Report](../tasks/M5-EXECUTION.md#task-metrics-report--m5-final-completion-текущий-checkpoint)
содержит историю попыток, исходные метрики, перечень исправлений, результаты и
явные `UNKNOWN` для данных, которые не удалось установить.
