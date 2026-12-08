# M4-FINAL-FIX-5

Ветка `feat/m4-spec014-t8-intensity`, база `5b6b37c978991244688610d6940cde7a1774885e`.
Регрессии AudioEngine собирают production `AudioEngine.cpp` с тестовой границей
Oboe. Исторические пробы выполнены над `git archive` базы в `build/m4-fix-5/`;
диагностические исходники и логи не входят в коммит.

## Замечания и результаты

| ID | RED на базе | GREEN |
|---|---|---|
| 08 | Переполненный overwrite SPSC: TSan обнаружил конкурентное чтение и запись PCM. Оба потока также пишут `readIndex_` — нарушение владения видно по коду. | Удалён overwrite API. Тест удерживает кадр читателя во время 2047 следующих публикаций, проверяет неизменность всех samples и получение самого свежего кадра. FIFO capture по-прежнему использует исходный non-overwriting SPSC. |
| 12 | Детерминированный поведенческий RED: диагностический hook между исходными stores `start` и `trim` в архивной базе запускает production render и наблюдает PCM, отличный от A и B. | Descriptor `{PCM*, start, trim, length}` публикуется целиком. В 2048 render-блоках при конкурентном Move/Trim принимается только PCM A или B; проверены удаление, переиспользование, позиция возле `INT64_MAX` и Float32 Live/Export после перестановки с допуском `2e-6`. |
| 15 | Поведенческий RED: callback на 64 frames возвращал частичное окно читателю. Stamp был независим от payload. | Post-EQ stereo tap собирает непрерывные окна по 4096 frames; stamp — исключительная правая граница этого PCM. Публикуются только целые окна, проверяются возраст до 200 мс по transport frames, выбор дорожки, поколение и активность stream. Тест проверяет PCM, stamp, медленного читателя, старение, смену дорожки, её переиспользование и Stop/Restart. |
| 16 | По коду счётчик всегда равнялся нулю: playback читает подготовленный PCM, без refill queue. | Показатель заменён на Oboe output xruns; host-тест проверяет отсутствие клипа/тишину, значение от Oboe-границы и неподдерживаемую статистику. |
| 27 | TSan обнаружил гонку `playReferenceTone` ↔ `onAudioReady` на `refTonePhase_`. | Частота и длительность публикуются одной командой; callback владеет фазой, envelope и остатком. Новый запуск начинается с нулевой фазы, отмена — пустая команда. PCM проверен для активного restart и конкурентных команд с двумя частотами и длительностями; тон остаётся после limiter, с gain −12 dBFS. |
| 28 | На указанной базе исходная гонка Rewind уже отсутствовала: reset ClickState выполнялся после принятия `pendingSeekFrame_` в callback. | Сохранён reset в точке фактического Seek/Rewind и подготовка метронома до старта output. PCM повторных переходов к началу и между долями сравнивается с эталоном; `RunningRecordDoesNotReplayStale1584Frames` и проверка input-only WAV с включёнными click и tone проходят. |
| 30 | По коду identity перечитывалась при публикации вместо фиксации при обработке. Существующая проверка владельца в `SignalPath` также ограничивает наблюдаемость дефекта; отдельный поведенческий RED на базе не заявлен. | `ReductionPublication` получает epoch блока и generation обработанного владельца. Host-hook останавливает блок A перед публикацией, retire/reuse создаёт B, затем реальный getter отвергает A для обоих owners и принимает данные следующего блока B. |
| 32 | Поведенческий RED: master peaks оставались ненулевыми после Stop. | Закрытие отзывает видимость stream перед ожиданием callback. После завершения callback storage очищается; host-тест синхронизирует Stop с поздней публикацией блока и проверяет реальные getters. |
| 34 | Поведенческий RED: ненулевые master/track peaks после output error, поздний error старого stream помечал новый. | Compare/exchange отзывает видимость только совпадающего stream; meters, style/unmask и spectrum скрываются, Track/Keys reductions недоступны. Новый stream начинает с очищенного storage и флага. SmartReverb ducking не имеет отдельного `AudioEngine`/JNI meter; новое открытие playback переинициализирует состояние `SignalPath`. |

## Владение и RT

| Данные | Producer | Consumer | Синхронизация, lifetime и инвалидация |
|---|---|---|---|
| Spectrum | Один output callback | Один логический reader; JNI чтения сериализованы вне RT | Три встроенных окна: writer и reader владеют отдельными слотами, SC exchange передаёт только middle. Unread middle заменяется свежим целым кадром; это событие считает `spectrumDropCount`. Track/selection stamp, generation и PCM хранятся вместе; discontinuity сбрасывает сборку. Selection/seek/close меняют epoch, retire меняет owner, error отзывает stream. |
| Clip descriptor | Control под `controlMutex_` | Один output callback | Три встроенных дескриптора на слот; callback берёт snapshot один раз на scan. Замена/удаление публикуют новый descriptor; старые PCM остаются в `retiredPayloads_`, пока SC `audioReaders_` не станет нулём. SC middle упорядочен с ограждением `audioReaders_`; reader, начавший после reclamation check, видит новый descriptor. Clip ID хранится у control; track/project generation сохраняются. |
| Tone, Seek | Control под `controlMutex_` | Один output callback | Три встроенных tone-команды, последняя ожидающая команда выигрывает. Callback-owned tone state; metronome ClickState сбрасывается при применении `pendingSeekFrame_`, подготовка — до старта потока. |
| Meters / reduction | Один output callback; control закрывает stream | Native getters / JNI | Stream identity одновременно определяет доступность и ошибку. Живой объект Oboe идентифицируется адресом; старый error callback относится к ещё живому старому объекту. Смена owner маскирует track peak по tag. Reduction использует существующие атомарные кадры T7, block epoch и owner; закрытие отзывает epoch и очищает legacy meters после завершения callback. |
| Capture | Input callback | WAV worker | Исходный bounded SPSC; сброс при остановленных сторонах. Tone и click смешиваются только в output. |
| Device xruns | Oboe/AAudio | Control UI diagnostics | `getXRunCount()` опрашивается с control, вне callback. Значение в пределах текущего output stream; `-1` означает закрытый stream, ошибку или недоступный счётчик. Capture overruns — события переполнения capture queue, отдельно от аппаратных xruns и количества потерянных capture frames. |

В новых production RT-путях — фиксированное копирование, арифметика и lock-free
atomics; нет heap, mutex, blocking, системных вызовов, I/O, JNI, `getTimestamp`,
lookup handle или операций владения `shared_ptr`. Spectrum loop ограничен длиной
chunk (`≤4096`), clip scan — фиксированным числом слотов, triple buffer выполняет
не больше одного exchange на acquire. Тестовая точка паузы собрана только в host
harness. `is_always_lock_free` проверяется при компиляции; APK включает
`arm64-v8a` и `x86_64`. StyleSnapshot и capture SPSC сохранены.

## Приёмка и пределы покрытия

- Release `-Werror`, ASan+UBSan и TSan (`setarch "$(uname -m)" -R` для configure,
  build и ctest): **337/337** в каждой конфигурации, с флагами `ci.yml`.
  Сравнение полного списка `ctest -N` сохраняет все **328** базовых тестов;
  добавлено 9. Целевой набор AudioEngine/LatestPublication/LiveExport: **46/46**.
- `assembleDebug`, `testDebugUnitTest`: **186 tests**, 24 XML suites,
  0 failures, 0 errors, 0 skipped. Kotlin test sources не менялись.
- `clang-format --dry-run --Werror` по путям CI, `git diff --check`: PASS.
- HIL, реальный USB disconnect/reconnect, Android JNI E2E и 30-минутный
  аппаратный xrun-прогон не проводились. Oboe xrun в host-тесте подтверждает
  прохождение диагностического значения через production getter, не поведение
  аппаратного драйвера. Время жизни stream и завершение callback моделируются
  harness; фактические задержки Android не измерялись.
