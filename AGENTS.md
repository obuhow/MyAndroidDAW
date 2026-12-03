# Agent Contract — android-daw

Kotlin + Compose, JNI (C++20/Oboe), изолированный `core-dsp`. Хардвар: Xiaomi Pad 7 + Scarlett Solo 3rd Gen. Контекст: `docs/ARCHITECTURE.md`.

## Инварианты
- В `onAudioReady` (RT-callback): без `new`/`malloc`/растущих контейнеров, мьютексов, I/O, системных вызовов и JNI.
- `core-dsp` не зависит от Android SDK/Oboe, собирается на Linux x86_64.
- Strict C++20; сборка с `-Wall -Wextra -Wpedantic -Werror`; предупреждения не подавлять.
- RT-буферы и состояние готовить до старта аудио.

## Экономия контекста (все модели)
- Минимум шагов: сначала полный план, затем связанные правки пачкой за минимальное число вызовов инструментов.
- Точечное чтение: `grep` и чтение нужных диапазонов строк вместо целых больших файлов, lock-файлов и логов.
- Короткий вывод команд: `ctest --output-on-failure`, `pytest -q --tb=short`, `git status -s`, `git diff --stat`, `./gradlew ... --console=plain -q`; длинные логи обрезай `tail -n 40`.
- Гигиена сессий: одна задача/PR = одна сессия; после подзадачи или при контексте >~50k токенов предлагай `/compact` или новый чат.

## Workflow
- Одна задача на ветку: `feat/...`, `fix/...`, `docs/...`, `chore/...`; Conventional Commits (`feat(core-dsp): ...`).
- Перед коммитом: `clang-format`; `ctest` в Release с `-Werror`; при изменении C++ — ASan/UBSan и TSan прогоны; `git status` без мусора.
