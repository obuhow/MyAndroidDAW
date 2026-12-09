# M4-FINAL-FIX-3 — целостность записи и идентичность клипов

Ветка `feat/m4-spec014-t8-intensity`, база `a02e97038e0953ea6cf97f7adee6d83b625d13b8`.
Перед изменениями HEAD и серверная ветка указывали на базовый SHA, рабочее дерево было чистым.
Диагностика: `build/m4-fix-3/`.

## RED → GREEN

| ID | RED | GREEN |
|---|---|---|
| M4-FINAL-05 | Production `AudioEngine` на базе: disconnect после capture и нулевая запись оставляли WAV без ошибки результата. Оба теста упали по поведению. | Host harness проверяет закрытие, отказ при overflow, disconnect, ошибках открытия/записи/закрытия и пустом дубле, диагностику очистки и повторный старт. |
| M4-FINAL-01 | При временном возврате прежнего поведения в production-проекции после commit был виден и завершённый клип, и его preview. | После Stop один клип с ID preview (или один новый клип, если preview не показался), точными startFrame/length и одним Undo. Повторный результат не восстанавливает клип после Undo. |
| M4-FINAL-18 | При временном возврате немедленной очистки результата JVM-observer после снятия coroutine gate не получил ошибку. | Результат остаётся до подтверждения. Ошибка убирает только представление своего дубля, не создаёт записи в истории или autosave. Подтверждение старого результата не очищает новый. |
| M4-FINAL-33 | При временном возврате выдачи `lastId + 1` без продвижения счётчика конкурирующие импорты получили `{41}` вместо `{41, 42}`. | Оба импорта и пара import/record в обоих порядках получают разные ID. Отложенная операция предыдущего проекта и take сверх лимита не меняют список клипов. |

Native RED выполнен до правок `AudioEngine`; три Kotlin RED получены на новых JVM
регрессиях с временным воспроизведением прежнего поведения в выделенных production
механизмах. Логи: `native-red.log`, `kotlin-red.xml`, `native-green.log` и полный
JUnit XML из `app/build/test-results/testDebugUnitTest/`.

## Контракт

- **Native:** input callback маршрутизирует PCM в capture SPSC, считает полные принятые
  и потерянные кадры, фиксирует первый фатальный сбой через CAS. Ошибка от Oboe
  привязана к входному stream текущего дубля. При обычном Stop control закрывает producer,
  затем worker дописывает очередь и завершает WAV; при отказе успешного результата нет,
  даже если уже записана часть файла. Успех требует `written == accepted > 0`,
  отсутствия потерь/ошибок и успешного `WavWriter::close()`. Тишина не вставляется.
- **Файл:** `O_EXCL` резервирует новый WAV по имени дубля; существующий WAV не
  открывается на усечение. Неуспешный дубль удаляет только зарезервированный им путь;
  ошибка удаления дополняет исходную причину. Уже закрытый корректный WAV может быть
  отклонён при смене проекта, переполнении lane или отказе загрузки; Kotlin удаляет
  только этот ещё не принятый WAV.
- **Доставка:** `StudioSession` сериализует native Stop и чтение результата под
  текущим `pendingTake`, публикует его в одном Compose state-слоте. Poll завершает
  дубль, если native capture остановился аварийно; транспортный Stop использует тот же
  путь. Следующий старт не затирает неподтверждённый результат. UI подтверждает его
  после commit или обработки отказа. Сведения о калибровке и геометрия FIX-2 сохранены.
- **Идентичность:** на каждый импорт, дубль и split выдаётся reservation с монотонным
  clip ID и поколением проекта. Open/Save As/New/Delete инвалидируют предыдущее
  поколение; Open и Undo/Redo поднимают верхнюю границу по восстановленным клипам.
  Preview — timeline-проекция с тем же ID, вне списка клипов, mixer, Undo и autosave.
  Commit повторно проверяет поколение, ID и ёмкость lane, добавляет один WAV в native,
  затем один клип в проект, сохраняет snapshot через штатный autosave. Асинхронное
  чтение источников импорта не сериализуется; сериализованы выдача ID и commit.

## Production AudioEngine: результаты

| Host-сценарий | Принято / записано / потеряно, frames | WAV и результат |
|---|---:|---|
| Штатный Stop | 65 / 65 / 0 | RIFF, PCM24 mono, 48 000 Гц, 240 байт, PCM соответствует input; принят |
| Overflow с задержанным writer | 1 048 640 / 64 / 16 | WAV удалён, отказ `capture buffer overflow` |
| Disconnect до захвата | 0 / 0 / 0 | WAV удалён, первая причина `input disconnected` сохранена даже при ошибке close |
| Disconnect после записи части take | 64 / 64 / 0 | Частичный WAV удалён, отказ |
| Путь недоступен или уже существует | 0 / 0 / 0 | Новый WAV не открыт; прежний WAV сохранён |
| Ошибка write | 4096 / 0 / 0 | WAV удалён, отказ `could not write WAV audio` |
| Ошибка close | 64 / 64 / 0 | WAV удалён, отказ `could not finalize WAV` |
| Нулевой дубль | 0 / 0 / 0 | WAV удалён, отказ `no audio was captured` |
| Ошибка удаления | 0 / 0 / 0 | Отказ с причиной и диагностикой удаления |
| Новый дубль после отказа, включая запоздалую ошибку старого stream | 64 / 64 / 0 | WAV закрыт, принят |

Базовые `AudioEngine.cpp` и `WavFile.cpp` и исправленный engine получили одинаковый
65-frame stereo input поверх backing track. Сравнение полного WAV и PCM побайтово
совпало с базой и между запусками с выключенным и включённым метрономом
(`c6a40aadde9d417e25b160c4189e4b5ba215b9e5bd1dafceaeb9adf660340ae1` —
SHA-256 WAV). В этих запусках output с backing track был ненулевым, и включение
метронома меняло output. См. `pcm-parity.log`.

## RT и приёмка

RT-аудит capture: новые действия — чтение привязки stream и lock-free атомики
счётчиков/первой причины. В `onAudioReady` нет новых allocation, mutex, I/O, syscall,
JNI, ожидания, `getTimestamp` или HandleRegistry lookup. SPSC подготавливается до
старта; drain, закрытие, проверка Oboe stop/close и удаление выполняются в worker/control.
Перехват ошибок WAV компилируется только в тестовую сборку `core-dsp`.

| Проверка | Итог |
|---|---|
| C++ Release C++20 / `-Wall -Wextra -Wpedantic -Werror` | 328/328 |
| ASan + UBSan, флаги `ci.yml` | 328/328 |
| TSan, флаги `ci.yml`, configure/build/ctest через `setarch "$(uname -m)" -R` | 328/328 |
| `testDebugUnitTest`, точный подсчёт JUnit XML | 160/160, 0 ошибок, падений и пропусков |
| `assembleDebug`, `clang-format --dry-run --Werror`, `git diff --check` | прошли |

Полные списки `ctest -N` совпали для трёх конфигураций. По именам сохранены
все исходные 319 C++ и 152 Kotlin-теста. Локальный APK:
`app/build/outputs/apk/debug/app-debug.apk`.

**HIL недоступен.** Disconnect/overflow на host — управляемые события на тестовом
интерфейсе Oboe. Физический USB disconnect/reconnect, аппаратные xruns и
акустическое просачивание воспроизводимого звука в микрофон не измерялись.

## Файлы

- Native: `app/src/main/cpp/AudioEngine.{h,cpp}`.
- Kotlin: `app/src/main/java/com/daw/ui/StudioApp.kt` и
  `app/src/main/java/com/daw/ui/studio/{ClipOperations,StudioModels,StudioSession}.kt`.
- Host harness: `core-dsp/CMakeLists.txt`, `core-dsp/src/WavFile.cpp`,
  `core-dsp/tests/AudioEngineRecordingTest.cpp`, `core-dsp/tests/support/oboe/Oboe.h`.
- JVM: `app/src/test/java/com/daw/ui/studio/ClipOperationsTest.kt`.
- Отчёты: `docs/reports/M4-FINAL-{AUDIT,FIX-3}.md`.
