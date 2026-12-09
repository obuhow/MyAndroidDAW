# M4-FINAL-FIX-7 — инфраструктура и кандидат M4

Ветка `feat/m4-spec014-t8-intensity`; базовый SHA
`ce9612acd09d2e411567a161b638e37a237e72cd`. На старте HEAD и ветка на origin
совпадали, рабочее дерево было чистым. Логи и списки проверок:
`build/m4-fix-7/` (gitignored).

## M4-FINAL-14 — strict C++20

Закрыто до этой базы: `a02e970` добавил `CXX_EXTENSIONS OFF` к `core_dsp`
и `core_dsp_tests`. Production `AudioEngine.cpp` на Linux компилируется в
`core_dsp_tests`. Android native CMake уже требует C++20 и выключает extensions;
Oboe подключён как внешняя prefab-зависимость. Изменять CMake, CI, C++ или
параметры зависимостей для кандидата не потребовалось.

Фактические флаги: Linux GCC 11.4 (`flags.make` до, `compile_commands.json`
после), Android NDK 27.0.12077973 Clang (`compile_commands.json` обеих ABI),
host JNI — команда из журнала и драйвер FIX-6. Во всех строках собственные
исходники компилируются с `-Wall -Wextra -Wpedantic -Werror`; ниже приведены
флаги языка и профиля без путей включения, платформенных defaults и путей
вывода.

| Профиль / targets | Исторический аудит | База → кандидат |
|---|---|---|
| Linux Release, `core_dsp` / `core_dsp_tests` | `-std=gnu++20` | `-O3 -DNDEBUG -std=c++20` → те же |
| Linux ASan+UBSan, те же targets | `-std=gnu++20` | `-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1 … -g -std=c++20` → те же |
| Linux TSan, те же targets | `-std=gnu++20` | `-fsanitize=thread -g -O1 … -g -std=c++20` → те же |
| Android Debug, arm64-v8a и x86_64, `daw_engine` / `core_dsp` | Android уже strict | Два одинаковых `-std=c++20` (Gradle и CMake), `-g -fPIC` → те же |
| Диагностический OpenJDK JNI, `JniBridge.cpp` / `AudioEngine.cpp` | — | `-std=c++20 -O2 -fPIC -shared -pthread` → те же; `-Xcheck:jni` прошёл |

Статическая библиотека `core_dsp` для OpenJDK harness также собрана с
`-O3 -DNDEBUG -std=c++20 -fPIC` и строгими предупреждениями. Повторены
JNI validation, инъекции ошибки аллокации и pending exception, detached render.

## M4-FINAL-25 — версия APK

`aapt dump badging` (Android SDK Build Tools 35.0.0) для локального `assembleDebug`:

```text
package: name='com.daw' versionCode='2' versionName='0.4.0-m4-rc1'
sdkVersion:'29'
targetSdkVersion:'35'
native-code: 'arm64-v8a' 'x86_64'
```

История `app/build.gradle.kts`, теги M1–M3 и уже существующий тег M4, а также
manifest всех четырёх APK из [GitHub Releases](https://github.com/obuhow/MyAndroidDAW/releases)
дают максимальный `versionCode = 1`. Release workflow переименовывает APK по
тегу, не переписывая manifest. Отдельной схемы нумерации не было; `2` —
следующее значение. В production `StudioApp.kt` строка версии берёт
`BuildConfig.VERSION_NAME` и `BuildConfig.BUILD_GIT_SHA`; генерация подтвердила
версию кандидата и сохранение SHA (в локальном прогоне `ce9612a`, в CI
`BUILD_GIT_SHA` берётся из SHA сборки).

`applicationId`, namespace, SDK, signing configuration и схемы данных
сохранены. APK с прежним сертификатом допускает обновление с сохранением
проектов. `apksigner` показал разные сертификаты у четырёх опубликованных
debug APK и у локального кандидата. Установка CI debug APK поверх этих
публикаций с сохранением данных не подтверждена и при несовпадении
сертификата невозможна: Android проверяет подпись независимо от `versionCode`.

## M4-FINAL-26 и итоговая программная приёмка

README и CHANGELOG описывают реализованные функции M4, совместимость и
ограничение для ранее сохранённых WAV не на 48 кГц. Документы M4, тестовая
стратегия и HIL checklist ссылаются на текущие результаты и открытые проверки.
Allure указан как история `main`. В
[M4-FINAL-AUDIT §8](M4-FINAL-AUDIT.md#8-актуальный-статус-35-замечаний)
сверены все 35 ID и соответствующие FIX-отчёты.

| Проверка | Локальный результат |
|---|---|
| Release C++20, флаги `ci.yml` с `-Werror` | 341/341 |
| ASan+UBSan, флаги `ci.yml` | 341/341 |
| TSan, флаги `ci.yml`, configure/build/ctest под `setarch "$(uname -m)" -R` | 341/341 |
| Полные списки `ctest -N` | Все 341 имени и их порядок совпали с базой; отличается путь каталога сборки |
| `assembleDebug`, manifest и ABI | PASS |
| `testDebugUnitTest`, JUnit XML | 190/190, 0 failures/errors/skipped; совпали все пары класс/имя с базой |
| `clang-format --dry-run --Werror`, `git diff --check` | PASS |

Исторические PCM-матрицы T5/T8/T9/T10 не повторялись: DSP не изменялся.
Публикация и результаты CI относятся к конкретному SHA;
см. [прогоны ветки](https://github.com/obuhow/MyAndroidDAW/actions/workflows/ci.yml?query=branch%3Afeat%2Fm4-spec014-t8-intensity).

## Открытые критерии приёмки

Сверка Specs 010–014 и DoD M4: [матрица аудита §3](M4-FINAL-AUDIT.md#3-матрица-готовности-m4).
Кандидат не готов к релизу до аппаратной приёмки. В этом проходе не запускались:

- **HIL, Spec 010:** loopback на Pad 7 + Scarlett Solo 3rd Gen; фактическая
  точность auto/manual alignment, долгосрочный drift, запись поверх минуса
  с метрономом только на выходе, USB disconnect/reconnect, смена маршрута
  и screen off/on.
- **HIL, Spec 014:** 30 минут duplex при 48 кГц / 256 frames со всеми
  модулями; подтвердить 0 xruns и зафиксировать счётчики.
- **Визуальная и акустическая приёмка, Specs 011–014:** EQ и Piano Roll
  (landscape, системные панели, жесты и Undo), прослушивание SmartReverb,
  переходов пресетов/режимов unmasking и наложения дублей без артефактов.
- **Android E2E:** вызовы production JNI на Android, импорт через SAF,
  экспорт в MediaStore, обработка ошибок и отмены, сохранность проектов
  при обновлении APK с совместимой подписью. Сборка APK и OpenJDK harness
  не покрывают эти сценарии.
- **Дополнительное покрытие анализа:** измерить PitchTracker на реальном
  вокальном сэмпле против эталонной мелодии (>90% нот в пределах ±20 центов);
  дополнить FFT/LTAS проверками на белом шуме, реальном вокале и граничных
  размерах блоков. Синтетические PitchTracker-тесты и общий счётчик тестов
  не подтверждают точность на реальном вокале.
