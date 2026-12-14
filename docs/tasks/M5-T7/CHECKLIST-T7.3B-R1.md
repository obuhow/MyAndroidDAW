# M5-T7.3b.1 checklist (R1)

Дополняет `docs/tasks/M5-T7/HANDOFF-T7.3B-R1.md`. Пункты отмечаются по мере
выполнения; ничего не отмечать до фактической проверки на точном SHA.

## A. Обязательные сценарии (через реальные нативные точки входа `AudioEngine`)

Подтверждено 13 сценариев. Четырнадцатый в исходном задании присутствует только
номером и нигде не описан; по решению владельца задачи он исключён и не блокирует
T7.3b.1 (при появлении описания — отдельный чекпоинт).

- [x] 1. M5 disabled parity — вывод M4 не изменён, M5 по умолчанию выключен.
- [x] 2. Ready — совместимый запрос даёт полный Ready-бандл.
- [x] 3. Stopped activation — активация только при остановленном транспорте и
      доказанной тишине callback'а (закрытый выходной поток).
- [x] 4. Incomplete/stale rejection — неполный бандл или устаревшая generation не
      активируются.
- [x] 5. Supersede-cancel — новый запрос отменяет старый; stale-активации нет.
- [x] 6. PCM lifetime — исходный PCM пиннится до ack worker'а; освобождения нет, пока
      callback может ссылаться.
- [x] 7. Quota rejection — запрос сверх бюджета → `ResourceLimited` с безопасным M4.
- [x] 8. Incompatible rate — не-48 kHz запрос отвергается явно; M4 сохранён; PCM не
      переинтерпретирован.
- [x] 9. Missing Vocal — Bass никогда не подставляется вместо отсутствующего Vocal;
      зависимость отражена в статусе.
- [x] 10. Shutdown while running — worker безопасно join'ится вне RT; нет
      detached-потоков.
- [x] 11. Retired bundle lifetime — retiring-бандл освобождается только после ack
      активного чтения.
- [x] 12. No RT allocation — в callback нет alloc/free/mutex/IO/JNI/join (fake Oboe +
      обёртки аллокаций).
- [x] 13. Real nonzero output — M5-путь даёт ненулевой звук, не тишину.

Тесты используют детерминированные барьеры/защёлки; `sleep` запрещён.

## B. Реализация

- [x] Неизменяемый `M5Request` собирается вне RT из снимка проекта `AudioEngine`.
- [x] Запрос покрывает: владение/ревизию исходного PCM, геометрию/trim клипа,
      identity/роли дорожек, Lead Vocal, mute/solo/gain, настройки M5 и релевантные M4,
      частоту/диапазон, generation, identity алгоритма/таймлайна.
- [x] Нет копий PCM всего проекта; исходный PCM пиннится до ack worker'а.
- [x] Один управляемый worker, ограниченная очередь, latest-request-wins,
      кооперативная отмена, generation-specific completion/ack.
- [x] Нет stale-активации; безопасный join вне RT; явные requested vs effective.
- [x] `SignalPath::configureM5` подключён после `signalPath_.prepare(preparedRate)`
      (`AudioEngine.cpp:653`) и после каждой повторной подготовки; detach только на
      доказанной остановленной границе.
- [x] `projectSample` подаётся из существующего callback-пути (`AudioEngine.cpp:1745`).
- [ ] Квоты учитывают pending/active/retiring/cancelled-running; активные записи не
      вытесняются; исходные WAV не модифицируются; cache root задаётся вне RT.
      (Частично: квоты/учёт продемонстрированы; wiring cache-root — отложено в T7.3c,
      не помечается PASS.)
- [x] Публикуются только полные совместимые бандлы (identity, finalized-стримы,
      начальное окно воспроизведения, DSP-конфиг, generation, проверенная частота).
- [x] Активация только при доказанной тишине callback'а, не по одному флагу.
- [x] M5 выключен по умолчанию; поведение M4 сохранено; нулевая добавленная задержка.

## C. Верификация

- [x] Инкрементальная Release-сборка, максимум `-j2`.
- [x] Сначала целевые тесты, затем `ctest -j1 --output-on-failure`.
- [x] Регистраций CTest не меньше 649 (переконфигурировать дерево после добавления
      тестов; текущие локальные 642/611 — устаревшие).
- [x] M4-регрессия: `maxAbs <= 2e-6` против `/tmp/opencode/t72-baseline`;
      предпочтительно бит-в-бит.
- [x] Проверка RT-аллокаций пройдена.
- [x] `clang-format` применён к изменённым файлам.
- [x] `git diff --check` чист.
- [x] Никаких тяжёлых локальных sanitizer/Android-сборок (это CI).
- [x] `[verify-no-storage]` в сообщении коммита; push non-force; remote SHA проверен
      ограниченными командами.

## D. Документы и поставка

- [x] `HANDOFF.md` обновлён.
- [x] `docs/tasks/M5-T7/STATUS.json` обновлён (`next_action`, pending criteria,
      stage/status).
- [x] `docs/tasks/M5-T7/ACCEPTANCE.md` дополнен доказательствами T7.3b.1.
- [x] Коммит строго:
      `feat(m5): integrate preparation lifecycle into AudioEngine (#T7.3b.1) [verify-no-storage]`
- [x] Ветка отправлена non-force; merge до приёмки архитектором не выполняется.
- [x] Не создано новых веток/clone/worktree; посторонний дефект Aggregate-отчёта не
      трогался.

## E. Финальный отчёт

- [x] Точный base и final SHA.
- [x] Изменённые файлы.
- [x] Трасса частоты дискретизации.
- [x] Таблица зависимостей.
- [x] Схема владения потоками / жизненного цикла.
- [x] Протокол публикации / retirement.
- [x] Доказательства квот.
- [x] Доказательства по 13 сценариям на уровне `AudioEngine`.
- [x] Измерения M4.
- [x] Результаты RT-аллокаций.
- [x] Дельта CTest.
- [x] Использование ресурсов.
- [x] CI URL.
- [x] Оставшиеся блокеры / UNVERIFIED критерии.
- [x] Ожидаемый статус: `T7_3B_1_SUBMITTED_FOR_CI`.

## F. Быстрые команды

```bash
# целевые Release-тесты
cmake --build /tmp/opencode/m5-r1-build -j 2
ctest --test-dir /tmp/opencode/m5-r1-build -j1 --output-on-failure -R <target>

# форматирование и гигиена
/home/obuhow/.local/bin/clang-format -i <changed files>
git diff --check
git status -s

# поставка
git commit -m "feat(m5): integrate preparation lifecycle into AudioEngine (#T7.3b.1) [verify-no-storage]"
git push origin HEAD
git ls-remote origin refs/heads/feat/m5-spec021-signal-path-integration
```

## T7.3b.2 acceptance (appended)

- [x] T7.3b.2 accepted and integrated (limited scope).
- [x] Acceptance document: `docs/handoff/ACCEPTANCE-T7.3B2.md`.
- [x] Open risks preserved; next task T7.3b.3 not started.
