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

1. Дорожка: Clips → DynamicBiquadEQ (insert, только `vocals`) → ChannelEq →
   gain/pan → посыл `Rev`.
2. Шины: vocals, keys, other. Сумма шин — dry master.
3. Unmasking: ключ — вокальная шина до DynamicBiquadEQ (dry tap), цель —
   шина keys. Вокал не изменяется.
4. Reverb-шина: вход — сумма пост-фейдерных посылов `Rev`. Работает либо
   StereoReverb (режим по умолчанию), либо SmartReverb; одновременно только
   один. Ключ ducking — dry tap вокала.
5. Dry master + reverb return → MasterLimiter.
6. В live после лимитера добавляются Metronome, RefTone и clamp, как раньше.

Общий код тракта (сборка шин, unmasking, reverb-шина, суммирование)
выносится в один класс `core-dsp`, который вызывают и AudioEngine, и
OfflineMixdown. Дублировать порядок обработки в двух местах запрещено.

SmartReverb добавляет задержку только в wet-путь (send), поэтому PDC не
требуется.

## 4. Real-Time контракт

- Все буферы и состояние DSP выделяются при подготовке движка.
- Параметры приходят через атомики (`memory_order_relaxed`) или
  двойной буфер POD-снапшотов с атомарным индексом; применяются на границе
  блока.
- Число полос ограничено kMaxBands = 8; смена числа активных полос — без
  аллокаций.
- Скалярные параметры сглаживаются one-pole на 10 мс, включение и
  выключение модулей — рампой на границе блока, без щелчков.
- Текущее ослабление по полосам и ducking публикуются атомиками для UI.
- В `onAudioReady` запрещены аллокации, мьютексы, I/O, JNI и системные вызовы.

## 5. Пресет стиля (schemaVersion = 4)

Отдельный JSON, версия проекта не меняется. Структура:

- `schemaVersion` (4), `presetName`, `author`, `description`, `createdAt`.
- `style.vocalDynamicEq`: `enabled`, `bands[]` (поля DynamicBandConfig).
- `style.synthUnmasking`: `enabled`, `mode` (`static_carve` | `sidechain_dynamic`),
  `vocalFormants[]`, `bands[]`.
- `style.smartReverb`: `enabled`, `wetHpfFreqHz`, `wetLpfFreqHz`,
  `preDelayMs`, `duckThresholdDb`, `duckRatio`, `duckAttackMs`,
  `duckReleaseMs`, `decayTime`, `damping`, `wetGainDb`, `dryGainDb`.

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
| Wide Ambient | лёгкий де-эссер 7.5 кГц -4 дБ | static_carve, Q 1.5, -2.5 дБ | SmartReverb, decay 2.8 с, pre-delay 35 мс, ducking вкл. |
| Dry Punchy | 200 Гц -6 дБ, ratio 4, attack 2 мс | sidechain, attack 2 мс | StereoReverb, decay 0.6 с |
| Vintage Warmth | 200 Гц -3 дБ, 7.5 кГц -5 дБ | static_carve, 720/1800 Гц, -3 дБ | SmartReverb, decay 1.8 с, LPF 6 кГц, ducking выкл. |

Пресеты хранятся в `app/src/main/assets/presets/style/*.json`.

## 8. UI (MixerScreen, Studio Minimalism)

- Селектор роли дорожки.
- Диалог «Стиль»: список factory-пресетов, состояние применения, ошибки.
- Индикаторы ослабления по полосам и ducking, обновление не чаще 30 Гц.
- Слайдеры по паттерну `pointerInput(Unit) + rememberUpdatedState + consume`,
  отступы `safeDrawing`.

## 9. Критерии приёмки

- [ ] core-dsp: тесты общего класса тракта — порядок обработки, dry tap
      вокала не изменяется, unmasking действует только на keys, переключение
      StereoReverb/SmartReverb, байпас.
- [ ] core-dsp: экспорт и live-путь дают идентичные выходы на одном наборе
      клипов и параметров.
- [ ] Парсинг и валидация пресета v4: round-trip, отклонение невалидного,
      неизвестные поля, 4 factory-пресета загружаются.
- [ ] Kotlin: чтение проекта без `role`, сохранение и загрузка роли, один шаг
      Undo на пресет.
- [ ] Release (-Werror), ASan+UBSan, TSan — зелёные.
- [ ] HIL: пресет применяется на звучащем проекте без щелчков; 30 минут при
      48 кГц / 256 frames со всеми модулями — 0 xruns.