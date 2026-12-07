# T5-R1a — хрип обычного реверба

База и HEAD: `97202a01721e1a26830da570e3064be3284b3b6d` (`feat(m4): allow clearing selected style preset`). Ветка: `feat/m4-spec014-clear-style-ui`. Изменения в репозитории: host-тест, его регистрация и этот отчёт.

## Причина, подтверждённая на host

В `StereoReverb::setParams` коэффициент `feedback_` рассчитывается для comb-фильтров из `roomSize`. В `StereoReverb::processChannel` он же используется для обратной связи всех четырёх последовательных диффузоров в каждом канале (`core-dsp/src/StereoReverb.cpp:108,152,160`). При текущей формуле диффузора (`delayInput = input + g * delayed`, `output = delayed - input`) усиление на постоянном сигнале равно `g / (1 - g)`. Для стандартного room=0,55 получается `g=0,854`, усиление ≈5,85 на секцию и ≈1171 на каскад. С учётом comb, входного масштаба и return расчёт даёт wet ≈4,811 на send 0,01. Измерение: **4,81079**, 257 035 отсчётов за ±1.

Перегрузка воспроизводится и на слышимой частоте: синус 397 Гц при dry peak 0,24749 даёт **wet peak 1,38884 ещё до сложения с dry**. У того же входа после сложения 13 186 отсчётов за ±1, одинаково в Live SignalPath и в записанном Float32 WAV. Модель финального clamp AudioEngine с выключенным кликом обрезает их до ±1. Float32 сохраняет значения выше ±1; последующее воспроизведение, ограничивающее сигнал диапазоном ±1, их обрежет.

Для проверки причинности взята копия `StereoReverb.cpp` из базы вне репозитория. При обработке того же сигнала без диффузоров comb-каскад даёт wet peak 0,006394 на синусе и 0,004110 на DC. При замене **только** коэффициента обратной связи диффузоров на 0,5, с остальной формулой и настройками comb без изменений, wet peak на синусе **0,026762**, Live и Float32 peak **0,251862**, отсчётов за ±1 нет; DC wet peak **0,004110**. Все четыре диагностических теста на этой копии проходят. Это подтверждает причину перегрузки на host. Отдельная запись с Xiaomi Pad 7 нужна для сопоставления с конкретным HIL-хрипом.

## Точные точки тракта

Пути проверены через `git ls-files`, определение и вызовы функции экспорта — через `git grep`.

| Точка | Путь и функция |
|---|---|
| Live | [`app/src/main/cpp/AudioEngine.cpp`](../../app/src/main/cpp/AudioEngine.cpp#L1248), `AudioEngine::onAudioReady`: `reverbParamsFromSnapshot` → `SignalPath::process` → click → clamp ±1. Подготовка в `openTransportOutputLocked`, reset по запросу в `onAudioReady`. Объявление в `app/src/main/cpp/AudioEngine.h`. |
| Общая шина | [`core-dsp/src/SignalPath.cpp`](../../core-dsp/src/SignalPath.cpp#L403), `SignalPath::process`: post-fader send → `StereoReverb::processWetStereoInPlace` при выключенном SmartReverb → dry + wet × masterGain → опциональный лимитер. Объявление в `core-dsp/include/dsp/SignalPath.h`. |
| Эффект | [`core-dsp/src/StereoReverb.cpp`](../../core-dsp/src/StereoReverb.cpp#L94), `StereoReverb::setParams`, `processChannel`, `processWetStereoInPlace`; выделение и очистка delay-буферов в `prepare`/`reset`. Объявление в `core-dsp/include/dsp/StereoReverb.h`. |
| Export | [`app/src/main/cpp/JniBridge.cpp`](../../app/src/main/cpp/JniBridge.cpp#L1287), `nativeExportMixToWav` использует `AudioEngine::applyStyleToMixdown`; [`core-dsp/src/OfflineMixdown.cpp`](../../core-dsp/src/OfflineMixdown.cpp#L50), `dsp::exportMixToWav` → подготовленный и сброшенный `SignalPath` → `WavWriter::writeFrames`. Объявление в `core-dsp/include/dsp/OfflineMixdown.h`. |

## Измерения до исправления

48 кГц, одна стереодорожка с одинаковыми L/R, gain дорожки и мастера 1, pan по центру, send 0,5, EQ/лимитер/SmartReverb выключены; обычный reverb включён, room/damping/width/return = 0,55/0,45/1/0,50. Live 256 кадров, дополнительный прогон 191, Float32 Export 1024 как в JNI. Send восстановлен из отдельного dry-прогона в этой конфигурации; его копия обработана напрямую `StereoReverb` одним непрерывным буфером. Для Export метрики сняты с IEEE float в WAV payload: `WavReader::readFrames` ограничивает значения и скрыл бы перегрузку.

Peak и RMS по обоим каналам; `max Δ` — разность соседних кадров в одном канале; `Δ граница` — максимум таких разностей на стыках соответствующих блоков. Счётчики считают отдельные L/R-отсчёты. В метрики включён хвост; Live и изолированные буферы доведены до той же длины, что и WAV.

**Синус 397 Гц**, peak источника 0,35, 1 с с линейными фейдами по 10 мс, 150 528 кадров с хвостом. NaN/Inf: **0/0 на всех стадиях**.

| Стадия | Peak | RMS | max Δ | Δ граница | `abs > 1` |
|---|---:|---:|---:|---:|---:|
| Send до `StereoReverb` | 0,123744 | 0,049079 | 0,006430 | 0,006430 | 0 |
| Wet после `StereoReverb` | 1,388838 | 0,360420 | 0,072158 | 0,071975 | 17 803 |
| Dry | 0,247487 | 0,098158 | 0,012860 | 0,012860 | 0 |
| Изолированный dry+wet | 1,388608 | 0,336307 | 0,072136 | 0,071431 | 13 186 |
| Live `SignalPath` | 1,388608 | 0,336307 | 0,072136 | 0,071431 | 13 186 |
| Float32 WAV, raw | 1,388608 | 0,336307 | 0,072136 | 0,064342 | 13 186 |
| Модель clamp AudioEngine | 1,000000 | 0,312265 | 0,072136 | 0,071431 | 0 |

**Контрольный шум**, 1 с, LCG seed 42 (`state = state * 1664525 + 1013904223`, верхние 24 бита, диапазон ±0,25), 129 024 кадра с хвостом. NaN/Inf и `abs > 1`: **0 на всех стадиях**.

| Стадия | Peak | RMS | max Δ | Δ граница |
|---|---:|---:|---:|---:|
| Send | 0,088385 | 0,031087 | 0,175897 | 0,171558 |
| Wet | 0,314335 | 0,083564 | 0,195515 | 0,130806 |
| Dry | 0,176770 | 0,062175 | 0,351793 | 0,343116 |
| Dry+wet / Live | 0,477339 | 0,104187 | 0,449842 | 0,392529 |
| Float32 WAV, raw | 0,477339 | 0,104187 | 0,449842 | 0,356138 |

Для обоих входов максимальная ошибка между непрерывным эффектом + dry, Live 256, Live 191 и Float32 Export 1024 — **0**. Перегрузка не зависит от границ блоков. Неподготовленный эффект возвращает нули; reset после импульса очистил хвост, повторный импульс после reset и нового prepare совпал с исходным. На 4096-м кадре смена return 0,50 → 0,25 оставила точную половину прежнего хвоста. Смена room/damping/width/return на 0,80/0,40/0,30/0,55 в той же точке сохранила ненулевой хвост; максимальная разность при дальнейшей обработке одним блоком и блоками по 256 — **0**. Воспроизведение получено и при неизменных параметрах.

## Тест и минимальный патч на согласование

```bash
cmake -S core-dsp -B /tmp/opencode/android-daw-t5-r1a-release \
  -DCORE_DSP_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_EXTENSIONS=OFF '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Wpedantic -Werror'
cmake --build /tmp/opencode/android-daw-t5-r1a-release
/tmp/opencode/android-daw-t5-r1a-release/core_dsp_tests \
  --gtest_filter='OrdinaryReverbDiagnosticTest.*'
```

В [`core-dsp/tests/OrdinaryReverbDiagnosticTest.cpp`](../../core-dsp/tests/OrdinaryReverbDiagnosticTest.cpp) на базе падают `BoundedToneDoesNotOverloadEitherOutput` и `SmallDcOffsetDoesNotOverloadWetReturn`; контрольные шум и lifecycle проходят. Полные прогоны Release, ASan/UBSan и TSan: **231/233** в каждом, только эти два ожидаемых падения; диагностик санитайзеров нет.

После подтверждения: задать диффузорам обычного `StereoReverb` независимый коэффициент 0,5 при настройке, сохранив room-зависимую обратную связь comb-фильтров. Выбрать этот режим явно для `SignalPath::stereoReverb_`: `SmartReverb` использует тот же класс, поэтому прежний режим обратной связи нужно сохранить для его экземпляра. Повторить тест синуса в Live/Float32, DC-проверку обычного режима, сравнение блоков/reset и существующие тесты SmartReverb. Патч не требуется для воспроизведения.

На момент проверки `adb devices -l` не показал устройств. Если нужно подтвердить совпадение с HIL, нужны минимальный проект после «Без стиля» с исходным WAV, свежий WAV-экспорт с планшета и таймкод слышимого хрипа. Для расхождения Live/Export полезна запись Live с тем же фрагментом.
