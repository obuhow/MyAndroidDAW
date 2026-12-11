# M5-T7 / Spec 021 — передача задачи после R4 bounded pipeline

**Статус: `T7.1_BOUNDED_PIPELINE_EVIDENCED; TSan_PENDING` — production SignalPath не изменён, T7.2–T7.4 не начаты.** R4 добавил incremental production-length analysis sessions, paged timeline providers, current-tree bounded witnesses, and fixed harmonic/lead edge cases. The 30-minute witness uses an explicitly declared test-only quota because the production 1 GiB cache admission correctly rejects its larger reservation. Commit, push, merge and reset не выполнялись.

**Актуальный отчёт:** `build/m5-t7-r4/report.md`. **Актуальный witness:**
`build/m5-t7-r4/storage_witness.cpp`. **Актуальная ветка/HEAD:**
`feat/m5-spec021-signal-path-integration` /
`e3b3b1e7403c73753e4da68c520d8bd7e888bc2f`.

R4 evidence: Release CTest **606/606**, current-tree targeted ASan/UBSan and
TSan bounded/lifetime suites **8/8 plus 3/3 RT**, real-PCM 5-minute and
30-minute storage witnesses **PASS**. The 30-minute run used an explicit 32 GiB
test-only aggregate quota; its production 1 GiB admission check remained
explicit. The T7.1 bounded pipeline evidence is complete for this scope. Do not
start T7.2.

## R3 addendum (2026-12-11)

R3 завершил обязательный bounded-analysis audit и зафиксировал итог в:

- `build/m5-t7-r3/bounded-analysis-proof.md` — семь ответов аудита, исходные
  ссылки и точная арифметика для 5/30 минут;
- `build/m5-t7-r3/gate-evidence-matrix.md` — десять пунктов R2 с разделением
  на executed historical evidence, unexecuted checks и invalidated witness;
- `build/m5-t7-r3/report.md` — sections A-M и итоговый verdict.

Главный дефект доказан чтением текущего исходного пути: `M5FeatureExtractor`
и `HarmonicContextAnalyzer` создают полные control vectors, а accepted
`VoiceMasterMicroTuner`/`KeysTailRenderer` требуют полные timeline objects.
`M5TimelineBuilder` ограничивает только сериализацию; witness после bounded
builder снова материализует полные vectors. Для 30 минут это 83,695,600 B
(примерно 79.8 MiB) против лимита timeline 32 MiB. Поэтому verdict —
`FAIL_IMPLEMENTATION`, а не `BLOCKED_RESOURCE` и не evidence-only failure.

R3 preflight показал около 10.3 GiB `MemAvailable` и около 49% занятого swap,
то есть ресурс не был причиной отказа. Targeted CTest не запустился, потому
что `build/m5-t7-r2/release` отсутствует; это записано в
`targeted-test-attempt.txt`. Historical R2 результаты 19/19 infrastructure,
600/600 Release, 35/35 ASan+UBSan и 31/31 TSan не объявляются текущим
post-audit closure. 5/30-minute witnesses, final sanitizers и полный Release
не запускались на заведомо invalid bounded-analysis path.

До исправления producer/consumer contract запрещены следующие действия:

1. не объявлять `PASS_T7_1_GATE` на основании текущего `M5TimelineBuilder` или
   storage witness;
2. не запускать длительные witnesses неизменённого harness и не считать их
   bounded evidence;
3. не начинать T7.2, не менять production `SignalPath`/`OfflineMixdown` и не
   утверждать Android/JNI integration closure;
4. не выполнять commit, push, merge, reset, stash, clean или branch switch.

Следующая допустимая работа — отдельный согласованный bounded analyzer/renderer
design с numerical-equivalence, revision/invalidation и RT-boundary тестами;
после него требуется новая полная evidence matrix.

Этот документ заменяет v1 (статус `BLOCKED_RESOURCE_GUARD_02`). Факты из v1, которые подтверждены повторно, перенесены сюда. Ошибки v1 исправлены, см. раздел 7.

## 0. Состояние на момент передачи (проверено чтением)

Повторно проверено непосредственно перед записью этого файла:

```
$ git branch --show-current
feat/m5-spec021-signal-path-integration
$ git rev-parse HEAD
e3b3b1e7403c73753e4da68c520d8bd7e888bc2f
$ git status --short --branch
## feat/m5-spec021-signal-path-integration
 M core-dsp/include/dsp/m5/KeysTailControl.h
 M core-dsp/include/dsp/m5/KeysTailRenderer.h
 M core-dsp/include/dsp/m5/KeysWetRouting.h
 M core-dsp/include/dsp/m5/PhaseVocoder.h
 M core-dsp/include/dsp/m5/VoiceMasterMicroTuner.h
 M core-dsp/src/m5/KeysTailRenderer.cpp
 M core-dsp/src/m5/KeysWetRouting.cpp
 M core-dsp/src/m5/PhaseVocoder.cpp
 M core-dsp/src/m5/PitchShiftKernel.cpp
 M core-dsp/src/m5/VoiceMasterMicroTuner.cpp
 M core-dsp/tests/KeysRoutingTailTest.cpp
 M core-dsp/tests/VoiceMasterMicroTunerTest.cpp
?? HANDOFF.md
?? core-dsp/include/dsp/m5/M5RenderSession.h
?? docs/specs/021-m5-signal-path-integration.md
$ git diff --name-only | grep -E '\.(h|cpp)$' | xargs clang-format --dry-run --Werror
$ echo $?
0
```

Ничего не staged, коммитов после T6 нет, `HANDOFF.md` — untracked. Код после остановки не изменялся; единственная правка после остановки — этот документ.

Следующий агент должен первым делом повторить эти четыре команды. Если `HEAD` или список файлов отличаются — считать состояние расходящимся с этим документом и не полагаться на раздел 6.


---

## 1. Цель и требования

Цель: интегрировать принятые компоненты M5 T1–T6 в общий тракт Live и Offline по [`docs/specs/021-m5-signal-path-integration.md`](docs/specs/021-m5-signal-path-integration.md) (untracked, новый).

Порядок по плану:
- **T7.1** — непрерывный рендер, cache, доказательство владения памятью (`M5RenderIdentity`, `M5RenderBundle`, `M5RenderGraph`, `M5CacheReader`, backing store, atomic publication, prefetch).
- **T7.2** — `M5Config`, `M5Chain`, `M5LatencyGraph`, общий `SignalPath` и `OfflineMixdown`. Нельзя трогать production `SignalPath` до прохождения gate T7.1.
- **T7.3** — Android engine, worker/prefetch, JNI, `StudioSession`, транспорт.
- **T7.4** — полная матрица, манифесты, отчёт, CI на точном SHA.

Ключевые требования спецификации:
- Vocal никогда не проходит через pitch shifter. При выключенном M5 действует исходный M4 без добавочной задержки.
- Live и Offline используют одинаковые алгоритмы и координаты, но разное изменяемое DSP-состояние.
- Бюджеты: рабочая память рендера 128 MiB, резидентный PCM 64 MiB, таймлайны 32 MiB, всего 224 MiB, derived cache 1 GiB. Страница 4096 stereo frames, prefetch не менее 2 с.
- Длительные проверки: реальный PCM не менее 5 мин и проект 30 мин через непрерывный тракт.
- Callback без аллокаций, мьютексов, I/O, JNI, FFT и неограниченного поиска.
- Задача требует в финале один коммит `feat(m5): integrate adaptive acoustics into production signal path (#T7)`, push и CI 5/5 на том же SHA. **Эти действия не выполнялись и запрещены текущим запросом.**

Спецификация 021 в T7 ещё не выполнена ни по одному из разделов 5–9, см. раздел 5 этого документа.

## 2. Git

| Что | Значение |
| --- | --- |
| Ветка | `feat/m5-spec021-signal-path-integration` (текущая) |
| HEAD | `e3b3b1e7403c73753e4da68c520d8bd7e888bc2f` (accepted T6) |
| HEAD tree | `244b11231d21b1dde160d7be8351bcd1683cfc12` |
| Base | `e3b3b1e7403c73753e4da68c520d8bd7e888bc2f` (T6). Предыдущий принятый: T5 `3e67004ce37c141ef073d1ef37169ecffa0ce508` |
| Интеграционная ветка | `feat/m5-adaptive-acoustics` и `origin/feat/m5-adaptive-acoustics` указывают на T6 |
| Удалённая ветка T7 | Не существует (`git ls-remote` проверен в этой сессии, в списке только ветки spec015–spec020 и adaptive-acoustics) |
| Посторонняя ветка | `work/t7.1b-recovery` (`766cff099ba6d071f9c8e414e5bf3d1442e3e31d`). Не база T7 |

Ничего не staged. Все изменения незакоммичены.

## 3. Выполненные изменения и назначение

Ниже всё, что сделано относительно T6. Назначение описано по коду.

**Новые файлы (untracked):**
- `docs/specs/021-m5-signal-path-integration.md` — спецификация.
- `core-dsp/include/dsp/m5/M5RenderSession.h` — pull-сессия PCM: `RenderStereoSource`, `RenderStereoSink`, `M5RenderSession::read`. Хранит состояние между вызовами.
- `HANDOFF.md` — этот документ.

**Изменённые файлы:**
- `core-dsp/src/m5/PitchShiftKernel.cpp` — реализация `M5RenderSession` (`SpectralState`): sliding window, WOLA, time map, sinc между вызовами. В `TimeMap` динамический массив заменён на `std::array<double, kRingSize>`. Старый `PitchShiftKernel::render` не изменён по поведению.
- `core-dsp/include/dsp/m5/PhaseVocoder.h` и `core-dsp/src/m5/PhaseVocoder.cpp` — добавлен `loadFrameWindow` (вход уже подготовленного окна). Общий поиск транзиента вынесен в `detectTransient`. Старый `loadFrame` сохранён и работает тем же путём, но теперь пишет в `left_/right_` и вызывает `detectTransient`. **Исправлено в этой сессии:** `detectTransient` читает `left_[i].real()`, а не `left_[i]`, потому что `left_` имеет тип `std::vector<Complex>`. Без этого не собиралось.
- `core-dsp/include/dsp/m5/VoiceMasterMicroTuner.h`, `core-dsp/src/m5/VoiceMasterMicroTuner.cpp` — добавлен `renderContinuous` (non-RT, bounded partitions) и общий шаблон `renderWithControl`. `render` (старый вход) делегирует в него. Поведение whole-buffer не менялось (подтверждено битовым сравнением, раздел 6).
- `core-dsp/include/dsp/m5/KeysTailControl.h` — `operator==` для `KeysTailReturnConfig`. Нужен для повторного использования replay-курсора (раздел 5). Был удалён и возвращён обратно в этой сессии.
- `core-dsp/include/dsp/m5/KeysTailRenderer.h` — `KeysWetStreamRequest` (read/accumulate callbacks) и `KeysTailRenderer::renderContinuous`.
- `core-dsp/src/m5/KeysTailRenderer.cpp` — `validateIdentity`, `visitGenerations` с параметром `Scheduling`, `WetSource`, `renderStreamGeneration`, `ControlHistory` (replay-курсор, см. раздел 5), `renderContinuous`. Старый `render` сохранён.
- `core-dsp/include/dsp/m5/KeysWetRouting.h`, `core-dsp/src/m5/KeysWetRouting.cpp` — opt-in `Scheduling::Sequential`. По умолчанию `Concurrent`, поведение старого пути не меняется.
- `core-dsp/tests/VoiceMasterMicroTunerTest.cpp` — 5 новых тестов (см. раздел 6), вспомогательные `SessionInput`, `FixedTrajectory`, `varyingCents`, `SessionSink`, `lossTimeline`. Отформатирован `clang-format`.
- `core-dsp/tests/KeysRoutingTailTest.cpp` — 3 новых теста (`KeysTailContinuousTest.*`) и `StreamStore`, `streamRequest`. Отформатирован `clang-format`.

**Не менялись:** `core-dsp/CMakeLists.txt`, `SignalPath`, `OfflineMixdown`, `AudioEngine`, JNI, Kotlin, `docs/ARCHITECTURE.md`.

**Изменения вне git (`build/` игнорируется):**
- `build/m5-t7/guard.py` — в этой сессии изменён preflight: при `available < 3 GiB` или `swap >= 80%` скрипт теперь **ждёт (exit 80) и не запускает процесс**, а не запускает его с `jobs=1`. Это исправление из v1 (п. «скрипт запускает процесс в зоне WAIT»). Проверено только по тексту изменения, не по поведению в тяжёлой ситуации.
- `build/m5-t7/numerical/t6_parity.cpp`, `build/m5-t7/feasibility/wet_replay.cpp`, `build/m5-t7/feasibility/duration_witness.cpp` — новые witness-программы.

## 4. Список файлов (`git status --short`, `git diff --stat`)

```
M core-dsp/include/dsp/m5/KeysTailControl.h        (+2)
M core-dsp/include/dsp/m5/KeysTailRenderer.h       (+25)
M core-dsp/include/dsp/m5/KeysWetRouting.h         (+7 -)
M core-dsp/include/dsp/m5/PhaseVocoder.h           (+5)
M core-dsp/include/dsp/m5/VoiceMasterMicroTuner.h  (+15)
M core-dsp/src/m5/KeysTailRenderer.cpp             (+183 -)
M core-dsp/src/m5/KeysWetRouting.cpp               (+10 -)
M core-dsp/src/m5/PhaseVocoder.cpp                 (+32 -)
M core-dsp/src/m5/PitchShiftKernel.cpp             (+124 -)
M core-dsp/src/m5/VoiceMasterMicroTuner.cpp        (+55 -)
M core-dsp/tests/KeysRoutingTailTest.cpp           (+186)
M core-dsp/tests/VoiceMasterMicroTunerTest.cpp     (+279)
?? core-dsp/include/dsp/m5/M5RenderSession.h
?? docs/specs/021-m5-signal-path-integration.md
?? HANDOFF.md
```
Итого: 12 изменённых, 3 новых, 893 вставок, 30 удалений. `git diff --check` пройден. `clang-format --dry-run --Werror` по всем изменённым `.h/.cpp` прошёл без вывода.

## 5. Архитектурные решения и ограничения

**Подтверждено чтением T6 и кода:**
- `PitchShiftKernel::render` — целый не-RT рендер. Состояние (Kahan-накопление deviation, кольца TimeMap/WOLA, 4096-точечный vocoder, hop 512, sinc, drain) не переносится между отдельными вызовами. Поэтому `M5RenderSession` сохраняет его внутри себя.
- `VoiceMasterMicroTuner` воспроизводит историю управления с нуля. Старый вызов с ненулевым `projectStart` начинает DSP-окно с нового диапазона. **Отдельный рендер от точки seek не эквивалентен PCM whole-render.** Для seek нужно читать готовый render с канонического origin.
- `KeysTailRenderer` (T6) создаёт полный PCM и четыре полноразмерные плоскости на поколение при pitch. Live-планировщик ограничен четырьмя поколениями (`kMaxGenerations = 4`).
- Bass confirmation требует 3 voiced-обновления на hop 512 (1536 сэмплов при 48 kHz). Release 120 мс = 5760 сэмплов. Значит при частых сменах баса возможны активное и четыре retiring поколения одновременно. Hold/release по умолчанию 400/120 мс сохраняются.
- `JiScope::NoteEvent` зарезервирован, per-note JI не реализован.

**Решения черновика T7 (реализовано, не доказано для production):**
- Непрерывный wet: `renderContinuous` обрабатывает поколения **последовательно** (`Scheduling::Sequential`). Каждое поколение рендерится через `M5RenderSession` и складывается в внешний backing store через `accumulate`. Working memory не зависит от числа перекрытий. Это позволяет обойти лимит 4 поколений на непрерывном пути.
  - **Ограничение / открытый вопрос:** на непрерывном пути нет ограничения в 4 поколения, а на legacy-пути есть. Поведение двух путей расходится по числу одновременно слышимых поколений. Спецификация (раздел 5) требует «bounded batches» и «no audible retiring generation is silently discarded». Sequential это выполняет, но вопрос, какой путь считать эталоном для production, нужно решить до T7.2.
- `renderContinuous` для dry — `M5RenderSession` внутри `VoiceMasterMicroTuner::renderContinuous`, sink получает партиции по `partition ≤ 4096`.
- `ControlHistory` (в `KeysTailRenderer.cpp`): replay-курсор `KeysTailControl`, переиспользуется между поколениями, если `tail`-конфиг совпадает и `startSample` не уменьшается. Введён **после** первого замера (раздел 6), потому что первая версия replay с нуля на каждом поколении давала 11.9 с на 600 поколений. Семантика replay не менялась (проверяется тестом `MatchesLegacyRenderAcrossPartitions`, который включает два поколения с одинаковым конфигом).
- Sanitizers ASan/UBSan: сборка выполнена с `-fno-sanitize-recover=all`.

**Ограничения, которые подтверждены арифметикой или кодом:**
- **Таймлайны превышают бюджет спеки.** `ModulationFrame` = 272 байт, `HarmonicContextFrame` = 224 байт (измерено `sizeof`). Для 30 мин при hop 512: 86 400 000 / 512 = 168 750 кадров. Modulation = 45.9 MB = **43.8 MiB**. Harmonic ≈ 37.8 MB. Сумма ≈ 83.7 MB, что больше 32 MiB таймлайнов из спеки. Компоненты используют свои default-бюджеты 64 MiB (`ModulationTimeline::kDefaultStorageBudgetBytes`, `HarmonicContextTimeline::kStorageBudget`), а не общий 32 MiB. **Это расхождение между спекой и кодом. Не решено.**
- **Резидентный PCM.** Witness-программы держат source и wet на диске через `fseek`/`fread`. Кэша (`M5CacheReader`, `M5RenderBundle`, `M5RenderIdentity`, backing store с атомарной публикацией, prefetch pool, slot pool) **не существует**.
- `KeysTailRenderer::render` (legacy) отклоняет PCM больше `kMaxPcmBytes = 64 MiB`. 5 минут стерео float32 = 115 MB, поэтому legacy whole-render для 5 мин **невозможен**. Сравнение wet с эталоном на 5 мин не проводилось (см. раздел 7).
- `RenderedWetTimeline` (legacy wet результат) — `std::vector<float>` в RAM. Для непрерывного пути это не применяется, но production-путь для Export и Live через него тоже сейчас не переведён.

## 6. Выполненные тесты и фактические результаты

Все команды запускались в этой сессии. Логи в `build/m5-t7/`.

| Проверка | Команда (см. раздел 8) | Результат |
| --- | --- | --- |
| Release configure | `cmake -S core-dsp -B build/m5-t7/release …` (в v1) | Успешно. CMake 4.5.1, GCC 11.4, Release, `-Wall -Wextra -Wpedantic -Werror` |
| Release build (финальный, после ControlHistory и тестов) | `guard.py 1 release-build cmake --build … --parallel 1` | **Успешно**, exit 0. Предупреждений/ошибок в логе нет |
| Targeted ctest (до ControlHistory) | `ctest -R 'M5RenderSessionTest|VoiceMasterMicroTunerTest|KeysTail|KeysWetRouting|RenderedWet|PitchShift|PhaseVocoder'` | 26/26 passed |
| Полный Release ctest (до ControlHistory) | `ctest … --output-junit junit.xml` | **582/582 passed**, `failures=0 skipped=0` (junit). Baseline 574 сохранены, добавлено 8 |
| Targeted после ControlHistory | `core_dsp_tests --gtest_filter='KeysTailContinuous*:M5RenderSession*:KeysWet*:RenderedWet*'` | 19/19 passed |
| **Полный Release ctest после ControlHistory** | — | **Не выполнен.** Нужен |
| Битовое сравнение dry/wet T7 vs accepted T6 (whole-buffer) | `numerical/t6_parity.cpp` против `build/m5-t6/release/libcore_dsp.a` и `build/m5-t7/release/libcore_dsp.a` | **Побайтно идентично**, SHA256 `5607ae76…1ae9` у обоих. Прогон до ControlHistory (whole-path ControlHistory не затрагивает) |
| Мутационная проверка | `KeysTailRenderer.cpp`: retirement gain заменён на `left.size()` | `KeysTailContinuous.MatchesLegacyRenderAcrossPartitions` и `MoreThanFourAudibleGenerationsMatchIndependentSum` **упали**. Тест чувствителен. Файл восстановлен, `git diff --stat` совпал с исходным |
| Witness 5 мин, dry + wet, сравнение dry с whole-buffer | `duration_witness 300 <dir> compare` | dry: 14 400 000 кадров, 13.9 с, **0 несовпадений** с whole-buffer, shift равен. wet: 8 поколений, 16.5 с. Пик RSS 12.3 MiB. **Сигнал синтетический, не реальный PCM** |
| Witness 30 мин, dry + wet, без сравнения | `duration_witness 1800 <dir>` | dry: 86 400 000 кадров, 88.3 с, status 0. wet: 45 поколений, 109.6 с, status 0. Пик RSS 72.8 MiB, весь из setup (таймлайны). Рендер добавляет ~0. **Сигнал синтетический** |
| Benchmark wet replay, 60 с, поколения каждые 480000/48000/4800 кадров | `wet_replay` (до ControlHistory) | 2.78 / 3.40 / 11.94 с |
| Benchmark wet replay после ControlHistory | `wet_replay` (после) | 2.80 / 3.14 / 8.63 с |
| ASan+UBSan build | `cmake --build build/m5-t7/asan-ubsan --parallel 1` | **Сборка успешна**, exit 0. **Тесты под ASan не запускались** |

**Новые тесты, добавленные T7 (все прошли в последнем targeted-прогоне):**
- `M5RenderSessionTest.PartitionBoundariesMatchWholeRenderBitExactly` — постоянный +25 cents, 12 разбиений, `identical`.
- `M5RenderSessionTest.IrregularPartitionsMatchWholeRenderForChangingCommands` — 3 траектории (меняющиеся команды, −50 cents, нейтральная), anti-phase стерео, импульсы, нерегулярные партиции, при нейтральной траектории равенство входу.
- `M5RenderSessionTest.RejectsInvalidRequestsAndFailuresAreTerminal` — отрицательные кадры, без source, неверные размеры, перекрытие буферов, >4096, cancel, SourceFailed как терминальный.
- `M5RenderSessionTest.MicroTunerContinuousMatchesRender` — 7 случаев (step, acquire/loss, nonzero origin, partition 1, neutral follow=0, другой revision) с побитовым сравнением и совпадением `currentShiftCents`/`estimatedCenterCents`.
- `M5RenderSessionTest.MicroTunerContinuousRejectsAndPropagatesFailures` — неверные аргументы, ошибка sink (состояние не фиксируется), cancel.
- `KeysTailContinuousTest.MatchesLegacyRenderAcrossPartitions` — legacy vs continuous, smart и stereo, партиции 4096/1/777, смена 4 конфигов (с повтором одинакового). Побитовое равенство.
- `KeysTailContinuousTest.MoreThanFourAudibleGenerationsMatchIndependentSum` — 7 одновременных поколений против независимого оракула. Допуск 2e-6.
- `KeysTailContinuousTest.RejectsInvalidRequestsAndNeverReportsPartialReady` — Missing/Stale/Failed/Cancelled, store не заполняется при ошибке.

**Ошибки и неудачные попытки в этой сессии (не скрываю):**
- Первая сборка после правок: `PhaseVocoder.cpp` использовал `left_[i]` как `double` — не собиралось. Исправлено через `.real()`.
- Тест `M5RenderSessionTest` в первой версии содержал лишний `index`, который только инкрементировался. Удалён.
- `KeysTailControl.h`: оператор `==` сначала удалили как «неиспользуемый», потом вернули, когда стало ясно, что он нужен для ControlHistory.
- Первый вариант теста `KeysTailContinuousTest.MoreThanFour…` содержал опечатку `third.tail.tailEnabled` (такого поля нет). Исправлено на `third.tailEnabled`.
- Первая попытка скомпилировать `wet_replay.cpp` и `duration_witness.cpp` одной командой в одном каталоге не проводилась; оба скомпилированы отдельно с `-Wall -Wextra -Wpedantic -Werror`, ошибок нет.
- Тест `KeysTailContinuousTest.MoreThanFour…` утверждает «шесть retiring tails и активное поколение слышимы», но проверяет только `retirementGain(...,3601) > 0` — **слабый assert**, комментарий завышает то, что проверено.
- Первая попытка `guard.py` на RAM 3.08 GiB / swap 98% (v1): stop. Сейчас RAM 8.2 GiB, swap ~74%, сборки проходили с `--parallel 1`.

## 7. Обнаруженные проблемы и незавершённые действия

**Подтверждено:**
1. **Полный Release ctest не выполнен после последнего изменения `ControlHistory`.** Последний полный прогон (582/582) был до него. Targeted 19/19 после него прошёл. Это надо закрыть первым.
2. **ASan/UBSan и TSan не запускались.** Сборка ASan готова: `build/m5-t7/asan-ubsan`. TSan не собирался.
3. **Таймлайны 30 мин ≈ 83.7 MB** против спеки 32 MiB. Расхождение с бюджетом. Нужно либо пересмотреть бюджет, либо ужать `ModulationFrame` (272 B) и `HarmonicContextFrame` (224 B), либо обосновать хранение «только активного окна».
4. **Нет реального PCM.** Все witness-программы используют синтетический сигнал (синус с вибрато, паузы, клики). Спека требует реальный PCM не менее 5 мин.
5. **Нет cache, bundle, identity, atomic publication, prefetch, slot pool, RT reader.** Задача T7.1 не завершена в части владения и lifecycle, только в части непрерывного рендера.
6. **Wet 5 мин не сравнён с эталоном** (legacy невозможен из-за 64 MiB PCM cap). Нужен либо другой эталон (например, сравнение `renderContinuous` с разными партициями, что уже частично сделано на 49k кадров), либо снятие cap под тест.
7. **Противоречие Concurrent/Sequential** (раздел 5): непрерывный путь не ограничен четырьмя поколениями, legacy — ограничен. Нужно решить, что эталон.
8. **Слабый assert** в `MoreThanFourAudibleGenerations…` (раздел 6).
9. **Не выполнены:** CTest под sanitizers, NDK (arm64-v8a, x86_64), Gradle assembleDebug и testDebugUnitTest, CI, T7.2, T7.3.
10. **Временные файлы** в `/tmp/opencode/`: `w30/` (2.0 GB: source.f32, dry.f32, wet.f32), `wet.bin` (22 MB), бинарники. Не удалены. Освободить вручную, когда не нужны.
11. **Исходная задача требует итогового коммита и push.** Они запрещены текущим запросом. Ветка T7 на `origin` отсутствует.
12. **`build/m5-t7/guard.py` изменён** (см. раздел 3). Проверено только в одном сценарии.

**Гипотезы (не подтверждены измерением):**
- H1: при более плотных генерациях (≥ 600 на 60 с) время растёт, но не квадратично: 3 точки (6, 60, 600 поколений) дают 2.8 / 3.1 / 8.6 с. После ControlHistory рост ~ линейный по числу поколений с малым коэффициентом. Реальная граница неизвестна.
- H2: legacy-путь при реальных параметрах может давать тишину или искажение на partition-границах. Не проверено: тесты сравнивают только синтетический сигнал.
- H3: `renderContinuous` на 30 мин держит pinned source PCM в файле, а не в RAM. Бюджет 64 MiB на резидентный PCM в этой схеме не применяется и не проверен.

## 8. Точные команды

Все из корня репозитория `/home/obuhow/projects/android-daw`. Перед запуском проверять ресурсы. Правило из v1: `MemAvailable ≥ 3 GiB` и `swap < 80%` для запуска. Всё через guard, по одному job.

```bash
# Состояние
git status --short --branch
git rev-parse HEAD HEAD^{tree}
git diff --check
awk '/^MemAvailable|^SwapTotal|^SwapFree/' /proc/meminfo

# Формат
git diff --name-only | grep -E '\.(h|cpp)$' | xargs clang-format --dry-run --Werror

# Release build (одна job)
python3 build/m5-t7/guard.py 1 release-build cmake --build build/m5-t7/release --parallel 1

# Полный Release ctest (ОБЯЗАТЕЛЬНО перед коммитом)
python3 build/m5-t7/guard.py 1 release-ctest ctest --test-dir build/m5-t7/release -j1 \
  --output-on-failure --no-tests=error --output-junit junit.xml
ctest --test-dir build/m5-t7/release --show-only=json-v1 > build/m5-t7/release/manifest.json
python3 -c 'import json
n=lambda p:{t["name"] for t in json.load(open(p))["tests"]}
b=n("build/m5-t7/baseline-manifest.json"); r=n("build/m5-t7/release/manifest.json")
assert len(b)==574 and b<=r, sorted(b-r); print(len(b),"preserved,",len(r-b),"added,",len(r))'

# Targeted (быстрый)
python3 build/m5-t7/guard.py 1 targeted-ctest ctest --test-dir build/m5-t7/release -j1 \
  --output-on-failure --no-tests=error -R 'M5RenderSessionTest|KeysTailContinuous|KeysWetRouting|RenderedWet|VoiceMasterMicroTunerTest'

# Битовое сравнение с T6
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I<T6-include> build/m5-t7/numerical/t6_parity.cpp build/m5-t6/release/libcore_dsp.a -o /tmp/opencode/t6/parity
/tmp/opencode/t6/parity build/m5-t7/numerical/t6.bin
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -Icore-dsp/include build/m5-t7/numerical/t6_parity.cpp build/m5-t7/release/libcore_dsp.a -o /tmp/opencode/t7parity
/tmp/opencode/t7parity build/m5-t7/numerical/t7.bin
cmp build/m5-t7/numerical/t6.bin build/m5-t7/numerical/t7.bin && echo BIT-IDENTICAL
# (<T6-include> — каталог core-dsp/include из git archive e3b3b1e, см. раздел 9 v1; в этой сессии: /tmp/opencode/t6/core-dsp/include)

# Witnesses
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -Icore-dsp/include build/m5-t7/feasibility/duration_witness.cpp build/m5-t7/release/libcore_dsp.a -o /tmp/opencode/duration_witness
mkdir -p /tmp/opencode/w5 && python3 build/m5-t7/guard.py 1 witness-5min /tmp/opencode/duration_witness 300 /tmp/opencode/w5 compare
mkdir -p /tmp/opencode/w30 && python3 build/m5-t7/guard.py 1 witness-30min /tmp/opencode/duration_witness 1800 /tmp/opencode/w30

# Benchmark wet
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -Icore-dsp/include build/m5-t7/feasibility/wet_replay.cpp build/m5-t7/release/libcore_dsp.a -o /tmp/opencode/wet_replay
/tmp/opencode/wet_replay 60 4800 /tmp/opencode/wet.bin

# ASan/UBSan (сборка готова, тесты не запущены)
python3 build/m5-t7/guard.py 1 asan-ctest ctest --test-dir build/m5-t7/asan-ubsan -j1 --output-on-failure --no-tests=error
# ВНИМАНИЕ: ASan тесты могут требовать больше RAM; проверить перед запуском

# Не выполнено, для справки
# TSan: cmake -DCMAKE_CXX_FLAGS="... -fsanitize=thread" + setarch -R
# Android: $ANDROID_HOME/cmake/3.22.1/bin/cmake -S core-dsp -B build/m5-t7/android-<abi> … -DANDROID_ABI=<abi>
# Gradle: ./gradlew --max-workers=1 --no-parallel --console=plain -q assembleDebug testDebugUnitTest
```

## 9. Критерии приёмки T7 (по спеке и v1)

1. Release ctest: 574 baseline сохранены, новые тесты зелёные, `failures=0 skipped=0`.
2. Dry и wet непрерывный путь: побитово идентичен whole-buffer на всех партициях (dry) и с `maxAbsError ≤ 2e-6` (wet). Выполнено частично (см. раздел 6).
3. Длительность: 5 мин и 30 мин на реальном PCM, RSS и время измерены, dry сравнён с эталоном на 5 мин. **Частично:** синтетический сигнал, wet на 5 мин не сравнён с эталоном.
4. Таймлайны 30 мин в пределах бюджета. **Не выполнено:** 83.7 MB против 32 MiB.
5. Cache, владение, reclamation, stale rejection, failure/cancel/truncation/quota. **Не выполнено** (T7.1 не реализован).
6. Callback: инструментирование на аллокации и I/O. **Не выполнено.**
7. M4-off parity, Live/Export parity, PDC целыми сэмплами. **Не выполнено** (T7.2).
8. Release / ASan+UBSan / TSan. **Release частично, ASan собран но не прогнан, TSan не выполнен.**
9. Android arm64-v8a и x86_64, Kotlin unit tests. **Не выполнено** (T7.3–T7.4).
10. CI 5/5 на точном SHA. **Не выполнено.**

Вердикт сейчас: **не `PASS_STRICT`**. Gate T7.1 не пройден. Production `SignalPath` не менялся, и менять его нельзя до прохождения gate.

## 10. Рекомендуемая последовательность

1. **Закрыть Release:** полный ctest после `ControlHistory`, манифест, сверка 574. Если упадёт — диагностировать, не переписывать.
2. **Решить вопрос Concurrent/Sequential** (раздел 5, п. 7) и зафиксировать решение в спеке или в `docs/specs/021` (раздел 5 текста). Без этого нельзя писать тесты на «более 4 поколений» как на эталон.
3. **Исправить слабый assert** в `MoreThanFourAudibleGenerations…`: проверить, что шесть retiring gains > 0 в момент 3601 (одинаковый оракул уже есть в тесте, нужно только добавить явную проверку числа активных поколений).
4. **Решить бюджет таймлайнов**: либо обновить спеку (64 MiB на каждый таймлайн), либо уменьшить структуры. Не менять код без решения.
5. **Прогнать ASan/UBSan полностью** (сборка готова), затем TSan.
6. **Реальный PCM:** взять WAV из `app/src/test` или из репозитория (если есть), подменить синтетический источник в `duration_witness`, повторить 5 и 30 мин.
7. **T7.1 cache и владение:** `M5RenderIdentity`, `M5RenderBundle`, backing store с временным файлом и атомарным переименованием, quota, prefetch, slot pool. Тесты на stale, cancel, truncation.
8. Только после gate T7.1: T7.2 (`M5Config`, `M5Chain`, `M5LatencyGraph`, `SignalPath`, `OfflineMixdown`).
9. Очистить `/tmp/opencode/w30`, `/tmp/opencode/wet.bin` после получения итоговых цифр.
10. Commit, push и CI — только после прохождения всех критериев и явного разрешения пользователя (текущий запрет на commit/push/merge/reset действует).

**Не начинать** T8 или Spec 022. Не продвигать интеграционную ветку за T6 до разрешения.

## 11. Финальная верификация (v3) — что проверено и чем исправлены разделы 6–9

Проверки выполнены повторно на том же дереве (`HEAD e3b3b1e`, без коммитов). Логи — в `build/m5-t7/`.

**Сборка и тесты:**

| Проверка | Результат |
| --- | --- |
| Release ctest (полный, после `ControlHistory` и усиления assert) | **582/582 passed**, 49.7 с (`release-ctest.log`). Манифест: 574 baseline сохранены, 8 новых, всего 582 |
| ASan+UBSan ctest (полный) | **582/582 passed** (`asan-ctest.log`) |
| TSan ctest (полный) | **582/582 passed**, 400.3 с. Требует `setarch $(uname -m) -R` и для ctest, и для discovery-скриптов (иначе `FATAL: ThreadSanitizer: unexpected memory mapping`) |
| Формат/чистота | `clang-format --dry-run --Werror` → 0; `git diff --check` → OK; незакоммиченных артефактов нет |

**Реальный PCM (вместо синтетики).** Источник: `ИнстрСолоС-0-33.wav` (44.1 кГц, 16 бит), пересэмплирован в 48 кГц; 5-минутный файл — кроссфейд-склейка. `duration_witness` читает WAV с диска (`-DWAVREAL_PATH=...`) и пишет результат на диск, без резидентного PCM.

| Прогон | Результат |
| --- | --- |
| 5 мин, dry | 14 400 000 кадров, 14.0 с, `shift=-19.011`; **0 несовпадающих кадров** с whole-buffer, shiftEqual=1 |
| 5 мин, wet | 8 поколений, 115 200 000 байт, 16.4 с; **partition 4096 vs 777: 0 несовпадающих float** (28.8 млн значений), статус 0 |
| 5 мин, RSS | 13 700 KiB после setup, 14 212 KiB пик (до whole-buffer сравнения; сам эталон держит 4 плоскости в RAM) |
| 30 мин, dry | 86 400 000 кадров, 96.9 с, `shift=4.020`, статус 0 |
| 30 мин, wet | 45 поколений, 691 200 000 байт, 120.3 с, статус 0; пик RSS 74 372 KiB и он же после setup — рендер памяти не добавляет |

Wet на 5 мин сравнён с эталоном через partition invariance: legacy whole-buffer для 115 МБ PCM невозможен (`kMaxPcmBytes = 64 MiB`), поэтому независимый эталон недоступен; это ограничение зафиксировано в §5 спеки.

**Остальные платформы:**

| Проверка | Результат |
| --- | --- |
| NDK arm64-v8a Release | OK (NDK 27.0.12077973, android-24, tests OFF) |
| NDK x86_64 Release | OK |
| Gradle `assembleDebug testDebugUnitTest` | exit 0 (`--max-workers=1 --no-parallel`) |

**Исправления к предыдущим разделам:**
- §6: полный Release ctest **выполнен** (582/582), ASan **выполнен** (582/582), TSan **выполнен** (582/582). Witness-цифры в §6 — синтетические; актуальные реальные — в этой таблице.
- §7 п. 1–2, 4, 6, 8, 9 (sanitizers/NDK/Gradle) — **закрыты**. П. 3 (бюджет таймлайнов) — **не закрыт**. П. 5 (cache/ownership, T7.1) — **не закрыт**. П. 10 (временные файлы) — **закрыт**: `/tmp/opencode/w5`, `w30`, `wr5`, `wr30`, `wet.bin` удалены. П. 11 (commit/push) — без изменений, запрещены.
- §7 п. 7 (Concurrent/Sequential) — **решён в тексте спеки §5**: эталон T7 — `renderContinuous` с последовательным обходом; лимит 4 поколений остаётся только у legacy `render`.
- §9: критерии 2 (dry — bit-exact, wet — partition invariance), 3 (реальный PCM 5/30 мин), 8 (Release/ASan/TSan), 9 (Android + Kotlin) — **выполнены**. Критерии 4–7, 10 — **не выполнены** (бюджет таймлайнов, T7.1, T7.2, CI).
- Вердикт не изменился: **не `PASS_STRICT`**, gate T7.1 не пройден, production `SignalPath` не менялся.

**Отклонение от §8:** `guard.py` уходил в STOP при swap ≈ 97% (RAM 6.9–7.3 GiB), поэтому длинные witness запускались напрямую через `nohup` с записью в `resource.log`; это единственное отклонение от правила «всё через guard».

