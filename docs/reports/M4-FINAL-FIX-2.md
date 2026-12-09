# M4-FINAL-FIX-2 — clocks, Record и частота проекта

Ветка `feat/m4-spec014-t8-intensity`, база `6dcd17d9d553fa18308b399645b9b24606c347ca`.
На старте локальный HEAD и `origin` совпадали, рабочее дерево было чистым.

## Первопричины и RED → GREEN

| Замечание | RED на базовом SHA | GREEN |
|---|---|---|
| 02 — односторонняя оценка | При наличии только output timestamp `autoAvailable = true`. При согласованных двух часах авто-смещение в baseline было `0` вместо `288` frames. | Без пары `autoAvailable = false`, ручные `+1 ms` дают `48` frames. Пара даёт `288` frames в сценарии живого overdub. |
| 03 — позиция дубля | При UI-позиции `416` и ручных `+48` позиция была `368`; эталон после ручной поправки — `2048`. | Тот же сценарий захвата возвращает `2048`, включая после закрытия входного stream. WAV содержит те же `64` принятых frames. |
| 04 — Record откатывает Play | Нативная команда перезапускала выход, ставила playhead `1584 → 0`, следующий блок повторял первую часть WAV. | На production `AudioEngine::startRecording` старый аргумент `0` игнорируется во время Play. Тот же выход стартовал один раз, playhead `1584 → 1584 → 3168`, следующий блок содержит вторую часть WAV с другой амплитудой. |
| 17 — scope и сохранение калибровки | Исторический JVM store с fake SharedPreferences принимал `{}`; после смены output/rate загружал запись по тому же input ID. Сессия сохраняла `autoOffsetFrames = 0` и не сбрасывала значения при отсутствии записи. | JVM проверяет A → неизвестное B → A, route/rate/profile, round-trip всех полей, reopen, отсутствие/порчу записи. Native тесты проверяют потерю `autoAvailable` при Stop/reopen, Rewind, смене route и disconnect. |
| 29 — несовместимые PCM rates | Native принимал клип 44,1 кГц поверх клипа 48 кГц; считывал input 44,1 кГц и запускал output/monitor 44,1 кГц при запросе 48 кГц. | Нативные тесты проверяют отказ до замены клипа, создания WAV и запуска несовместимого monitor. Совместимый running playback остаётся открыт и на той же позиции при отказе. |

RED для C++ получен сборкой `AudioEngine.cpp` из `git archive` с тестовым
интерфейсом Oboe; тест привязки первого кадра использует прежний JNI-контракт
`computeClipStartFrame(UI frame)`. GREEN вызывает production engine, callback,
WAV writer и расчёт позиции. Диагностика: `build/m4-fix-2/`.

## Формула

`x = (Ti − To) / 10⁹ + (C − Ci) / Ri + (Co − O) / Ro` (секунды),
`Pcapt = P + Rp × x` (project frames),
`A = llround((F − P) − Rp × x)`,
`M = llround(manualOffsetMs × Rp / 1000)`,
`clipStartFrame = max(0, F − (autoEnabled && autoAvailable ? A : 0) − M)`.

`Ci/Ti` и `Co/To` — пары frame/ns на `CLOCK_MONOTONIC`, `C` — первый
принятый input frame, `O/P` — нативная output/project привязка, `Ri/Ro/Rp` —
input/output/project rates в frames/s, `F` — native fallback. Положительный
`x` позднее `P`; положительные `A` и `M` сдвигают клип раньше. `F − A`
эквивалентно прямой позиции `Pcapt` с точностью округления. Задержка не
вычитается повторно. Правила проверки, инвалидации и сохранения —
в [Spec 010](../specs/010-latency-compensation.md).

## Численная матрица

Для первых девяти строк пары `(Ci,Ti) = (R/10,1120 ms)`,
`(Co,To) = (R/10,1100 ms)`, `Ri=Ro=Rp=R`, `C=B`,
`(O,P) = (2B,10000+2B)`, `F=Pcapt+R/25`, `now=1130 ms`.
Независимый эталон: output frame 0 слышен в 1000 ms в позиции 10000;
input frame 0 захватывается в 1020 ms. Тройки в таблице идут в порядке
ручной поправки −10 / 0 / +10 ms.

| R (Гц) | B (frames) | Эталон первого кадра | A | M | Итоговые позиции | Ошибка (frames) |
|---:|---:|---:|---:|---|---|---:|
| 44100 | 96 | 10978 | 1764 | −441 / 0 / +441 | 11419 / 10978 / 10537 | 0 |
| 44100 | 256 | 11138 | 1764 | −441 / 0 / +441 | 11579 / 11138 / 10697 | 0 |
| 44100 | 512 | 11394 | 1764 | −441 / 0 / +441 | 11835 / 11394 / 10953 | 0 |
| 48000 | 96 | 11056 | 1920 | −480 / 0 / +480 | 11536 / 11056 / 10576 | 0 |
| 48000 | 256 | 11216 | 1920 | −480 / 0 / +480 | 11696 / 11216 / 10736 | 0 |
| 48000 | 512 | 11472 | 1920 | −480 / 0 / +480 | 11952 / 11472 / 10992 | 0 |
| 96000 | 96 | 12016 | 3840 | −960 / 0 / +960 | 12976 / 12016 / 11056 | 0 |
| 96000 | 256 | 12176 | 3840 | −960 / 0 / +960 | 13136 / 12176 / 11216 | 0 |
| 96000 | 512 | 12432 | 3840 | −960 / 0 / +960 | 13392 / 12432 / 11472 | 0 |

Дополнительные случаи. `t` — общее начало времени для тестовой пары,
`—` под `A` означает `autoAvailable=false`, применяется 0. Для таких
строк ошибка считается относительно **manual-only fallback**: точность
оценки физической позиции неизвестна.

| Сценарий | `C; (O,P); F` | Input / output timestamps (frame, ms) | Эталон до manual | A | M | Финиш | Ошибка |
|---|---|---|---:|---:|---:|---:|---:|
| Разные частоты 44,1/96 → 48 кГц (helper) | `441; (0,0); 508` | `(4410,1100) / (9600,1100)` | 480 | 28 | 0 | 480 | 0 |
| Running overdub | `0; (256,2256); 2384` | `(0,t+2) / (0,t)` | 2096 | 288 | +48 | 2048 | 0 |
| Record из Stop | `0; (0,100); 100` | `(0,t+5) / (0,t)` | 340 | −48 | 388 | 0 |
| Rewind после получения пары | предыдущий anchor, новая generation | прежняя пара запрещена | 100 fallback | — | −48 | 148 | 0 |
| Новый input stream, оба timestamp отсутствуют | `0; (384,2384); 2512` | `— / —` | 2512 fallback | — | +48 | 2464 | 0 |
| Route change / disconnect | `0; (0,1000); 1000` | прежняя пара `(0,t+2) / (0,t)` | 1000 fallback | — | 0 | 1000 | 0 |
| Нет одного timestamp, stale (290 ms), противоречивый anchor, stale generation | `480; (0,0); 480` (противоречие: `O=96000`) | `(480,1010)` с отсутствующей или невалидной второй привязкой | 480 fallback | — | 0 | 480 | 0 |
| Clamp у нуля | `F=5` / `F=0` | нет | 5 / 0 fallback | — | +10 / −10 | 0 / 10 | 0 |
| Overflow placement | `F=INT64_MAX` | helper arithmetic | `INT64_MAX` | `INT64_MIN` | `INT64_MAX` / 0 | `INT64_MAX` | 0 |

При относительном дрейфе `+100 ppm` за 30 s счётчик опережает номинал на
`144` frames при 48 кГц: номинальная экстраполяция за весь дубль на столько
сдвинула бы оценку. Проверка пропускает такой ход часов, но отклоняет скачок
на `10000` frames за те же 30 s. Движок фиксирует поправку по ранней паре,
проверяет свежесть и непрерывность последующих, PCM не растягивает.

## Калибровка и частота

- Для A восстановлены `manual=-12.5 ms`, `auto=757 frames`, `autoEnabled=false`;
  для B без записи — `0 ms`, `0 frames`, `true`. После возврата A исходные
  значения восстановлены. Другая частота, output route, профиль или
  переиспользованный ID с другим устройством не наследуют запись.
- Границы manual сохраняются: −50…+100 ms. Открытие нового stream не делает
  сохранённые данные валидной парой timestamps. Если маршрут неизвестен,
  ручная поправка работает в текущей сессии без route persistence.
- Таймлайн, позиции клипов, playback, monitor и WAV take — 48 кГц.
  44,1 → 48 кГц при импорте проходит существующий вне-RT `Resampler`; 1 s тона
  1 kHz даёт 48000 frames и сохраняет 1 kHz (допуск одного перехода через ноль
  в тестовом окне). При 48 → 48 кГц bypass побитовый. Уже существующий WAV иной
  частоты надо заново импортировать: preflight отклоняет несовместимый проект
  до применения состояния, `addTrackClip` защищает активный clip slot отдельно.

## RT-аудит

В `onAudioReady` добавлены счётчики, атомарные anchors и ограниченная
целочисленная арифметика. Output публикует anchor на смене generation,
input — при первой записи полного frame в capture ring. Seek применяется на
границе output block. `getTimestamp`, `getFramesRead/Written`, monotonic time,
формула, JNI, сохранение настроек и WAV I/O — на control/worker пути.
Новых heap allocation, блокировок или ожиданий в callback нет. `HandleRegistry`
и lifecycle FIX-1 сохранены.

## Проверки и границы

| Проверка | Результат |
|---|---:|
| Release C++20, `-Wall -Wextra -Wpedantic -Werror` | 319/319 |
| ASan + UBSan, флаги `ci.yml` | 319/319 |
| TSan, флаги `ci.yml`, configure/build/ctest через `setarch "$(uname -m)" -R` | 319/319 |
| `testDebugUnitTest`, точный подсчёт JUnit XML | 152/152, 0 ошибок, падений, пропусков |
| `assembleDebug`, `clang-format --dry-run --Werror`, `git diff --check` | прошли |

По именам тестов подтверждено сохранение всех 307 исходных C++ и 147 Kotlin
тестов. Локальный APK: `app/build/outputs/apk/debug/app-debug.apk`.

HIL не проводился. Погрешность Android/USB timestamps, реальная задержка
Scarlett Solo, дрейф независимых часов, физический loopback, reconnect и xruns
требуют проверки на устройстве. Нулевые синтетические ошибки не являются
измерением аппаратной точности.

## Файлы

- `app/src/main/cpp/{AudioEngine.h,AudioEngine.cpp,JniBridge.cpp}` — native clocks,
  Record, политика частоты и JNI.
- `app/src/main/java/com/daw/audio/AudioEngineBridge.kt`,
  `app/src/main/java/com/daw/ui/{StudioApp.kt,studio/StudioSession.kt,studio/LatencyCalibrationStore.kt}`
  — UI/control path, калибровка, preflight и metadata.
- `core-dsp/{include/dsp/LatencyAlignment.h,src/LatencyAlignment.cpp,CMakeLists.txt}`
  — portable helper и host build.
- `core-dsp/tests/{AudioEngineRecordingTest.cpp,LatencyAlignmentTest.cpp,ResamplerTest.cpp,support/}`,
  `app/src/test/java/com/daw/ui/studio/LatencyCalibrationStoreTest.kt` — регрессии.
- `docs/specs/010-latency-compensation.md`, `docs/reports/{M4-FINAL-AUDIT.md,M4-FINAL-FIX-2.md}`.
