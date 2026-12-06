# T5: устранение противоречий live/export

База до T5: `e0e3572`. Исходная вершина T5: `a1de026`.
Ветка: `feat/m4-spec014-t5-live-export-parity`; переключений, merge и push нет.
Дата проверки: 2026-12-06.

## Тесты и причина P1

`a1de026` изменял только OfflineMixdown.h/.cpp и StyleSnapshot.h. Несмотря на
сообщение `test(m4): live/export parity coverage (#T5)`, тестов T1–T5 в коммите
не было. Число 221 поэтому корректно описывало старый набор, но не заявленное
покрытие T5. Добавлен `core-dsp/tests/LiveExportParityTest.cpp`, явно включённый
в `core-dsp/CMakeLists.txt`.

Списки `ctest -N` сравнены по полным именам: **221 + 7 = 228**; удалённых и
переименованных прежних тестов — **0**. Добавленные имена:

```text
LiveExportParityTest.T1ThreeTracksWithMasterReverb
LiveExportParityTest.T2MasterReverbTailAndNestedParams
LiveExportParityTest.T3OverlappingClipsSumBeforeProcessing
LiveExportParityTest.T4StyleBypassMatchesLive
LiveExportParityTest.T5KeysSidechainMatchesLive
LiveExportParityTest.SmartReverbSnapshotPreservesLiveWetLevel
StyleSnapshotPublicationTest.ConcurrentMasterReverbSnapshotsStayCoherent
```

T1 сравнивает float-сэмплы трёх дорожек Vocal/Keys/Other с Dynamic EQ,
Static Carve, Channel EQ, включённым обычным мастер-ревербом и посылами 50 %.
T2 проверяет оба входа параметров, хвост, live/export и повторный рендер.
T3 проверяет +6 дБ и сравнивает сгруппированные клипы с заранее суммированным
входом live. T4 проверяет A/B и live/export, T5 — Keys с sidechain.
Допуск максимальной ошибки сравнения сэмплов: 2e-6.

## D1: точный путь и измерение

В старом `exportMixToWav` выполнялось:

```cpp
SmartReverbParams smartReverbParams = smartReverb;
if (!smartReverbParams.enabled) {
    smartReverbParams.reverb = reverb;
}
```

При `smartReverb.enabled=false`, `smartReverb.reverb.enabled=true` и
`ReverbParams.enabled=false` вложенный включённый обычный реверб затирался
выключенным отдельным параметром. Кроме того, до T5 расчёт длины хвоста
не учитывал вложенный флаг. T5 исправил расчёт длины, но оставил перезапись.
Теперь fallback применяется, только если оба вложенных флага выключены.

Измерение: 48 кГц, блок 256, моно-шум 1 с, LCG seed 42
(`state = state * 1664525 + 1013904223`, верхние 24 бита, диапазон ±0,25),
посыл 0,5, стандартные ReverbParams, Float32 WAV. RMS левого канала в
фиксированном окне 1,0–1,5 с; отсутствующие за EOF сэмплы считаются нулями.

| Вход параметров | До T5 (`e0e3572`) | После исправления |
|---|---:|---:|
| Отдельный ReverbParams, enabled=true | −21,3158 dBFS | −21,3158 dBFS |
| Вложенный smartReverb.reverb, enabled=true; smartReverb.enabled=false | −∞ dBFS | −21,3158 dBFS |

Следовательно, утверждение «мастер-реверб вообще не работает в export» неверно.
Исходное D1 −14,73 дБ относилось к работающему отдельному входу; его исходные
амплитуда/seed/окно измерения не предоставлены. Новые числа получены на явно
заданном сигнале, а не подогнаны к −14,73 дБ. Старый JNI передавал отдельный
ReverbParams, поэтому дефект вложенного пути нельзя выдавать за дефект этого
JNI-вызова.

## D3 и D4 на коде до T5

**Дефект D3 аудитом описан неверно.** И live SignalPath, и export одинаково
обрабатывают `TrackRole::Keys` в `SidechainDynamic` с сухим вокалом как ключом.

Проверка: 1 с, 48 кГц, блок 256, оба синуса 1 кГц; вокал −18 dBFS peak,
keys amplitude 0,1264; полоса Q=2, threshold=−36 dBFS, ratio=3, attack=5 мс,
release=50 мс, maxReduction=−12 дБ. Вокал панорамирован влево, keys вправо;
измеряется RMS правого канала на 0,5–1,0 с. «Без вокала» означает отсутствие
вокальной дорожки, а не mute: существующий dry-key tap находится до mute.

| Путь на `e0e3572` | Без вокала | С вокалом |
|---|---:|---:|
| Live (SignalPath) | 0,0893783 | 0,0245434 |
| Export | 0,0893783 | 0,0245434 |

После исправления числа те же. Точный пресет первоначального D3 не был
предоставлен; здесь все параметры зафиксированы в тесте.

**Дефект D4 не воспроизводится.** Два одинаковых моно-синуса 1 кГц, −12 dBFS
peak, по 1 с; второй начинается на 0,5 с. Gain=1, pan=center, эффекты выключены.
RMS в области 0,5–1,0 с относительно одиночного клипа:
**+6,0206 дБ** и на `e0e3572`, и после изменения. Уже старый export суммировал
два входа. Это не доказывает общий паритет нелинейной обработки клипов:
группировка до insert — отдельное требование.

## Общий снапшот и live wet

Реальные типы: `dsp::StyleSnapshotData` — POD, `dsp::StyleSnapshot` — publisher;
оффлайн-API — функция `dsp::exportMixToWav`, класса `dsp::OfflineMixdown` нет.

`setMasterReverbParams` теперь публикует `currentStyleSnapshot_.masterReverb`.
AudioEngine на границе блока и `applyStyleToMixdown` используют одну функцию
`reverbParamsFromSnapshot`. SmartReverb сохраняет прежний маппинг пресета;
обычный мастер-реверб применяется, когда SmartReverb выключен. Удалены
неиспользуемый в итоговом тракте sendReverb_ и отдельные атомики его параметров.
JNI передаёт захваченное состояние в export, включая A/B; индексы дорожек
передаются из Kotlin через JNI для группировки клипов.

Измерение SmartReverb: тот же шум и окно хвоста, Vocal, посыл 50 %,
decay=2,4 с, damping=0,4, wetGain=−9 дБ; остальные параметры стандартные.
Тест сравнивает прежний маппинг AudioEngine с новым helper после publish/load:

| Live wet | До | После | Разница |
|---|---:|---:|---:|
| SmartReverb | −39,6919 dBFS | −39,6919 dBFS | **0,0000 дБ** |
| Обычный мастер-реверб, SmartReverb выключен | −∞ dBFS | −21,3158 dBFS | восстановлен wet |

Требование сохранить слышимый результат для обычного мастер-реверба
несовместимо с его подключением: раньше AudioEngine настраивал sendReverb_,
но передавал в слышимый SignalPath только SmartReverb. При выключенном
SmartReverb обычный реверб в live фактически был выключен независимо от UI.
Сохранён уровень работающего SmartReverb; подключение обычного — слышимое
исправление, а не изменение уровня в пределах 0,1 дБ.

Старый double-buffer publisher имел гонку: два publish могли перезаписать
слот во время load. Новый конкурентный тест (100 000 публикаций, контроль
монотонности version и согласованности полей) воспроизвёл её на старом header:
TSan сообщил data race между StyleSnapshot.h:134 и :142. Лог:
`/tmp/t5-old-snapshot/result.log`. Исправление — SPSC triple buffer: producer
и consumer владеют разными слотами, третий обменивается атомарно. load делает
максимум один exchange, без ожидания; lock-free size_t проверен static_assert.
Только audio callback вызывает load. Export копирует currentStyleSnapshot_
под существующим StudioSession.engineLock, который сериализует JNI setters
и export; вторым consumer publisher он больше не является. Один и тот же
POD-снапшот и преобразователь служат источником параметров обоих путей.

Новая ветка callback копирует POD и вычисляет параметры; не добавляет heap,
mutex, файловый I/O, JNI или getTimestamp. DSP-буферы готовятся в prepare.

## Проверки

| Проверка | Результат |
|---|---|
| Release, strict C++20, -Wall -Wextra -Wpedantic -Werror | 228/228 |
| Release + ASan/UBSan, -fno-omit-frame-pointer | 228/228 |
| Release + TSan, cmake/build/ctest через setarch x86_64 -R | 228/228 |
| ./gradlew assembleDebug | успешно |
| ./gradlew testDebugUnitTest | 98, failures=0, errors=0, skipped=0 |
| clang-format --dry-run --Werror, все изменённые C++ файлы | успешно |
| git diff --check | успешно |

SDK: `/home/obuhow/android-sdk`, из local.properties. APK:
`app/build/outputs/apk/debug/app-debug.apk`.

ASan/UBSan сначала остановился до тестов из-за несовместимости LeakSanitizer
с ptrace sandbox; повторный разрешённый запуск вне sandbox прошёл, проверки
санитайзеров не отключались. Gradle также запускался с разрешением записи
в существующий ~/.gradle.

Локальные каталоги сборок: `/tmp/t5-release`, `/tmp/t5-asan`, `/tmp/t5-tsan`.
База извлечена `git archive e0e3572 core-dsp` в `/tmp/t5-before`; список 221
теста сохранён до добавления диагностических проб. Пробы D1/D3/D4 выполнялись
на библиотеке этой базы с адаптацией к старой сигнатуре (без styleBypass и
нового trackIndex). Основные логи: `/tmp/t5-before-probes.log`,
`/tmp/t5-green.log`, `/tmp/t5-{release,asan,tsan}-tests.log`.

## Не сделано и границы результата

- Аппаратный тест AudioEngine/Oboe на Xiaomi Pad 7 + Scarlett не выполнен:
  устройство недоступно в этой сессии. Числа live — host-тест реального
  SignalPath и маппинга параметров AudioEngine, не запись аппаратного выхода.
- Сохранение прежней тишины обычного live master reverb не выполнено по
  описанной выше причине; это противоречит подключению рабочего wet-пути.
- Не менялось существующее поведение dry-key tap для muted Vocal. D3 измерен
  с отсутствующим Vocal; mute-вариант нельзя считать эквивалентным.
- Исходные неотслеживаемые docs/E2E_SESSIONS.md и
  docs/specs/014-smart-mixing-integration.md не изменялись и в коммит не входят.
