# Prompt для новой сессии — T7.3a R1-B

Исторический промпт для реализации. Текущий статус и следующий этап:
`docs/tasks/M5-T7/HANDOFF-T7.3A-R1B.md`.

Скопируй текст ниже в новую сессию (из корня `android-daw`).

---

Продолжаем T7.3a на ветке `feat/m5-spec021-signal-path-integration` (Workflow из `AGENTS.md`: CI-first, один чекпоинт за сессию).

Сначала прочитай (в этом порядке, экономно):
1. `docs/tasks/M5-T7/HANDOFF-T7.3A-R1B.md` — полный handoff R1-B.
2. `docs/specs/021-m5-signal-path-integration.md` — только разделы про T7.3a.
3. `core-dsp/include/dsp/m5/M5RenderCoordinator.h`, `M5RenderBundle.h`, `M5RenderWorker.h`, `M5ResidentReader.h`, `M5ControlProvider.h`.
4. `core-dsp/tests/witnesses/M5StorageWitness.cpp` (PagedPcm/DrySink/WetStore) и `core-dsp/tests/M5SignalPathTest.cpp` (паттерн `M5PreparedPcm`).

Состояние: R1-A закоммичен локально как `888bca2` (в origin ещё `057c260`, пуш не подтверждён). R1-B — 8 изменённых файлов в рабочем дереве, **не закоммичены**. Ничего не принято: нельзя мержить в `feat/m5-adaptive-acoustics`, нельзя начинать T7.3b, нельзя ослаблять критерии приёмки T7.3a.

Задача R1-B: добавить переиспользуемый non-RT `M5RenderPreparation` (header + cpp), типизированные accessors бандла и resident-generation у PCM/timeline ресурсов, и детерминированный E2E witness через реальный worker path координатора.

Порядок работы:
1. Step 1 из handoff: типизированные accessors `pcmResource()/timelineResource()/wetResource()`, `residentGeneration()` у `M5PcmResource`/`M5TimelineResource` (default-параметр конструктора).
2. `M5RenderPreparation.h`: copyable `Config`, публичный `prepare(request, cancel, sink) noexcept`, фабрика worker-callback, захватывающая `Config` по значению (не `this`).
3. `M5RenderPreparation.cpp`: temp dir → stores → modulation/harmonic analysis → dry render (MicroTuner, provider overload) → wet render (KeysTailRenderer с Paged-провайдерами) → finalize → публикация всех страниц с одной generation → ровно по одному Ready completion на поток. На ошибке/отмене — ровно один terminal completion и удаление temp dir. `prepare` не бросает исключений (`M5RenderWorker::run()` их не ловит).
4. `M5RenderPreparationTest.cpp`: детерминированный E2E без sleep — `request` (с `sourcePcm` + `renderFunction`) → `beginRendering` → ограниченный цикл `advance()` до `Ready` → `activateAtStoppedBoundary` → typed resources → resident readers/providers → `M5SignalPath` evidence (Ready, `keysTailEnabled`, output ≠ input, finite, без fallback) → negative controls (cancel/resource-limit, ровно один terminal completion).
5. Регистрация в `core-dsp/CMakeLists.txt` (source после `M5RenderCoordinator.cpp`, test после `M5RenderCoordinatorTest.cpp`).
6. Release `-Werror` сборка + targeted CTest (`-j1`, без sleep). Санитайзеры/длинные прогоны — только если разрешает RESOURCE-GUARD-02, иначе это CI-обязанность.
7. Коммит строго с сообщением `feat(m5): complete owning render bundle and background preparation (#T7.3a-R1) [FULL-CI]`, push non-force, отчёт: SHA + URL CI. Не мержить, не начинать T7.3b.

Инварианты: RT-callback без аллокаций/локов/IO/JNI; `core-dsp` без Android SDK/Oboe; бюджеты worker 128 MiB / PCM 64 MiB / timelines 32 MiB / aggregate 224 MiB / disk 1 GiB с overflow-safe учётом; Ready только после finalize всех stores и публикации всех страниц; reject duplicate/unexpected/stale/incompatible/out-of-order completions; generation 0 запрещена; retired освобождать только после detach читателя.

Открытая внешняя проблема: Android CI job `150468644890` упал только на «Build debug APK» без текста ошибки; `gh` недоступен. Не чинить вслепую и не приписывать ветке без доказательств.

Начни с текущего diff (`git status -s`, `git diff --stat`) и не переделывай уже готовые части R1-B.
