# M5-T7.3b.1-A — Recovery Checkpoint

- **Base SHA:** `5e2cde0f90fbfcc01dee78d0aafde5843de0166d`
- **Ветка:** `feat/m5-spec021-signal-path-integration`

Архитектор предварительно принял чекпоинт A: вспомогательные API `core-dsp` и их целевые тесты. Интеграция в `AudioEngine` относится к чекпоинту B; T7.3b.1 остаётся открытым.

## Изменённые файлы

- `core-dsp/include/dsp/SignalPath.h`
- `core-dsp/include/dsp/m5/M5RenderCoordinator.h`
- `core-dsp/include/dsp/m5/M5RenderWorker.h`
- `core-dsp/src/SignalPath.cpp`
- `core-dsp/src/m5/M5RenderCoordinator.cpp`
- `core-dsp/src/m5/M5RenderWorker.cpp`
- `core-dsp/src/m5/M5SignalPath.cpp`
- `core-dsp/tests/M5BreathGlueRtSafetyTest.cpp`
- `core-dsp/tests/M5RenderCoordinatorTest.cpp`
- `core-dsp/tests/M5SignalPathTest.cpp`
- `docs/handoff/HANDOFF-T7.3B1-A.md`

## Найденные дефекты и исправления

1. `detachM5()` оставлял заимствованные ссылки и статус `Ready`. Блочный флаг мог повторно включить отсоединённую конфигурацию после освобождения её ресурсов. Теперь detach очищает ссылки, сбрасывает статус в `Disabled` и обнуляет добавленную задержку. Повторное включение требует свежего `configureM5()`.
2. Деактивация теряла путь освобождения active/retiring-записей, если worker ещё не подтвердил остановку, и могла подменить `ResourceLimited` статусом `Pending`. Теперь записи сразу исключаются из активации; они освобождаются сразу либо по stop-barrier для точной пары identity/generation. Более новый запрос и его статус сохраняются.
3. `waitForStoppedForTest()` мог зависнуть на неизвестной паре identity/generation или вернуть `false` при начале shutdown, пока активная работа ещё не остановилась. Теперь предикат под mutex проверяет очередь stop-barrier и точную пару в active/pending. Ожидание не извлекает барьер из очереди.

## Новые API

`dsp::SignalPath`:

```cpp
void detachM5() noexcept;
void setM5BlockEnabled(bool enabled) noexcept;
[[nodiscard]] bool m5Applied() const noexcept;
```

`dsp::m5::M5RenderCoordinator`:

```cpp
bool deactivateAtStoppedBoundary() noexcept;
[[nodiscard]] const PublishedBundle *requestedBundle() const noexcept;
[[nodiscard]] const M5RenderBundle *readyResources() const noexcept;
[[nodiscard]] std::uint64_t aggregateBytes() const noexcept;
```

`dsp::m5::M5RenderWorker`:

```cpp
bool waitForStoppedForTest(const M5RenderIdentity &identity, std::uint64_t generation);
```

`m5Applied()` означает, что готовая топология M5 разрешена для блока. Если зависимость M5 недоступна для конкретного блока, фактическая обработка может использовать M4 fallback. `setM5BlockEnabled(false)` не отсоединяет конфигурацию и не прекращает заимствование её ресурсов.

## Владение, время жизни и порядок вызовов

- Координатор владеет render-бандлами; `SignalPath` заимствует источники PCM, провайдеры и контексты из конфигурации. Их владельцы должны пережить последнее чтение callback и `detachM5()`. Рабочие снимки и резервы удерживаются до stop-barrier соответствующей generation, даже если callback уже остановлен.
- `requestedBundle()` и `readyResources()` возвращают заимствованные представления для управляющего потока. Получать их заново после мутаций координатора. `readyResources()` доступен только для текущей записи в `Ready`; после активации использовать `activeResources()`. `aggregateBytes()` отражает учтённые резервы, в том числе ещё не освобождённые записи.
- На управляющем потоке закрыть output stream и доказать тишину callback. Затем вызвать `SignalPath::detachM5()`, после него — `M5RenderCoordinator::deactivateAtStoppedBoundary()`. Флаг остановки транспорта сам по себе недостаточен. Деактивация снимает callback-зависимость, но не заменяет stop-barrier worker.
- Перед новым запуском сверить текущий запрос, identity, generation, полноту `Ready` и частоту 48 кГц. На той же остановленной границе активировать бандл и вызвать `SignalPath::configureM5()` после `SignalPath::prepare()` и после каждой повторной подготовки пути. При непригодной конфигурации выполнить detach → deactivate и оставить M4.
- В callback допустимы блочный флаг M5 и установка позиции сэмпла. Pump (`advance()`), смена владения, деактивация и остановка/join worker выполняются вне callback. Тестовый wait вызывать после submit и до извлечения соответствующего stop-barrier: `true` означает, что барьер наблюдался в очереди; для неизвестной или уже извлечённой пары возвращается `false`.

## Выполненная верификация

- **Release build: PASS.** Host build, `-Wall -Wextra -Wpedantic -Werror`, максимум два job.
- **Targeted CTest: PASS, 89/89**, `-j1`. Покрыты повторная конфигурация после detach, M4 fallback, сохранение нового `Ready`, освобождение по stop-barrier, generation и переключение блочного флага без alloc/free.
- **Stop-barrier: PASS, 100/100** повторов `H_WorkerHasOnePendingSlotAndCooperativeStopBarrier`.
- **Регистрации CTest:** 651. `clang-format` на изменённых строках и `git diff --check`: PASS.

Команды, выполненные для проверенного варианта кода:

```bash
set -o pipefail
cmake --build /tmp/opencode/m5-r1-build --parallel 2 --target core_dsp_tests m5_harmonic_returns_rt_tests m5_breath_glue_rt_tests m5_keys_routing_tail_rt_tests 2>&1 | tail -30
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 45 --output-on-failure -R '^(M5RenderCoordinatorTest|M5SignalPathTest|M5RenderPreparationTest|SignalPathTest|SignalPathBusTest|M5HarmonicReturnsRtSafety|M5KeysRoutingTailRtSafety)\.|^M5BreathGlueRtSafety\..*(AllocationFree|AllocationAndFree)' 2>&1 | tail -26
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --timeout 10 --repeat until-fail:100 --output-on-failure -R '^M5RenderCoordinatorTest\.H_WorkerHasOnePendingSlotAndCooperativeStopBarrier$' 2>&1 | tail -9
ctest --test-dir /tmp/opencode/m5-r1-build -N | tail -1
git diff -U0 -- '*.h' '*.cpp' | clang-format-diff.py -p1
git diff --check
```

## Остаточные риски и границы чекпоинта B

Чекпоинт A проверяет вспомогательные API. Доказательство тишины callback, порядок вызовов и удержание ресурсов в реальном нативном жизненном цикле ещё нужно проверить через `AudioEngine` и fake Oboe. Сравнение M4 с независимой принятой базой `/tmp/opencode/t72-baseline` не выполнялось; полный набор CTest, sanitizer- и Android-сборки не запускались.

Чекпоинт B — нативная интеграция жизненного цикла подготовки M5 в `AudioEngine`: неизменяемый снимок запроса, latest-request-wins и pump worker вне RT, публикация полного совместимого бандла, активация на остановленной границе, статусы requested/effective и безопасный M4 fallback. Проверка — сценарии через реальные нативные точки входа и fake Oboe, в том числе callback lifetime и регрессия M4. Замена на ходу, seek/PDC и проводка cache root через Kotlin/JNI остаются за пределами B. Сценарии и критерии интеграции перечислены в [HANDOFF-T7.3B-R1.md](../tasks/M5-T7/HANDOFF-T7.3B-R1.md).
