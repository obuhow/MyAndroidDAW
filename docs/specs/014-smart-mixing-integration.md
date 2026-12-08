# Spec 014 — Smart Mixing Integration & Author Style Presets

> Этап: M4. Зависимости: Spec 011 (DynamicBiquadEQ, FftAnalyzer), Spec 012
> (SidechainUnmasker, SmartReverb), Spec 008 (интеграция FX в AudioEngine).

## 1. Цель

Включить DynamicBiquadEQ, SidechainUnmasker и SmartReverb в живой движок и
экспорт, добавить роли дорожек, составной пресет стиля (schema v4) и управление
в MixerScreen.

## 2. Роли дорожек

- В каждой дорожке `project.json` появляется поле `role`:
  `vocals` | `keys` | `other`.
- Отсутствующее или неизвестное значение читается как `other`. Файл при
  чтении не перезаписывается, отдельной миграции нет.
- Роль задаётся пользователем в MixerScreen и сохраняется в проект.

## 3. Сигнальный тракт (одинаковый для Live и Export)

1. Клипы одной дорожки суммируются до insert. Сумма → DynamicBiquadEQ
   (только `vocals`) → ChannelEq → gain/pan → шина роли и post-fader посыл `Rev`.
2. Шины: vocals, общая стереошина Keys и other. Все дорожки роли `keys`
   суммируются в одну stereo Keys bus до обработки; unmasking вызывается один
   раз на суммарной шине, а не отдельно для каждой дорожки. Сумма шин — dry master.
3. Dry key для unmasking — сумма слышимых вокальных дорожек до DynamicBiquadEQ
   и ChannelEq, с учётом mute/solo и gain, но без pan. Цель — общая шина Keys;
   вокал не изменяется.
4. Reverb-шина: вход — сумма post-fader посылов `Rev`, сформированная до
   unmasking. Эффективный
   режим один: SmartReverb активного стиля либо мастер-режим StereoReverb
   (без обработки, если мастер-реверб выключен). A/B bypass восстанавливает
   StereoReverb с его мастер-настройками. Активный реверб обрабатывает
   нулевые блоки, чтобы хвост продолжал затухать при Send=0 и между клипами.
   Feedback диффузоров обоих ревербераторов фиксирован на 0.5.
   Ключ ducking — dry tap вокала.
5. Dry master + reverb return → MasterLimiter.
6. В live после лимитера добавляются Metronome, RefTone и clamp, как раньше.

Live (`AudioEngine`) и Export (`dsp::exportMixToWav`) используют общий
`dsp::SignalPath` из `core-dsp`: сборка шин, unmasking, reverb-шина,
суммирование и лимитер имеют общий порядок обработки.

Для ослабления DynamicBiquadEQ и SidechainDynamic intensity (`0..2`)
масштабирует ограниченный номинальный gain в дБ:
`nominalDb = clamp(rawDb, -depthLimitDb, 0)`,
`appliedDb = clamp(nominalDb * intensity, -depthLimitDb, 0)`,
где `depthLimitDb > 0`. При 100% действует номинальный gain пресета, при
50% от предельных −6 дБ применяется −3 дБ, при 200% защитный предел
сохраняется. SidechainDynamic применяет результат при обновлении
коэффициентов с действующим 16-кадровым cadence и публикует текущий gain фильтра.

Состояние DSP принадлежит стабильному слоту дорожки (`trackIndex`) и имеет
отдельную идентичность владельца (`trackId`/generation). Повторное использование
слота меняет владельца и сбрасывает только его DSP-состояние; временное отсутствие
дорожки и изменения клипов не меняют идентичность.

SmartReverb добавляет задержку только в wet-путь (send), поэтому PDC не
требуется.

## 4. Real-Time контракт

- Память для буферов и состояния DSP и неизменные коэффициенты
  подготавливаются вне audio callback. При изменении настроек допускается
  ограниченное обновление затронутых коэффициентов на границе блока.
- Коэффициенты, зависящие от сигнала, вычисляются в audio thread: Dynamic EQ
  проверяет gain каждого канала на каждом сэмпле, SidechainDynamic следует
  периодичности и порогу изменения из Spec 012. Тождественные пересчёты
  исключаются без изменения DSP-состояния и реакции на сигнал.
- Обычный ChannelEq принимает целевые параметры на границе блока. Во время
  воспроизведения gain полос сглаживается в дБ, а частоты HPF и mid — в Гц
  (one-pole, τ = 10 мс при фактической частоте дискретизации). Один шаг на кадр
  для обоих каналов; RBJ-коэффициенты пересчитываются только для изменившихся
  активных секций, история L/R сохраняется. При старте или смене владельца
  слота начальные параметры применяются сразу. Флаги EQ/HPF сохраняют семантику
  bypass из Spec 007; ChannelEq не зависит от style intensity.
- В callback запрещены heap allocations, mutex, I/O, JNI, `getTimestamp`,
  системные вызовы и ожидания. Проверка RT-бюджета и xruns на целевом Android
  обязательна (см. §9); host benchmark её не заменяет.
- POD-снапшот стиля публикуется через SPSC triple buffer. Атомарный обмен
  индексом с acquire/release передаёт владение слотами: producer не пишет
  в слот, которым владеет единственный audio consumer. Снапшот применяется
  на границе блока. Export получает отдельную согласованную копию состояния
  стиля на управляющей стороне под той же синхронизацией, что и producer.
- Число полос ограничено kMaxBands = 8; смена числа активных полос — без
  аллокаций.
- Style intensity сглаживается на границах блоков; SmartReverb wet ramp
  продвигается раз за стереокадр (τ = 10 мс, AUD-10b). Отсутствие щелчков при
  переключении стиля в звучащем проекте остаётся критерием HIL (§9).
- Текущее ослабление по полосам и ducking публикуются атомиками для UI.
  Для style Dynamic EQ телеметрия содержит фактическое поканальное ослабление
  (L/R) для дорожки; для unmasking публикуется фактически применённый gain
  reduction, в том числе в режиме `static_carve`. Значения сбрасываются при
  bypass/остановке, чтобы UI не показывал устаревшие данные. UI отображает
  метрики выбранной дорожки/шины.

## 5. Пресет стиля (schemaVersion = 4)

Отдельный JSON, версия проекта не меняется. Структура:

- `schemaVersion` (4), `presetName`, `author`, `description`, `createdAt`.
- `style.vocalDynamicEq`: `enabled`, `bands[]` (поля DynamicBandConfig).
- `style.synthUnmasking`: `enabled`, `mode` (`static_carve` | `sidechain_dynamic`),
  `vocalFormants[]`, `bands[]`.
- `style.smartReverb`: `enabled`, `wetHpfFreqHz`, `wetLpfFreqHz`,
  `preDelayMs`, `duckThresholdDb`, `duckRatio`, `duckAttackMs`,
  `duckReleaseMs`, `decayTime`, `damping`, `wetGainDb`, `dryGainDb`.
  `dryGainDb` принимается и валидируется для совместимости schema v4; посыл
  обрабатывает только wet, поэтому значение не применяется к dry master.
  При активном SmartReverb `roomSize = clamp(decayTime / 4, 0, 1)`;
  `decayTime` задаёт размер комнаты, без гарантии равенства измеренному RT60.

Правила:

- Валидация типов и диапазонов до применения; невалидный пресет отклоняется
  целиком, состояние движка не меняется, UI показывает ошибку.
- Неизвестные поля игнорируются. Файл без `schemaVersion` или с версией
  выше 4 отклоняется.
- `vocalDynamicEq.enabled = false` — пресет на голос не влияет;
  `synthUnmasking.mode` выбирает способ обработки клавиш;
  `smartReverb.enabled = false` оставляет StereoReverb.

## 6. Применение пресета

- Применяются настройки Dynamic EQ, unmasking и reverb-шины. Отправные
  посылы, ChannelEq и лимитер не меняются.
- Если в проекте нет дорожки `vocals`, вокальная часть пропускается.
- Если нет дорожки `keys`, unmasking выключен, остальные части применяются.
  В MixerScreen показывается состояние «нет дорожки клавиш».
- Применение пресета — один шаг Undo/Redo.

## 7. Factory-пресеты

| Пресет | Vocal Dynamic EQ | Unmasking | Reverb |
|---|---|---|---|
| Intimate Vocal | 200 Гц -4 дБ, 600 Гц -5 дБ, 7.5 кГц -6 дБ | sidechain, 720/1240/2650 Гц | SmartReverb, decay 1.6 с, pre-delay 20 мс, ducking вкл. |
| Wide Ambient | лёгкий де-эссер 7.5 кГц -4 дБ | static_carve, Q 1.5, -2.5 дБ | SmartReverb, decay 3.5 с, pre-delay 35 мс, ducking вкл. |
| Dry Punchy | 200 Гц -6 дБ, ratio 4, attack 2 мс | sidechain, attack 2 мс | SmartReverb выключен; мастер-реверб проекта, если включён. Значение 0.6 с из пресета не применяется. |
| Vintage Warmth | 200 Гц -3 дБ, 7.5 кГц -5 дБ | static_carve, 720/1800 Гц, -3 дБ | SmartReverb, decay 2.0 с, LPF 8 кГц, ducking unity (ratio 1). |

Пресеты хранятся в `app/src/main/assets/presets/style/*.json`.

## 8. UI (MixerScreen, Studio Minimalism)

- Селектор роли дорожки.
- Диалог «Стиль»: список factory-пресетов, состояние применения, ошибки.
- Индикаторы ослабления по полосам и ducking, обновление не чаще 30 Гц.
- Слайдеры по паттерну `pointerInput(Unit) + rememberUpdatedState + consume`,
  отступы `safeDrawing`.

## 9. Критерии приёмки

- [x] core-dsp: тесты общего класса тракта — порядок обработки, dry tap
      вокала не изменяется, unmasking действует только на keys, переключение
      StereoReverb/SmartReverb, байпас.
- [x] core-dsp: экспорт и live-путь дают идентичные выходы на одном наборе
      клипов и параметров.
- [x] Парсинг и валидация пресета v4: отклонение невалидного,
      неизвестные поля, 4 factory-пресета загружаются.
- [x] Round-trip самого JSON пресета v4 (отдельно от round-trip `ProjectStore`).
- [x] Kotlin: чтение проекта без `role`, сохранение и загрузка роли, один шаг
      Undo на пресет.
- [x] Release (-Werror), ASan+UBSan, TSan — зелёные.
- [x] ChannelEq: переходы gain/частоты с τ = 10 мс, сохранение истории и
      идентичности дорожки; постоянные настройки Live/Float32 Export в пределах `2e-6`.
- [x] Измерен decay mapping factory-пресетов на 44,1/48/96 кГц; результаты и
      ограничения приведены в [отчёте T10](../reports/T10-final.md).
- [ ] HIL: пресет применяется на звучащем проекте без щелчков; 30 минут при
      48 кГц / 256 frames со всеми модулями — 0 xruns.

### T9 acceptance record

См. [отчёт T9](../reports/T9-validation.md). Все 16 factory-сценариев
совпали побитово с `4e96a84`; max error Live/Float32 Export — 0 при допуске
`2e-6`. Проверены восстановление M2/M3 через `ProjectStore` и production
логика применения сохранённого стиля, сохранение 175% при смене стиля,
очистке и Undo/Redo, а также неизменность файла и текущего состояния при
отказе. Kotlin и native валидация unmasking согласованы со Spec 012.
Финальные локальные проверки: 297 C++ тестов в каждой конфигурации, 121
Kotlin-тест, `assembleDebug`. Host-проверки не покрывают Android JNI E2E и HIL.

### M4-FINAL acceptance record

Round-trip JSON пресета v4 закрыт на production serializer
`StylePresetSerializer` рядом с `StylePresetParser`
(`app/src/main/java/com/daw/ui/studio/StylePreset.kt`). Сериализатор валидирует
модель до записи и не выпускает документ, который парсер отвергнет. 14 Kotlin
тестов (`StylePresetRoundTripTest`) проверяют все четыре factory-пресета,
семантическое равенство известных полей, порядок полос и formants, смешанные
active/inactive полосы, оба режима unmasking, Wide Ambient `wetGainDb=+2`,
граничные значения, Unicode/экранирование, defaults, отключённые секции и
равенство production payload `toNativePayload()`. Неизвестные поля по
контракту игнорируются и могут быть потеряны. См.
[отчёт M4-FINAL-AUDIT](../reports/M4-FINAL-AUDIT.md).
