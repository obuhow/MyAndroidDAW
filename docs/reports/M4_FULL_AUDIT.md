# M4-FULL-AUDIT — техническая приёмка MyAndroidDAW

## 1. Проверенный SHA и окружение

- Ветка `feat/m4-spec014-t8-intensity`, код `21cb7e1a237959cad8dd565b5283184e4956cee4`; интеграционная база и merge-base `33c816444a644d4beaf368841f1620a79e8418cc`. Проверялся весь проект, диапазон `33c8164...21cb7e1` использовался для выделения семи коммитов T8. Исходное дерево чистое; работа в основном каталоге.
- Linux x86_64, Ubuntu 22.04, ядро 6.8.0-149, GCC 11.4.0, CMake 4.5.1, clang-format 18.1.8, OpenJDK 21.0.13. SDK `/home/obuhow/android-sdk` из `local.properties`, NDK 27.0.12077973. В Actions другая среда: runners Ubuntu и Java 17.
- Новые каталоги CMake и журналы: `build/m4-audit/m4-audit.J6wdDT/` (gitignored). GoogleTest v1.15.2, `b514bdc898e2951020cbdca1304b75f5950d1f59`; при повторном configure использован исходник зависимости, полученный в свежем ASan-каталоге. Gradle: новый project cache, `--no-build-cache --rerun-tasks`, 47 задач выполнено. APK локального прогона с `BUILD_GIT_SHA=21cb7e1…`: SHA-256 `563478ba3205279df8ee459775031d61e572cc39c17e23967abca95ef97488fc`.

| Проверка | Результат |
|---|---|
| Release CTest, флаги CI `-Wall -Wextra -Wpedantic -Werror` | 260/260 |
| Debug CTest, `-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1` и те же warning flags | 260/260 |
| Debug CTest, `-fsanitize=thread -g -O1` и те же warning flags; configure/build/list/ctest через `setarch "$(uname -m)" -R` | 260/260 |
| `./gradlew assembleDebug testDebugUnitTest` | PASS; JUnit XML: 109 тестов, 0 ошибок, падений и пропусков |
| clang-format `--dry-run --Werror` всех `.h/.cpp` в `core-dsp` и Android native | PASS |
| `git diff --check 33c8164...HEAD` | PASS |
| GitHub Actions для SHA кода | [run 47882593257](https://github.com/obuhow/MyAndroidDAW/actions/runs/47882593257): все 5 jobs success |

Все 260 строк имён и порядковых номеров из `ctest -N` совпали между тремя профилями; различается только путь каталога.

### Происхождение опубликованных результатов

| Источник | SHA/проверка |
|---|---|
| T5 | `ae5b48ca91ab458d0619889b91735020daa28975`, [CI 47747282768](https://github.com/obuhow/MyAndroidDAW/actions/runs/47747282768) success; HIL 8/8 и счётчики 239 C++ / 102 Kotlin — историческая запись |
| T6 | `84ab00ca5110c22d398310bc31b3f9739e7e79d6`, [CI 47754802641](https://github.com/obuhow/MyAndroidDAW/actions/runs/47754802641) success; HIL 4/4 и 246 C++ / 102 Kotlin — историческая запись |
| T7 | `831e586` и `766cff099ba6d071f9c8e414e5bf3d1442e3e31d`, [CI 47819809602](https://github.com/obuhow/MyAndroidDAW/actions/runs/47819809602) и [CI 47827970842](https://github.com/obuhow/MyAndroidDAW/actions/runs/47827970842) success. 6/6 — накопленная ручная приёмка с ретестом двух пунктов, не полный повтор всех сценариев на финальном APK. SHA-256 указан владельцем; его APK здесь не перепроверялся |
| Pages Allure | [256/256](https://obuhow.github.io/MyAndroidDAW/widgets/summary.json), [run 47845244525](https://github.com/obuhow/MyAndroidDAW/actions/runs/47845244525), `086b26877ba91cb1a0f9b1aeec2473a059f62f8e`; только GoogleTest на `main`, отчёт не относится к проверяемому SHA |
| Опубликованный релиз | [`v0.4.0-m4`](https://github.com/obuhow/MyAndroidDAW/releases/tag/v0.4.0-m4), `e36d5dde408c5714bc590aa816438c9a69136ac9` на origin; debug APK SHA-256 по API `424cf5646787f611f7233ee9e3e7af992bead98daf05dd2888e623b9e0c5d741`; исторический артефакт |

CI-метаданные проверены через GitHub API по `head_sha`; успешный Android job в этих run подтверждает сборку, но не Kotlin-тесты. Ручные отметки T5–T7 не перенесены на T8.

## 2. Executive summary

**M4 не готов к закрытию:** обнаружена гонка в RT-публикации спектра, seek может теряться, а DSP даёт неверный результат при некоторых допустимых настройках и размерах блоков. Все штатные host-проверки прошли. Историческая приёмка не покрывает кандидат, длительный xrun-тест остаётся открытым.

## 3. Подтверждённые дефекты P0–P3

| ID / приоритет | Место и механизм | Последствие, воспроизводимость и доказательство | Минимальное исправление |
|---|---|---|---|
| M4-RT-01 / P0 | `core-dsp/include/dsp/RingBuffer.h:67–108,120–144,185–189`, `SpscRingBuffer::writeOverwrite/read/reset`; `AudioEngine.cpp:1410–1413,1650–1664`, callback пишет в ту же память, из которой читает JNI | Доказательство по порядку операций: при полном кольце consumer может снять старый `readIndex` и начать `copy_n`; producer копирует поверх того же `float` **до** публикации новых индексов. Даже без переполнения producer записывает старый `readIndex` обратно и может затереть прогресс consumer. `reset()` требует остановки обоих концов, но вызывается при работающем consumer. Это гонка неатомарного payload и потеря согласованности спектра; конкурентный host smoke на `float` не выдал диагностики TSan, окно доказано по владению, деградацию на устройстве не измеряли. | Использовать non-overwriting SPSC с отказом на полный буфер или bounded triple buffer целых кадров с generation/epoch; consumer сам продвигает свой индекс, сброс через владение или quiescence обоих концов. |
| M4-DSP-01 / P1 | `DynamicBiquadEQ.cpp:172–197`, `SidechainUnmasker.cpp:183–212`, обновление конфигурации сравнивает новую полосу с дефолтным хранилищем до проверки инициализации слота | Дефолтная полоса со scale 0.5, синус 1 кГц −6 dBFS: независимая host-проба дала detector −120 dB и reduction 0 в обоих процессорах. Равенство точному дефолту тоже пропускает настройку. | Безусловно инициализировать только что активированный слот; fast path применять к уже сконфигурированному. |
| M4-AUDIO-02 / P1 | `AudioEngine.cpp:456–465,1393–1396,1716–1720`, `setPlayheadFrames` и финальная запись callback используют один атомик без протокола владения | Seek теряется при порядке: callback читает позицию A → control записывает B → callback записывает A+N. `fxResetRequested_` сбросит фильтры, но B уже потеряна; воспроизведение остаётся на старом месте. Не зависит от формата WAV, подтверждено порядком операций. | Отдельная sequenced seek-команда с применением на границе блока, разделить запрос и наблюдаемую позицию; инвалидировать reduction/spectrum epoch. |
| M4-DSP-02 / P1 | `SignalPath.cpp:257–276,418–429`, Vocal quiet-gate останавливает весь detector, Keys в тихом блоке продолжает обработку | После громкого участка, intensity=0, тишины в несколько release-интервалов и тихого входа вокальная огибающая возникает из прежнего уровня; T8.2a выполнен для непрерывного сигнала, но не через паузу. Доказательство — отсутствующий вызов в quiet path; тест прогревает detector перед assert (`SignalPathTest.cpp:1079–1085`). | Обновлять detector на тихих/нулевых блоках, оставляя dry PCM; проверять первый блок после паузы. |
| M4-DSP-03 / P1 | `SidechainUnmasker.cpp:314–375,404–454`, mono/stereo: сначала просчитывается детектор всего блока, затем финальные коэффициенты применяются к началу этого же блока | На тоне target и onset key в середине 4096 frames sample 0 меняется с 0.10000 на 0.09780 при смене разбиения. Это некаузальная внутри блока обработка и нарушение Live/Export при разных размерах блока. | Применять коэффициенты только к текущим/следующим кадрам; проверить равенство PCM при разных разбиениях. |
| M4-DSP-04 / P1 | `OfflineMixdown.cpp:63–66,317,424–425,453–460`, `SignalPath.cpp:137–139`: offline допускает блок больше ёмкости SignalPath | Для блока 4800 frames render вернул success и 4800 frames с тихим суффиксом; данные теряются в рамках результата экспорта. Детерминированная host-проба API. | Отклонять либо дробить oversized блок до выделения буферов/открытия WAV. |
| M4-DSP-05 / P1 | `Resampler.cpp:139–162`, интерполяция последней фазы с нулевой при неизменном центре окна | Детерминированная host-проба 44117→48000 Гц, `sin(0.9*n)`: sample 2188 −0.49212 вместо приблизительно +0.33590. Артефакт при импорте/пересчёте частоты. | Добавить дробную крайнюю фазу 1 либо сдвигать источник при wrap; сравнить с band-limited reference. |
| M4-DSP-06 / P2 | `DynamicBiquadEQ.cpp:247–269`, zero-scale сохраняет историю peaking; `SidechainUnmasker.cpp:347–361`, обновление через 16 samples | Проба после steady 1 кГц: reduction −0 dB, следующий нулевой вход выдаёт 0.04324. Телеметрия не гарантирует dry PCM в момент zero endpoint. | Разделить шаг детектора и слышимую ветвь; обеспечить dry после рампы и проверить PCM. |
| M4-DSP-07 / P2 | `SignalPath.cpp:394–405`, `SidechainUnmasker.cpp:141–146` сбрасывает history Static Carve при gain-only обновлении | При sweep Intensity состояние фильтра начинает переход заново на каждой обновлённой ступени. Доказательство — вызов reset; слышимые щелчки требуют HIL. | Сохранять biquad state при смене gain; сравнить PCM по границам блоков. |
| M4-DSP-08 / P2 | `DynamicBiquadEQ.h:20–22`, `SidechainUnmasker.h:30–32`: `reductionScale` вставлен перед `isActive` | Старый aggregate initializer с `false` меняет scale вместо disable; `true` в генерируемом fixture (`FactorySmartReverbPresets.py:24–26`) теперь численно даёт scale 1. Новая ABI-семантика на уровне исходников не диагностируется компилятором. | Добавлять поле после `isActive` и заменить positional fixtures на именованные. |
| M4-IO-01 / P2 | `OfflineMixdown.cpp:371–376,453–471`, short read при рассчитанном `framesWanted` считается обычным EOF | При усечении исходного WAV после open экспорт заполняет недостающее тишиной и возвращает успех. Доказательство — ветви read/write и результат API; аппаратный сбой не заявляется. | Завершать ошибкой при unexpected short read; писать во временный WAV и заменять итоговый только после успешного close. |
| M4-UI-01 / P2 | `FxSheets.kt:499–507`, `StudioApp.kt:1175–1176,1211–1212`, double tap Intensity вызывает только setter | Контрольный сценарий: drag до 50% и сохранить; double tap до 100%; открыть проект без следующего редактирования. Сеттер меняет звук/state, но пропускает commit/history, поэтому сохраняется 50% и отдельного Undo нет. | Проводить Reset через один history/save commit с предыдущим значением. |
| M4-UI-02 / P2 | `AudioEngine.cpp:1106–1117,1468`, `FxSheets.kt:344–364,403–409`, reduction frame привязан к владельцу/transport, но не к ревизии стиля | Новый пресет сразу подставляет новые frequency/threshold над кадром предыдущего callback. Воспроизводится при смене Intimate Vocal → Dry Punchy между callback и чтением кадра; дошедший до UI эффект зависит от тайминга. | Маркировать кадр ревизией применённого snapshot и до совпадения отображать пустое состояние. |
| M4-VAL-01 / P2 | `StylePreset.kt:200–209`, `StudioSession.kt:744–839`, `JniBridge.cpp:814,887`: проверка версии через `toInt`, второй разбор JSON, native `isActive=true`, три публикации | `schemaVersion:4.5` принимается, отключённая полоса становится активной; callback между публикациями может принять смесь двух пресетов. Доказательство — значения и порядок вызовов. | Из одного валидированного объекта собрать полный snapshot, включая `isActive`, публиковать одной операцией. |
| M4-VAL-02 / P2 | `JniBridge.cpp:776–891`, `nativeSetStyleDynamicEq` / `nativeSetStyleUnmasking`: vectors создаются по исходным count, `GetFloatArrayRegion` использует index без проверки `GetArrayLength` и затем читает локальный `jfloat v` | При запросе двух полос и вспомогательном массиве из одного элемента JNI устанавливает исключение, а код продолжает использовать незаписанный `v` и публиковать config. Обычный Kotlin preset формирует одинаковые массивы; сценарий относится к контракту JNI, не заявляется аварией штатного пресета. | Валидировать count/mode, null и все длины перед чтением; читать в инициализированные bounded buffers, прекращать команду при JNI exception. |
| M4-RT-02 / P2 | `AudioEngine.cpp:804–808,1507–1536`, `updateTrackClip`: независимые атомики геометрии | Consumer может взять старый start и новые trim/length одного владельца при редактировании. PCM жив, но неверный участок может попасть в блок; воспроизводимость по interleaving, слышимость не измерялась. | Публиковать согласованный clip descriptor или bounded retry/skip при смене версии блока. |
| M4-CI-01 / P2 | `core-dsp/CMakeLists.txt`, `core_dsp` и `core_dsp_tests`: `cxx_std_20` без `CXX_EXTENSIONS OFF` | Свежий host configure с флагами CI генерирует `-std=gnu++20` (`flags.make`). Это нарушение strict C++20 из `AGENTS.md`; Android явно выключает расширения. | Выключить расширения в host-конфигурации обоих targets; перепроверить флаги каждого профиля. |
| M4-CI-02 / P2 | `.github/workflows/ci.yml`, `release.yml`, `allure-pages.yml`: Android job только `assembleDebug`; release повторяет Release CTest и сборку APK; Allure импортирует только GoogleTest XML | Регрессия Kotlin/cross-layer может пройти job и попасть в релиз, в Pages отсутствуют Kotlin и привязка к APK. Воспроизведение: просмотр зарегистрированных шагов и открытого отчёта; 109 Kotlin получены отдельно локально. | Запускать JUnit на PR и release gate, публиковать результаты с кодовым SHA; прикреплять в релиз проверенный APK и его хеш. |
| M4-REL-01 / P2 | `app/build.gradle.kts:30–31`, `defaultConfig`; `.github/workflows/release.yml`, имя APK по тегу | APK этапа именуется `v0.4.0-m4`, но версия пакета в сборке `0.1.0`, code 1. По имени файла и системным сведениям получают разные версии; code не различает обновления. Тег M4 уже опубликован на другом SHA. | Согласовать versionName / возрастающий versionCode с новым тегом; проверять манифест и SHA собранного APK до публикации. |
| M4-DOC-01 / P3 | `CHANGELOG.md`, `Unreleased`; `README.md`, секция M4/QA | Нет сводки M4 T1–T8; `132` относится к раннему DSP-набору, Allure на `main` не показывает финальные 260+109. Воспроизводится сравнением файлов, Pages и таблицы выше. | Внести M4 в changelog и подписать область/ревизию каждого счётчика. |

## 4. Неподтверждённые гипотезы

Аппаратные щелчки, underrun и визуальные артефакты не следует выводить из зелёных host-тестов или из анализа компоновки. Ниже перечислены критерии их проверки.

- Гипотеза «Static Carve всегда пуст из-за `.data()`»: JNI использует `std::vector`, а не `std::array`. Для пустого vector на проверяемом libc++ нет основания считать указатель обязательно ненулевым. Тем не менее `AudioEngine::setStyleUnmasking` полагается на указатель, а не на count: задать его явно и проверить через JNI на устройстве.
- Ветвь `AudioEngine.cpp:1383–1389` заполняет буфер как float stereo даже при другом формате/канальности: это неверное правило размера, но штатный builder запрашивает float stereo с format conversion. Достижимость из поддерживаемой конфигурации не подтверждена. Проверить negotiation/error mocks до классификации как аварии.
- Публикация некоторых параметров отдельными атомиками, вызовы `metronome_.reset()` при Rewind и identity/epoch при рестарте требуют отдельного Android стресс-прогона. Гонка lifetime PCM из этого факта не следует.

## 5. Проверенные архитектурные инварианты

- В host-цель CMake входят все 19 `.cpp` из `core-dsp/src`, без SDK/Oboe; Android отключает сборку host-тестов, линкует тот же `core_dsp` и регистрирует оба native `.cpp`. Android configure-guard проверяет перечень из 15 ранее выделенных `.cpp` и наличие `ReductionPublication.h`; оставшиеся `Mixer`, `WavFile`, `OfflineMixdown`, `OverdubEngine` зарегистрированы, но не входят в этот явный список. Android использует C++20 без расширений и передаёт strict warning flags.
- В CI для TSan `setarch -R` используется при build/test (а значит и discovery), configure выполняется напрямую. Локальный аудит применяет его также к configure по требованию задачи. Отсутствие race reports в тестах `core-dsp` не свидетельствует о безопасности JNI, Oboe и Android callback.

### Native DSP

| Область | Что установлено статически и host-набором |
|---|---|
| ChannelEq / BiquadFilter | Clamp частот/усилений с fallback для non-finite, безопасная частота относительно Nyquist; TDF-II с раздельными задержками L/R. `setParams` переконфигурирует только при изменении; host state follow проверяет сохранение при компактизации Live-списка. Bypass не обязан прогревать историю: отдельно проверить re-enable на том же владельце, коэффициентный скачок и сохранение пользовательских настроек через M2/M3. |
| DynamicBiquadEQ / SidechainUnmasker | Лимит 8 полос, finite clamp для scale `[0,2]`. T8.1 фактическое dB-ослабление умножается на scale **до** отсечки depth/maxReduction; сторона Keys ограничивает настроенный dynamic max до −18 dB. `StyleIntensityScalesActualDynamicReductionBeforeLimit` проверяет эту последовательность; 200% не гарантирует удвоения уже насыщенного cut. T8.2a для непрерывного входа покрыт `DynamicDetectorTracksThroughZeroIntensity`; крайние случаи M4-DSP-01/02/06. |
| StereoReverb / SmartReverb | `StereoReverb.cpp`, `kFixedDiffuserFeedback = 0.5`, общий wet-код используется `SmartReverb::processWetStereoInPlace`. Границы comb/allpass — по длине заранее подготовленных delay lines. Существующие прогоны 397 Hz, bounded SmartReverb и хвоста обоих видов с нулевым send/между клипами зелёные. Это не общий инвариант пиков при произвольном многодорожечном суммировании. Smart pre-delay относится к wet, dry PDC не нужен. |
| MasterLimiter / SignalPath / OfflineMixdown | Мастер-лимитер finite-sanitizes samples при обработке, ceiling и release валидируются, мгновенная linked атака и release без lookahead. Общий `SignalPath`: сумма клипов → вокальный dynamic EQ / ChannelEq → gain/pan и send → unmask общей шины Keys от dry Vocal → return → limiter. Live дополнительно накладывает click, RefTone и DAC clamp. Штатные parity-тесты совпадают на своих входах; M4-DSP-03/04 ограничивают вывод. Для выключенного limiter `std::clamp` в callback сам по себе не санитайзер NaN. |
| FftAnalyzer / VoiceAnalyzer / PitchTracker | FFT radix-2, оконная нормализация и finite guards для сэмплов/магнитуд, LTAS и problem zones. VoiceAnalyzer и PitchTracker работают вне RT; host-синусы проверяют MPM/YIN и переход к MIDI/cents. Пограничные sample rates, очень длинное медиа и эталонный реальный вокал — отдельные проверки. |
| OverdubEngine / latency | Отдельного production `LatencyCompensator.cpp` нет: расчёт offset/позиции take в `OverdubEngine::computeClipStartFrame` и `AudioEngine::computeClipStartFrame`, timestamp в native monitoring/control, ручной offset в frames. Host-проверки не измеряют физический round-trip. |
| WAV reader/writer, WavImporter, Resampler | WAV RIFF PCM24/Float32, mono/stereo и padding проверяются host fixtures; экспорт открывает файл вне RT. Импорт/resample за callback; M4-DSP-05 и M4-IO-01. Для NaN/Inf нельзя переносить локальные guards FFT/limiter на весь граф: нужны cross-layer пробы с Float32 WAV и bypass. |
| Mixer, Metronome, TempoGrid, InputRouter, RingBuffer | Фиксированный предел 16 дорожек; mix/master и pan, mono/stereo routing, click и frame/grid transformations имеют отдельные host-проверки. Обычный SPSC capture не ждёт consumer при заполнении; overwrite-режим для спектра имеет иной контракт и дефект M4-RT-01. |

### RT call graph и владение

- `AudioEngine::onAudioReady` → **input**: Oboe getters (чтение полей), `accumulateChannelIndependence`, `InputRouter::routeToInterleaved`, `captureBuffer_.write`, атомики peak/error/drop. Writer живёт отдельно. **Output**: сброс DSP по флагу, параметры EQ/limiter, захват `audioReaders_`, сбор clip views/overlaps, проверка track generation, чтение `StyleSnapshot`, `SignalPath::process` и перечисленные выше insert/bus/limiter ветви, spectrum tap, `Metronome::mixIntoStereo`, RefTone/clamp, transport/meters/reduction публикации, освобождение reader guard.
- Обе стороны режут `numFrames` на блоки до 4096, interleaved scratch до 8192 samples, 16 clip slots на дорожку, 16 дорожек. Спектральное кольцо — `1 << 18` float. `SignalPath` и reverb delay lines подготовлены вне callback; в просмотренных ветвях штатной конфигурации нет heap allocation, mutex, waits, JNI, файлов и `getTimestamp`. Есть bounded расчёт коэффициентов и сброс preallocated delay lines; стоимость на целевой платформе не измерена. `getTimestamp` (`AudioEngine.cpp:1861`) расположен вне callback.
- `StyleSnapshot` — SPSC triple buffer с atomic exchange/acquire-release и ownership слотов. Kotlin `engineLock` сериализует style writers и доступ к handle; export копирует под управляющей синхронизацией и рендерит вне callback. Три публикации в одном apply сериализованы между control-командами, но не образуют одну аудиотранзакцию.
- `ReductionPublication`: отдельные bounded frames per slot и Keys, transport epoch и owner generation проверяются при публикации/получении; Kotlin перепроверяет generation и отбрасывает неполные/невалидные показания. Это не style revision. Spectrum stamp отдельный атомик от PCM: он не подтверждает, что весь считанный диапазон принадлежит тому же кадру/слоту; M4-RT-01.
- Удаление/смена владельца сначала unpublish PCM, затем перемещает `unique_ptr` в retired; `seq_cst` reader counter и pointer loads создают барьер перед reap (`AudioEngine.cpp:624–718,1463–1467,1773–1777`). Stop закрывает поток до reaping, перестройка подготавливает scratch/DSP до запуска. Seek не освобождает PCM, но имеет отдельную гонку позиции; slot generation защищает identity, а не цельность clip geometry. При смене проекта проверить пустой проект, повторное использование slot, Stop/restart с активной телеметрией на Android.

### Kotlin / JNI и Compose

- Сопоставлены сигнатуры style setters, reduction/spectrum getters и export в `AudioEngineBridge.kt` и `JniBridge.cpp`: `Long/jlong`, `Int/jint`, `Boolean/jboolean`, `Float/jfloat`, arrays/strings передаются соответствующими JNI типами. APK подтверждает сборку, не разрешение каждого символа ART. `StudioSession` сериализует тяжёлые suspend-команды через `commandMutex` и доступ к handle через `engineLock`; Android audio thread эти блокировки не использует. Экспорт обрабатывает native error response и Kotlin exception, но не распознаёт скрытый short read.
- `ProjectStore` читает отсутствующие FX/role/intensity с defaults, роль Other и intensity 100% для старого проекта; сохраняет новое значение через `ProjectStyleIntensityJson`. Проверки `StyleIntensityPersistenceTest` покрывают restore/Undo по модели, не double tap на живом экране. A/B восстанавливает мастер-реверб в общем тракте; Clear и повторное применение сбрасывают bypass через control; проверять apply → A/B → Clear → Undo/Redo и смену проекта без сохранения runtime-only A/B на APK.
- `FxSheets.kt`: общая кривая, обычный и fullscreen используют актуальные callbacks через `rememberUpdatedState`, `pointerInput(Unit)`, `consume()` после touch slop, предусмотрены double tap и один edit commit при завершении drag. Reset Intensity — исключение M4-UI-01. По `LaunchedEffect` смена параметров/трека отменяет старый poll, шаг `delay(34)` даёт максимум ~29.4 Hz на poll; main transport может иметь другую частоту. Fullscreen защищён `safeDrawing`; порядок слоёв, жесты с прокруткой/отменой и размеры в landscape — HIL required.
- Detector level в UI — measured dBFS из native envelope, а не вычисление из эффекта или пика дорожки; отдельные L/R для Vocal, Keys mono key, Static Carve показывает applied gain, detector для него неприменим. Нет кадра/невалидное значение не следует рисовать как фактический ноль. `TrackEqTelemetryTest` проверяет очищение stale frames, bypass, static/missing state и раздельные данные; M4-UI-02 остаётся.

### Четыре factory-пресета

| Пресет | Что проверено / что ещё нужно подтвердить |
|---|---|
| Intimate Vocal | Dynamic Vocal + dynamic Keys, SmartReverb. Fixture из JSON проверяет wet level и nominal-threshold DSP; HIL на голосе после T8 не было. |
| Wide Ambient | Dynamic de-ess, Static Carve, SmartReverb; fixture wet. JSON задаёт decay 3.5 с против 2.8 в Spec 014. |
| Dry Punchy | Две Vocal bands (150 и 3000 Гц), dynamic Keys, `smartReverb.enabled=false`; threshold fixture покрывает изменённые полосы. Значение decay 0.6 внутри отключённого модуля не задаёт master StereoReverb, так что его decay остаётся определён проектом. |
| Vintage Warmth | Static Carve и SmartReverb, wet fixture. Generic static path покрывает 0–200% на PCM/GR (scale применяется к gain до санитизации); нужен отдельный acceptance с asset через Kotlin/JNI, ролями, A/B при 0/100/200%, с хвостом и Export. JSON содержит decay 2.0 с против 1.8 в Spec 014; nominal test не эквивалентен сквозной приёмке. |

## 6. Пробелы автоматического покрытия

- Профили CI не гоняют Compose instrumentation, APK lifecycle и физическое USB audio. Нужны отдельные host-проверки ошибок native/JNI и instrumented smoke-тест основных жестов; сценарии с реальным звуком оставить HIL.
- Не автоматизировано подтверждение соответствия тега, версии APK, целевого SHA CI, списка тестов и идентификатора HIL-артефакта. Текущий `release.yml` допускает тег без предшествующих sanitizer jobs того же SHA.
- T9: точная версия (4, не дробь и не строка), отсутствие/формат метаданных, неизвестные ключи, `null`, пропущенные и выключенные секции, пустая/8/9 полос, нечисла/NaN/Inf, границы freq/Q/ratio/depth/times, `isActive` и стабильное индексирование. Сопоставить диапазоны парсера, JNI, native clamps и UI; проверять конечный результат, не только успешный parse. Для каждого отказа проверить rollback целого пресета и отсутствие записи Undo.
- T9: M2/M3 fixtures без role/intensity, неизвестная роль, повреждённый проект/несуществующий WAV, stale и truncated JNI telemetry, size mismatch JNI, протокол apply/export при одновременных командах, invalid range/output failure, проверка, что существующий файл экспорта переживает ошибку. Сквозной тест четырёх пресетов должен измерять PCM и значения детектора на реальных входах рядом с порогом, а не повторять production mapping как oracle.
- DSP: разбиение callback `1/15/16/17/256/4096/>4096`, начальный блок после паузы, reset через Stop/Seek, NaN/Inf с отключёнными FX, диапазоны экстремальных float, повторный prepare, смена sample rate; для FFT/Pitch отдельно reference вокал. Для spectrum — конкурентный тест переполнения, reset и slot/epoch switch, а не только последовательный API.

## 7. Отложенные аппаратные проверки

**HIL required**, Xiaomi Pad 7 + Scarlett Solo 3rd Gen, новый APK с записанными SHA и SHA-256:

1. 30 минут при фактических 48 кГц / 256 frames, все модули, 0 xruns; записать настройки, route/format/burst и счётчики до/после по `docs/HIL_CHECKLIST.md`.
2. Loopback для overdub + click (click только на выходе); замер auto/manual compensation и take alignment, переподключение USB/смена маршрута, сворачивание/возврат, отзыв разрешения.
3. Четыре пресета, A/B и Clear во время игры, 0/100/200%, 100→0→100%; Mute/Solo, переиспользование слота, Stop/Seek, смена проекта, рестарт потока; хвост Send=0, прослушивание Live/Export на том же фрагменте и проверка отсутствия щелчков.
4. Обычный/fullscreen EQ и Pitch Roll: landscape, системные панели HyperOS, прокрутка и отмена жеста, двойной тап, один Undo на drag, читабельность графика/порога/уровня детектора на разных размерах и font scale.
5. Вокал с известной мелодией: критерий M4 §6.4 — >90% нот в пределах ±20 центов; одних синусов недостаточно.

## 8. Расхождения документации

- `ARCHITECTURE.md` §§6.3–6.4 описывает 4-line FDN и lookahead; текущие `StereoReverb` и `MasterLimiter` — comb/allpass и zero-latency stereo peak соответственно, как уже зафиксировано в changelog M3. §§2.2 и 6.5 описывают расчёт коэффициентов вне callback; это не соответствует текущему покадровому управлению динамическими фильтрами.
- `M4_SMART_MIXING.md` §6.5 упоминает миграцию style v3→v4; Spec 014 §5 описывает самостоятельную версию style JSON и сохранение версии проекта. Migrating M2/M3 `project.json` через defaults и импорт style v3 — разные критерии.
- `M4_SMART_MIXING.md` §§2/3 и Spec 014 §7: опубликованные таблицы и примеры отстают от JSON (например, Dry Punchy 200 Гц против 150/3000 Гц, decay Wide Ambient/Vintage Warmth; пример Intimate Vocal §§5.2 содержит пороги до T8.3). Режим dry preset в реализации наследует master StereoReverb, условие «0.6 с» документа явно не реализовано. Нужна согласованная таблица: намеренная перенастройка или требование исправления.
- `UI_DESIGN.md` §7.1 задаёт общий polling ~30–60 Hz, Spec 014 §8 для EQ telemetry — не чаще 30 Hz. В `FxSheets.kt` соблюдён более строгий локальный интервал. T8 readout/fullscreen и конкретное invalid state стоит описать в UI spec; `UI_DESIGN.md:229` требует семантики редактирования, нарушенной Reset Intensity.
- `TEST_STRATEGY.md` L2/L3 и §4 задаёт `clang-tidy`, `detekt`, Kotlin на PR и общий Allure. Проверенные workflows имеют clang-format, нативные sanitizer jobs, Android assemble и отдельный GoogleTest Allure; перечисленных static-analysis jobs и Kotlin в Pages нет.
- `HIL_CHECKLIST.md` — шаблон M1; требования xrun и связка M4 описаны в Spec 014 и M4 DoD, а не закрыты этим шаблоном. T5–T7 не утверждают, что выполнено длительное испытание.

## 9. Декомпозиция исправлений

1. RT: публикация spectrum и epoch; отдельная sequenced transport/clip command. Регрессии с управляемым interleaving.
2. DSP: новая полоса, тишина и continuity в T8; отдельно causal Sidechain, offline block limit и resampler/WAV.
3. T9: входные контракты пресетов / проекта / JNI и атомарность применения; каждый отклонённый ввод должен оставлять предыдущий стиль работоспособным.
4. Compose: revision telemetry и Reset/history, UI-тесты sheet/fullscreen.
5. CI/release: строгий host toolchain, Kotlin gate, привязка APK, Allure и HIL к коду; актуализация README/changelog/архитектуры.

## 10. Рекомендация по готовности к релизу

Не закрывать M4 на основании исторического тега, Pages или старых HIL. Провести приёмку исправленного кандидата на одном фиксированном SHA с полным набором host-тестов и новым HIL-протоколом, включая 30 минут без xruns. Документирующий коммит аудита не меняет проверенный код.
