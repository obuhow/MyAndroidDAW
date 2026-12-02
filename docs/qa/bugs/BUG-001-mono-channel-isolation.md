# BUG-001: Нет изоляции каналов в режимах Mono In 1 и Mono In 2

- **Severity:** Major — нарушено требование M1 о раздельной записи входов
- **Priority:** High
- **Status:** Fixed — подтверждено 2026-12-02: изоляция каналов на сборке `f7afdb3` через `InputPreset::VoiceRecognition` (P6), утечка ниже −100 dBFS; см. [Test Run #002](../runs/test-run-m1-002.md)
- **Блокирует:** M1 Definition of Done ([PRD §8](../../PRD.md), пункт 2) и FR-M1-02 — снято
- **Found in:** `app-debug.apk`, ветка `ci/android-apk-build`, прогон [Test Run #001](../runs/test-run-m1-001.md), 2026-12-02
- **Коммит проверенной ветки:** [`530e468b7ef3e15a71de65f892b4ae6bf9e0f41f`](https://github.com/obuhow/MyAndroidDAW/commit/530e468b7ef3e15a71de65f892b4ae6bf9e0f41f)
- **Последний HIL-прогон:** ветка `fix/001-explicit-stereo-mask`, сборка по `f7afdb3` (P4–P7 + дефолт P6)
- **Environment:** Xiaomi Pad 7 (HyperOS) + Focusrite Scarlett Solo 3rd Gen; точная версия Android и схема USB-подключения не указаны
- **Связанные документы:** [Test Strategy](../../TEST_STRATEGY.md) · [HIL checklist](../../HIL_CHECKLIST.md) · [Test Run #001](../runs/test-run-m1-001.md) · [Test Run #002](../runs/test-run-m1-002.md)

## Описание

При выборе моно-источника (`Mono In 1 (XLR)` или `Mono In 2 (Inst)`) в запись попадает сигнал с соседнего входа USB-аудиоинтерфейса. Это противоречит требованиям из [Test Strategy](../../TEST_STRATEGY.md) к изоляции входных каналов и критериям раздела «Маршрутизация входных каналов» в [HIL checklist](../../HIL_CHECKLIST.md).

## Шаги воспроизведения

1. Подключить Focusrite Scarlett Solo 3rd Gen к Xiaomi Pad 7.
2. Подключить микрофон к **Input 1 (XLR)** и инструмент/синтезатор к **Input 2 (Inst)**.
3. Выбрать источник **`Mono In 1 (XLR)`**.
4. Начать запись и подать сигнал только на **Input 2 (Inst)**, оставив Input 1 без сигнала.
5. Остановить запись и воспроизвести полученный файл.
6. Повторить тест для **`Mono In 2 (Inst)`**, подав сигнал только на **Input 1 (XLR)**.

Для повторной проверки зафиксировать gain, режимы входов Scarlett, Direct Monitor и способ прослушивания; исключить акустическое проникновение. HIL checklist требует проверять по одному источнику и оценивать возможный кроссток относительно измеримой шумовой/аппаратной нормы.

## Ожидаемый результат

- В режиме `Mono In 1 (XLR)` mono-файл содержит только сигнал Input 1; сигнал, поданный только на Input 2, отсутствует в пределах измеримой шумовой/аппаратной нормы.
- В режиме `Mono In 2 (Inst)` mono-файл содержит только сигнал Input 2; сигнал Input 1 не копируется в файл.
- Если Android/Oboe route не предоставляет ожидаемую конфигурацию каналов, запись должна блокироваться понятной диагностикой, а не молча суммировать или переназначать входы.

## Фактический результат

- При выбранном `Mono In 1 (XLR)` сигнал с инструментального входа (Input 2) всё равно записывается.
- При выбранном `Mono In 2 (Inst)` сигнал с микрофонного входа (Input 1) всё равно записывается.

Оба случая отмечены как FAIL в [Test Run #001](../runs/test-run-m1-001.md). В исходной записи не приложены WAV-файлы, измерения кросстока, логи Oboe или сведения о фактическом числе каналов открытого потока.

## Наблюдения и непроверенные гипотезы

Исходная QA-запись сообщает, что `InputRouterTest.cpp` прошёл 20/20 на Linux. Эти тесты сами по себе не подтверждают фактическую маршрутизацию Android Audio HAL / Oboe. Причина дефекта пока не установлена; следующие пункты — только гипотезы для диагностики:

1. **Не выбран USB device ID:** `AudioStreamBuilder` может не получать `setDeviceId(usbDeviceId)`, и поток может открыться с другим input route.
2. **Фактическая конфигурация потока отличается от запрошенной:** Android AudioFlinger/HAL может открыть mono-вход вместо stereo, выполнить downmix или продублировать канал; нужно сравнить запрошенные и фактические параметры после `openStream()`, включая `stream->getChannelCount()`.
3. **Акустическое проникновение / Direct Monitor:** сигнал может попадать в микрофон акустически; повторить контролируемый тест с отключённым Direct Monitor и закрытыми наушниками, не меняя остальные условия.

Ни одна из этих гипотез не является подтверждённой root cause.

## Данные для повторного прогона и диагностики

- Заполнить обязательные поля протокола из [HIL checklist](../../HIL_CHECKLIST.md): commit и версия приложения/Android build, схема USB и питание, Oboe backend и выбранное устройство, фактические sample rate/формат/channel count, buffer size/frames per burst.
- Использовать разные контролируемые тестовые сигналы для Input 1 и Input 2; сохранить исходные WAV и, если возможно, отдельные каналы/метры.
- Повторить каждый mono-тест с сигналом только на целевом и только на противоположном входе; записать Direct Monitor и результат контрольного теста на акустическое проникновение.
- Сохранить логи открытия/закрытия Oboe stream и фактические параметры устройства. Проверить выбор USB device ID и поведение при неподдерживаемой конфигурации.
- После исправления повторить обе mono-проверки и `Stereo In 1-2`; обновить статус этого дефекта и приложить новый run record.

## Диагностика и попытка исправления (2026-12-02)

Скриншоты HIL на сборках `26f1f74` и `098fd92` (Xiaomi Pad 7, Device ID 203, AAudio,
2 канала, 48 kHz, `SharingMode=Shared`, `InputPreset=Unprocessed`, затем
`ChannelMask=Stereo`) показывают `Raw L == Raw R == Recorded` во всех трёх режимах и
на всех уровнях сигнала (0,026 / 0,028 / 0,037 / 0,083 / 0,156).

Пики считаются в `onAudioReady` **до** `dsp::InputRouter`, поэтому дублирование
возникает ниже по стеку — в буфере захвата Android/Oboe, а не в роутинге.
`InputRouterTest` (20/20 на Linux, включая ASan/UBSan и TSan) подтверждает, что
`MonoIn1` берёт `input[2*n]`, а `MonoIn2` — `input[2*n+1]`. Если HAL отдаёт
`L == R`, оба mono-файла неизбежно идентичны; приложение не может восстановить
утраченный канал средствами DSP.

Изменения в ветке `fix/001-explicit-stereo-mask` и последующей:

1. Явный запрос `ChannelMask::Stereo` вместо только `setChannelCount(2)` и отказ от
   записи при фактическом `ChannelMask != Stereo`.
2. `InputPreset::Unprocessed` заменён на `InputPreset::Generic`: по
   [oboe#614](https://github.com/google/oboe/issues/614) и
   [SO 55979907](https://stackoverflow.com/questions/55979907/) именно голосовые/
   `Unprocessed` пресеты на части устройств (включая Xiaomi, см. oboe discussion #982)
   открывают моно-путь с дублированием в стерео, тогда как `Generic`/`Camcorder`
   дают настоящий стерео-USB-профиль. Для USB-устройства AGC неприменим, поэтому
   замена пресета не меняет тракт усиления.
3. Lock-free детектор независимости каналов в callback: накапливает
   `sum|L-R| / sum(|L|+|R|)` за блок, публикует через `std::atomic<float>`, считает
   подряд идущие блоки с идентичными каналами при наличии сигнала. При 8 блоках
   (~160 мс) UI показывает явное предупреждение вместо молчаливой записи
   «изолированного» файла. Никаких аллокаций, мьютексов, I/O или JNI в callback.

Метрика `L/R independence` даёт однозначный HIL-сигнал: при сигнале только на одном
входе и корректном стерео-тракте она близка к **1,0**, при дублировании HAL — к **0**.

**Статус остаётся `Open`.** HIL-ретест на сборке `07a64a3` (APK с `Generic`,
`ChannelMask=Stereo`, `ChannelConversion=Forbidden` и lock-free детектором)
**опроверг гипотезу о пресете**: скриншоты показывают
`L/R independence: 0,00`, `Raw L == Raw R == Recorded == 0,020/0,019` и
`WARNING: Android HAL is duplicating a mono capture into both L/R channels`.
Каналы идентичны посемпльно, а не только по пику. Стрим: `Device ID=203`,
`AAudio`, `Channels=2`, `48000`, **`SharingMode=Shared` при запрошенном
`Exclusive`**, `FramesPerBurst=960`. Устройство в списке:
`USB-Audio-ScarlettSoloUSB · ID203 · 2ch`.

Падение `Exclusive → Shared` означает, что MMAP/FAST-путь AAudio недоступен и
захват идёт через legacy AudioFlinger RecordThread, который открывает USB-карту
в mono и дублирует канал в стерео **до** Oboe callback. Наиболее вероятный
блокирующий фактор — `AudioFormat::Float` + `PerformanceMode::LowLatency` +
`Exclusive`: заголовок Oboe явно предупреждает, что Float может помешать
low-latency input path на legacy AAudio. Ни один из уже использованных рычагов
(`setDeviceId`, явный Stereo mask, запрет channel conversion, `Generic`) не
меняет решения HAL.

### Следующий шаг: матрица профилей в одном APK (ветка `fix/001-explicit-stereo-mask`)

Чтобы не слать по одной догадке за сборку, в UI добавлен выбор профиля захвата
(`CaptureProfile`), все варианты используют `InputPreset::Generic` и float-callback,
но по-разному открывают HAL:

| Профиль | Конфигурация |
|---|---|
| `P0` | `setFormatConversionAllowed(true)` (Oboe откроет нативный PCM HAL → convert в float), `SharingMode=Shared`, `PerformanceMode=None` |
| `P1` | то же + `Exclusive` + `LowLatency` + `ChannelMask::Stereo` |
| `P2` | `setAudioApi(OpenSLES)` — полностью другой backend, `ChannelCount=2` |
| `P3` | предыдущая конфигурация (Float, `LowLatency`, `Exclusive`, без format conversion) — A/B контроль |
| `P4` | конфигурация P0 + `InputPreset::Unprocessed` |
| `P5` | конфигурация P0 + `InputPreset::Camcorder` |
| `P6` | конфигурация P0 + `InputPreset::VoiceRecognition` |
| `P7` | конфигурация P0 + `InputPreset::VoicePerformance` |

`P4`–`P7` добавлены после локализации причины (см. «Изоляция причины»):
проверяют, обходит ли другой input source EC-цепочку Qualcomm PAL.
Фактический пресет выводится в диагностику как `InputPreset=...`.

В диагностику добавлены `Format`, `HardwareFormat`, `FormatConversion`,
`PerformanceMode`, `Profile`. Критерий остаётся прежним: при сигнале только на
одном физическом входе `L/R independence ≈ 1,0` = настоящий стерео-канал,
`≈ 0` + WARNING = HAL по-прежнему дублирует. Проверка маски ослаблена только
для OpenSL ES (там нет API channel mask), фактические 2 канала проверяются всегда.

### Результат HIL-прогона матрицы профилей (сборка `b8c5bba`)

| Профиль | HardwareFormat | FormatConversion | L/R independence | Примечание |
|---|---|---|---|---|
| P0 | I24 | Allowed | 0,00 | WARNING, Raw 0,047 / 0,027 |
| P1 | I24 | Allowed | 0,00 | WARNING, Raw 0,023 |
| P2 | Unspecified | Allowed | 0,00 | **Raw 0,000, Estimated Latency 0,00** — поток открыт, но данные не приходят |
| P3 | I24 | Forbidden | 0,00 | WARNING, Raw 0,023…0,647 |

`HardwareFormat=I24` подтверждает, что `setFormatConversionAllowed(true)` реально
достучался до нативного 24-битного USB-формата Scarlett. Тем не менее каналы
остаются посемпльно идентичными во всех профилях и на всех уровнях сигнала.
Дублирование находится **ниже уровня формата, channel mask, input preset и
audio backend** — все рычаги приложения/Oboe исчерпаны.

**P2 не работоспособен по причине платформы:** OpenSL ES объявлен deprecated
с Android 13 (API 30+) и на HyperOS/Android 14+ открывает поток без capture-данных.
Профиль оставлен в UI с честной подписью, но не является кандидатом на фикс.

**Критический пробел в тесте:** ни в одном прогоне не подавались *разные* сигналы
на Input 1 и Input 2. `L/R independence = 0,00` одинаково совместимо с двумя
причинами: (а) HAL дублирует mono, (б) на оба физических входа уже приходит один
и тот же сигнал (например, Direct Monitor / общий источник / акустическое
проникновение). Контрольный тест — подать **разные тоны** (например 440 Гц на XLR
и 1000 Гц на Inst): настоящий стерео даст `≈ 1,0` даже при активных обоих входах,
дублирование останется `0,00`. Подсказка добавлена в UI.

**Валидация самого измерителя:** добавлен self-test — та же функция
`channelIndependence()`, что и в реальном callback, прогоняется по синтетическому
стереобуферу и показывает в UI `0,88` (ожидаемое 0,875). Если self-test показывает
`0,88`, а живой поток `0,00`, метрика исправна и разница реальна.

### UI

- Убрано `android:screenOrientation="landscape"`: приложение работает в portrait
  и landscape. `configChanges` сохранён (добавлены `screenLayout` /
  `smallestScreenSize`), чтобы поворот **не пересоздавал Activity** и не убивал
  нативный движок / текущий дубль.
- Кнопки transport перенесены в `FlowRow` — в узком экране они переносятся, а не
  обрезаются. Диагностика потока печатается построчно.

### Self-test на устройстве (`0f683ba`)

Скриншоты в portrait подтверждают: **`Detector self-test (synthetic stereo): 0,88`**
при живом `L/R independence: 0,00`. Измеритель исправен (ожидаемое 0,875), значит
посемпльная идентичность каналов реальна, а не артефакт метрики. Стрим на P3:
`Device ID=203`, `AAudio`, `Channels=2`, `48000`, `SharingMode=Shared`,
`ChannelMask=Stereo`, `Format=Float`, `HardwareFormat=I24`, `Profile=3`.

Пользователь также сообщает, что запись идёт с микрофона при любом выбранном
канале — это согласуется с `L/R independence = 0,00`: если HAL отдаёт один и тот же
моно-поток в обоих каналах, `Mono In 1` и `Mono In 2` физически неразличимы.

**Статус остаётся `Open`:** причина на уровне HAL/audio policy или физического
тестового сигнала не подтверждена. До контрольного теста разными тонами приложение
обязано явно блокировать запись с обещанием изоляции, а не подменять каналы
(см. `docs/HIL_CHECKLIST.md` §2 и `docs/ARCHITECTURE.md` §4).

### Компактная верстка для portrait

По просьбе тестировщика экран переработан под один вертикальный полноформатный
экран (854×1280): переключатели устройств / профилей / источников сведены в
`RadioGrid` по две колонки, инфостроки (пики, self-test, диагностика потока,
xrun/latency) объединены в абзацы вместо столбца, отступы `12→4 dp`, паддинг
`24→12 dp`, кнопки transport в `FlowRow`. Сохранён `verticalScroll` как страховка
на случай маленького экрана. Логика аудио не менялась.

## Исправление: fail-closed при дублировании каналов (2026-12-02)

Контракт из [ARCHITECTURE.md §4](../../ARCHITECTURE.md) и
[HIL checklist §2.3](../../HIL_CHECKLIST.md) реализован в
`AudioEngine`:

1. Захват по-прежнему открывается как **настоящая стереопара** с явным
   `ChannelMask::Stereo`; `Mono In 1/2` выбираются из неё программно. Открыть
   отдельный правый канал через AAudio нельзя: допустимые input-маски — только
   mono (front-left) и stereo, поэтому `Mono In 2` не может быть получен
   mono-потоком.
2. После `openStream()` проверяются фактические `Channels=2`,
   `ChannelMask=Stereo` (для AAudio) и `HardwareChannels`. Если железо отдаёт
   меньше каналов, чем заявляет Oboe, запись не начинается: это уже признак
   дублирования на уровне HAL.
3. В `onAudioReady` существующий lock-free детектор `L/R independence`
   теперь не только показывает предупреждение, но и **останавливает запись**
   после 8 подряд блоков с идентичными каналами при наличии сигнала. В callback
   по-прежнему нет аллокаций, мьютексов, I/O и JNI.
4. Поток-писатель при срабатывании детектора прекращает запись, закрывает WAV и
   **удаляет файл**. Невалидный дубль не остаётся на диске как «успешный» take.
5. UI получает из `nativeGetRecordingError()` явную причину, а не общее
   «audio error»; предупреждение дополнено текстом о блокировке и удалении
   невалидного дубля.

Диагностика потока теперь содержит `Source`, `HardwareChannels` и
`DuplicateOverride`, чтобы HIL мог отличить «HAL отдал mono» от «HAL отдал
stereo, но продублировал каналы» и видеть, был ли включён диагностический
override.

**Ожидаемое поведение после фикса:**

- При независимых L/R (`L/R independence ≈ 1,0`) `Mono In 1` и `Mono In 2`
  записываются раздельно, как и раньше.
- При дублировании (`L/R independence ≈ 0,0`) запись автоматически
  останавливается, WAV удаляется, в статусе показывается причина. Это
  соответствует требованию «блокировать запись с понятной диагностикой, а не
  молча подменять каналы».
- `Stereo In 1-2` при дублировании также блокируется, потому что валидной
  стереопары в этом route нет.

### Диагностический override `Record anyway`

После HIL-проверки `c513b9f` выяснилось, что при дублировании запись стартует и
почти сразу останавливается — это ожидаемый fail-closed, а не сбой открытия
потока: в диагностике видны `Channels=2`, `HardwareChannels=2`,
`ChannelMask=Stereo`, но `L/R independence=0,00`.

Чтобы можно было исследовать сам WAV, не отключая защиту по умолчанию, добавлен
явный чекбокс **`Record anyway (diagnostic)`**:

- по умолчанию выключен, и поведение остаётся fail-closed;
- при включении разрешает сохранить дублированный take для анализа;
- UI и `DuplicateOverride=Allowed` в диагностике явно показывают, что take не
  является channel-isolated;
- override не обходит проверки открытия потока (`Channels=2`,
  `ChannelMask=Stereo`, `HardwareChannels`): он влияет только на реакцию
  realtime-детектора на уже открытый дублированный поток.

Это временный диагностический рычаг, а не исправление изоляции каналов: если
HAL отдаёт одинаковые L/R, приложение по-прежнему не может восстановить
потерянный канал.

### HIL-ретест сборки `fee2d90`

- Override работает: при включённом `Record anyway (diagnostic)` запись не
  останавливается, статус показывает
  `Recording to ... (diagnostic duplicate override enabled)`, предупреждение
  честно сообщает, что take не channel-isolated.
- Дублирование сохраняется при `DuplicateOverride=Allowed` и на всех режимах:
  `Raw L == Raw R`, `L/R independence=0,00`, self-test `0,88`.
- Диагностика открытого потока: `AAudio`, `Channels=2`, `HardwareChannels=2`,
  `ChannelMask=Stereo`, `48000`, `SharingMode=Shared`, `FramesPerBurst=960`,
  `Format=Float`, `HardwareFormat=I24`, `ChannelConversion=Forbidden`,
  `InputPreset=Generic`, `PerformanceMode=None`.
- Наблюдение вне BUG-001: в тех же прогонах playback останавливается с
  `Playback stopped by an audio error`, underruns ≈ 323–1135 при capture
  overruns = 0. Оформлять отдельным дефектом, на изоляцию каналов не влияет.

Вывод: fail-closed и диагностический override работают как заявлено, но
**изоляция каналов не исправлена**. Причина не в `InputRouter`, не в channel
mask, не в input preset, не в формате и не в выборе backend.

## Гипотеза с потенциалом: mono → stereo expansion в USB HAL

Просмотр AOSP `hardware/libhardware/modules/usbaudio/audio_hal.c` даёт механизм,
который в точности объясняет наблюдаемое: `L == R` при `Channels=2` и
`HardwareChannels=2`.

1. HAL открывает input stream с `in->hal_channel_count`, полученным из
   запрошенной маски (у нас — stereo → 2), и сообщает это AudioFlinger.
2. Для ALSA он берёт **фактическое** число каналов устройства:
   `in->config.channels = profile_get_closest_channel_count(...)`.
3. В `in_read()` сравниваются `num_device_channels` (что реально отдаёт ALSA) и
   `num_req_channels` (что обещано AudioFlinger). При расхождении вызывается
   `adjust_channels(...)`.
4. `adjust_channels()` при `in=1, out=2` идёт в `expand_channels()` →
   макрос `EXPAND_MONO_TO_MULTI`, который **копирует единственный канал во все
   выходные** (`system/media/audio_utils/channels.cpp`).

То есть если планшетный kernel/HAL видит у Scarlett **один** capture-канал,
Android штатно «расширяет» его в стерео дублированием — ровно наш симптом.
Приложение в этом случае физически не может получить второй канал: данных о нём
нет ни в одном буфере выше HAL.

Альтернативная ветка: устройство действительно отдаёт по USB одинаковые L/R
(например, из-за выбранного alt-setting или режима class-compliant на Android).
Обе ветки проверяются дешёвыми внешними тестами и обе означают, что фикса в
коде приложения нет.

### Решающие проверки (в порядке стоимости)

1. **Что видит kernel планшета** (одна команда, ничего не пересобирать):
   `adb shell cat /proc/asound/card*/stream0` при подключённой Scarlett, плюс
   `adb shell cat /proc/asound/cards` и
   `adb shell cat /sys/kernel/debug/usb/devices` (если доступен root/eng).
   Смотреть `Capture: ... Channels: N` для Scarlett.
   - `Channels: 2` → устройство/kernel отдают стерео, дублирование происходит
     выше (HAL/AudioFlinger) → ветка B.
   - `Channels: 1` → HAL расширяет mono в stereo → ветка A, причина найдена.
2. **Что делает Android во время дублированной записи:**
   `adb shell dumpsys media.audio_flinger` и `adb shell dumpsys audio`.
   Смотреть channel count у RecordThread и у потока HAL, наличие
   resampler/downmix и подключённых input-эффектов (AEC/NS/AGC, вендорные
   эффекты HyperOS). Аналогия: на Windows «Audio Enhancements» даёт тот же
   симптом — stereo-источник записывается как одинаковая mono-копия.
3. **Ground truth по самому интерфейсу** (исключает и процедуру теста):
   подключить ту же Scarlett к PC/Mac, подать **разные** тоны (например 440 Гц
   на XLR и 1000 Гц на Inst) и записать стерео (`arecord -D hw:... -c 2` или
   любой DAW). Разные каналы → устройство исправно, проблема в Android-хосте;
   одинаковые → интерфейс/кабель/режим, и приложение тут ни при чём.

### Решение по статусу

- Severity остаётся **Major**, Priority **High**: дефект нарушает FR-M1-02 и
  блокирует пункт 2 M1 DoD, но благодаря fail-closed не портит данные молча.
- В техдолг **пока не переводится**: остались две проверяемые гипотезы с
  дешёвыми решающими тестами (1 и 3 выше). Перевод в tech debt оправдан только
  после них и только с зафиксированной причиной уровня платформы.
- Если проверки подтвердят ветку A/B, приложение-Oboe-фикса не существует:
  остаётся либо документированное ограничение платформы (с waiver на пункт 2
  M1 DoD), либо отдельный проект доступа к USB/ALSA в обход AudioFlinger, что
  противоречит [ADR-001](../../adr/001-oboe-over-custom-usb-driver.md).

## Изоляция причины (2026-12-02, adb/dumpsys + PC-тест)

Серия диагностик с рабочим adb (планшет bc22a7ea, Wi-Fi-adb после
`adb tcpip 5555`) разделила ответственность между картой и планшетом.

### Что показал планшет

- `/proc/asound/*` и `tinycap` недоступны shell-пользователю (SELinux,
  production-сборка, `adb root` запрещён, `su` отсутствует) — прямого
  kernel-уровня с планшета не получить.
- `dumpsys media.audio_flinger` во время записи (`fee2d90`, `Record anyway`):
  RecordThread `AudioIn_6B6`, `Standby: no`,
  `HAL format: 24_BIT_PACKED`, `Channel count: 2`,
  `Channel mask: 0x0000000c (left, right)`,
  `Input device: 0x82000000 (AUDIO_DEVICE_IN_USB_HEADSET)`,
  `Audio source: 1 (AUDIO_SOURCE_MIC)`, `HAL frame count: 960`,
  `Frames read: 3 143 040`, `0 Effect Chains`.
- **Захват идёт не через AOSP `usbaudio` HAL**: секция `USB audio module:`
  присутствует, но `No input streams`. Тракт — вендорский `PrimaryHal adev`
  с Qualcomm **PAL** (`PAL HIDL enabled`); PAL открыл поток как
  `PAL_STREAM_DEEP_BUFFER` (не low-latency — согласуется с
  `SharingMode=Shared`, `PerformanceMode=None`).
- **PAL включает EC-цепочку на TX-потоке**: logcat при старте записи
  `checkandEnableECForTXStream_l: setting EC[ON] for usecase 2 of device 35`
  (`ec_enable_setting:1`), при остановке — `EC[OFF]`. EC-тракт у Qualcomm —
  моно-обработка; размножение результата в оба канала даёт посемпльное `L==R`.
- Диагностический стерео-дубль из приложения (`Stereo In 1-2`, override):
  `2 ch, 24-bit, 48000 Hz, 19.92 s`, `peak L/R 0.7952/0.7952`,
  **`max |L-R| = 0.000000`, independence 0.000** — каналы бит-в-бит
  идентичны. Это цифровая копия, а не акустика/кроссток/Direct Monitor.

### Что показала та же карта на PC (Linux, arecord)

- ALSA: `card 2: USB [Scarlett Solo USB]`, hw-параметры устройства:
  **`CHANNELS: 2`** (единственный вариант — mono alt-setting у карты нет),
  `FORMAT: S32_LE`, `RATE: [44100 192000]`.
- Контрольная запись (сигнал сначала только в Input 1, затем только в
  Input 2): `L/R independence = 0.944`; посекундный анализ — первые ~11 c
  доминирует L (rms ~0.4–0.6 при R ~0.13), далее доминирует R
  (rms ~0.7–0.8 при L ~0.003). Карта отдаёт полностью изолированные каналы:
  микрофон → L, инструмент → R.

### Вывод

1. Карта и USB-тракт исправны и честно стерео (доказано на PC).
2. Ядро не может открыть карту как mono — у устройства нет mono-варианта.
3. Приложение получает 2 канала, но бит-идентичные.
4. Значит, дублирование выполняется **между kernel ALSA и приложением —
   внутри вендорского аудио-стека Xiaomi Pad 7 (HyperOS): Primary HAL /
   Qualcomm PAL**, с EC-цепочкой TX-потока как главным подозреваемым.

Ранее рассмотренная гипотеза mono→stereo expansion в AOSP `usbaudio` HAL
отпадает: этот HAL загружен, но в тракте захвата не участвует.

### Последний рычаг приложения: input source

PAL включает EC именно для MIC-source deep-buffer TX-потока
(`Audio source: 1 (MIC)` — так маппится `InputPreset::Generic`). Остался один
обходной кандидат: открывать запись с другим source —
`UNPROCESSED` / `CAMCORDER` / `VOICE_RECOGNITION` — и проверять по
`dumpsys media.audio_flinger` (строка `Audio source:`) и logcat PAL
(`EC[ON/OFF]`), что source реально дошёл и EC выключился.

Прошлый тест с `InputPreset::Unprocessed` не является опровержением: тогда не
проверялось, какой source реально доставлен до HAL (framework может молча
подменить UNPROCESSED на MIC, если профиль устройства не декларирует
unprocessed).

- Если другой source отключает EC и возвращает independence ≈ 1.0 — BUG-001
  закрывается фиксом в приложении (выбор source в настройках захвата).
- Если все source дают `L==R` — причина окончательно за платформой: техдолг
  с формулировкой «Xiaomi Pad 7/HyperOS: Qualcomm PAL дублирует каналы
  USB-захвата», waiver на пункт 2 M1 DoD, fail-closed остаётся; реальный фикс
  потребовал бы обхода AudioFlinger (противоречит
  [ADR-001](../../adr/001-oboe-over-custom-usb-driver.md)).

## Фикс: `InputPreset::VoiceRecognition` (2026-12-02)

Профили P4–P7 (сборка по `f7afdb3`) проверены на том же планшете/карте:

| Профиль | Source в системе | Результат |
|---|---|---|
| P4 · Unprocessed | `UNPROCESSED` (подтверждён системным логом) | `L/R independence = 0,00` — дубль |
| P5 · Camcorder | — | дубль |
| **P6 · VoiceRecognition** | PAL usecase 10, **`EC is disabled`** | **`independence = 0,85–0,94`, изоляция** |
| P7 · VoicePerformance | — | дубль |

Ключевой logcat PAL для P6:

```
checkandEnableECForTXStream_l: Enter: setting EC[ON] for usecase 10 of device 35.
PAL: EC is disabled for usecase 10 of device 35.
```

Вместо deep-buffer usecase 2 с активной EC-цепочкой (MIC/Generic) поток
VoiceRecognition открывается как usecase 10, где EC не применяется — каналы
проходят без дублирования.

### Приёмочный тест M1 (FR-M1-02), P6, override выключен

| Дубль | Режим | Физический сигнал | Файл |
|---|---|---|---|
| A | `Mono In 1` | голос в микрофон (Input 1) | rms 0,70 — голос записан |
| B2 | `Mono In 2` | тот же голос, Input 2 отключён | **peak 0,00002, rms 0,00001 (−100,4 dBFS)** |
| C | `Stereo In 1-2` | голос в микрофон | L rms 0,17 (голос), R rms 0,12 — постоянный ~1,2 кГц тон, корреляция L/R 0,0155 |

Утечка микрофона в `Mono In 2` — ниже −100 dBFS, т.е. отсутствует на уровне
шумового пола. `Stereo In 1-2` отдаёт независимые каналы (R в дубле C —
тестовый тон с телефона в инструментальном входе, тот же сигнал присутствовал
и в PC-записи; к утечке отношения не имеет).

### Почему это фикс, а не совпадение

1. Карта подтверждена честной на PC (independence 0,944, mic→L, inst→R).
2. На планшете MIC-source пути (Generic/Unprocessed/Camcorder/VoicePerformance)
   дают бит-идентичные каналы из-за EC-цепочки PAL.
3. VoiceRecognition-path снимает EC (logcat) и восстанавливает независимость
   каналов, что подтверждено и метрикой на экране, и анализом WAV-файлов.

### Что изменилось в коде

- Дефолтный профиль захвата при старте приложения — **P6 · VoiceRecognition**
  (раньше P0). Матрица P0–P7 сохранена для диагностики на других устройствах.
- `InputPreset=` в диагностике показывает фактический пресет потока.
- Fail-closed детектор дублирования и `Record anyway (diagnostic)` сохранены:
  на других устройствах/прошивках EC-поведение PAL может отличаться, защита
  по-прежнему обязана блокировать невалидный дубль.

**Ограничение фикса (честная запись):** выбор source, обходящий vendor-обработку,
найден эмпирически для Xiaomi Pad 7 (HyperOS, Snapdragon/Qualcomm PAL). На других
хостах поведение может отличаться; матрица профилей остаётся диагностическим
инструментом, а fail-closed — страховкой по умолчанию. Требование M1 DoD
(раздельные тестовые сигналы для `Mono In 1`/`Mono In 2`/`Stereo In 1-2`)
выполнено на целевом оборудовании.

### Финальный HIL-ретест дефолтной сборки (`e45c070`)

Приложение с дефолтным профилем `P6 · VoiceRecognition` без ручного выбора:
`L/R independence = 1,0`, раздельная запись входов подтверждена пользователем
на целевом комплекте (Xiaomi Pad 7 + Scarlett Solo 3rd Gen). Дефект закрыт.
