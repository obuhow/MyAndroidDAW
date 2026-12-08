# M4-INTEGRATION — интеграция кандидата и локальная приёмка

## Интеграция

- Исходная ветка: `feat/m4-spec014-t8-intensity`, принятый SHA
  `f5cc12d2ca737182cbda610f45d2a3e3f0cf7b4a`.
- Целевая ветка: `feat/m4-spec014-smart-mixing`, до интеграции
  `33c816444a644d4beaf368841f1620a79e8418cc`.
- Локальная и удалённая исходные/целевые ветки до интеграции совпадали с
  указанными SHA; рабочее дерево было чистым. `merge-base` был равен
  исходному целевому SHA; отношение веток — целевая является предком исходной
  (0 целевых коммитов только в target, 42 коммита только в source).
- Выполнен `git switch`, `git pull --ff-only` целевой ветки и
  `git merge --ff-only feat/m4-spec014-t8-intensity`.
- Результат fast-forward — `f5cc12d2ca737182cbda610f45d2a3e3f0cf7b4a`.
  Дерево интеграции совпало с принятым кандидатом; cherry-pick, squash,
  rebase, merge-коммит и переписывание истории не применялись.
- Коммиты T8–T10, AUD и FIX-1…FIX-7 сохранены. Архивные ветки и документы
  M5/M6/M7 не изменялись. Исходная ветка сохранена до HIL-приёмки.
- Дополнительный production-код не менялся. Этот отчёт — документационная
  запись интеграции.

## Программная проверка интеграционной ревизии

Проверки выполнены на `f5cc12d2ca737182cbda610f45d2a3e3f0cf7b4a`.
Флаги C++ соответствовали `.github/workflows/ci.yml`.

| Проверка | Результат |
|---|---|
| Release, strict C++20, `-Wall -Wextra -Wpedantic -Werror` | 341/341 CTest |
| ASan + UBSan | 341/341 CTest |
| TSan configure/build/ctest через `setarch "$(uname -m)" -R` | 341/341 CTest |
| CTest names/order | Все 341 совпали с сохранённым FIX-7 Release-списком во всех трёх профилях |
| `assembleDebug` | PASS |
| `testDebugUnitTest`, подсчёт JUnit XML | 190 тестов, 24 suites, 0 failures/errors/skipped |
| `clang-format --dry-run --Werror` | PASS |
| `git diff --check` | PASS |

DSP-код в этой fast-forward интеграции не менялся; исторические PCM-матрицы
T5–T10 повторно не запускались. Финальный APK имеет package
`com.daw`, `versionName=0.4.0-m4-rc1`, `versionCode=2`, ABI `arm64-v8a` и
`x86_64`. SHA-256 файла локального APK приведён в manifest резервной копии.

## Аудит замечаний и подпись APK

По программному аудиту закрыты все 35 замечаний M4-FINAL-AUDIT; актуальная
таблица статусов и ссылки на доказательства находятся в
[M4-FINAL-AUDIT §8](M4-FINAL-AUDIT.md#8-актуальный-статус-35-замечаний).
Все отчёты [FIX-1…FIX-7](M4-FINAL-FIX-1.md) присутствуют в истории и рабочем
дереве. Это не закрывает аппаратные и Android E2E критерии.

- Локальный debug APK: SHA-256 сертификата
  `8b6291708d6bab8182938c028fe1d730f5a41c5719149c7b4e637b572adf576d`.
- Опубликованный APK релиза `v0.4.0-m4`
  (`MyAndroidDAW-v0.4.0-m4-debug.apk`): SHA-256 сертификата
  `176e1878f4c42cfd2e876f59339d7772d77286c68e3c6ddb1e0898bcdc49abf3`.
- Сертификаты различаются: локальный кандидат нельзя установить обновлением
  поверх этого опубликованного APK. Сохранение пользовательских данных при
  обновлении на устройстве не проверялось. Не удалять установленное приложение
  без отдельной резервной копии пользовательских проектов.
- Артефакты workflow GitHub доступны в UI Actions, но прямое скачивание
  архивов требует авторизации (публичный API вернул HTTP 401); сертификат
  APK из workflow artifact в этой среде поэтому не удалось проверить.
- Подготовка стабильной подписи будущих APK остаётся отдельным пунктом
  подготовки релиза. Signing configuration и ключи не менялись и не
  генерировались.

## Резервное копирование и очистка

Перед очисткой полный прежний `build/` и `app/build/` сохранён в
`~/projects/android-daw-backup/20261208T161349Z-m4-integration/build.tar.gz`.
Архив — 3,0 ГБ; SHA-256 проверен через `SHA256SUMS`. В
`build.tar.gz` сохранены исходные PCM/CSV/harness-материалы, журналы и прочие
диагностические файлы. В `final-evidence/` того же каталога отдельно сохранены
финальный APK, все 24 JUnit XML, логи проверок и CTest JSON-списки.
`final-evidence.SHA256SUMS` проверен. Опубликованный APK M4 также сохранён
рядом с архивом; `BACKUP-MANIFEST.sha256` проверен.

До очистки `build/` занимал 11 186 991 104 байта, `app/build/` —
293 969 920 байт. После проверки резервных копий эти два каталога
воспроизводимых сборочных материалов удалены (gross: 11 480 961 024 байта,
около 10,69 GiB). Резервная копия с доказательствами занимает 3 815 993 344
байта (около 3,56 GiB); ожидаемое чистое освобождение после резервирования —
около 7 664 967 680 байт (7,14 GiB). `.gradle`, `local.properties`,
локальный Android SDK, пользовательские WAV/проекты и архивные ветки не
удалялись. Чужие OpenCode worktree оставлены без изменений. Другие
`cmake-build-*` каталоги сохранены.

## CI и публикация ветки

CI для принятого исходного SHA `f5cc12d2ca737182cbda610f45d2a3e3f0cf7b4a`
завершился успешно: 5/5 jobs. После push интеграционной ветки с отчётом
ревизия `ee7f45ad8eae8f325818e2e3037e3f276ee7a301` также прошла все 5/5 jobs,
включая Kotlin unit tests: [workflow run 48108076935](https://github.com/obuhow/MyAndroidDAW/actions/runs/48108076935).
В нём опубликованы артефакты [app-debug-apk](https://github.com/obuhow/MyAndroidDAW/actions/runs/48108076935/artifacts/16188799957)
и [kotlin-junit-xml](https://github.com/obuhow/MyAndroidDAW/actions/runs/48108076935/artifacts/16189182102).
Интеграционная ветка опубликована обычным push без force push. Список
workflow запусков ветки доступен в
[GitHub Actions CI](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml?query=branch%3Afeat%2Fm4-spec014-smart-mixing).

## Открытые критерии M4

M4 остаётся кандидатом в релиз, не объявляется полностью принятым. HIL сейчас
недоступен. Открыты:

- Android JNI/SAF/MediaStore E2E;
- FFT/LTAS на белом шуме, реальном вокале и граничных размерах блоков;
- PitchTracker на реальном вокале против эталонной мелодии;
- физический latency loopback и drift;
- запись поверх минуса;
- USB disconnect/reconnect;
- 30 минут duplex 48 кГц/256 без xruns;
- визуальная и акустическая HIL-приёмка.
