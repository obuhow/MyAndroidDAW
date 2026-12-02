# BUG-001: Нет изоляции каналов в режимах Mono In 1 и Mono In 2

- **Severity:** Major — нарушено требование M1 о раздельной записи входов
- **Priority:** High
- **Status:** Open
- **Found in:** `app-debug.apk`, ветка `ci/android-apk-build`, прогон [Test Run #001](../runs/test-run-m1-001.md), 2026-12-02
- **Коммит проверенной ветки:** [`530e468b7ef3e15a71de65f892b4ae6bf9e0f41f`](https://github.com/obuhow/MyAndroidDAW/commit/530e468b7ef3e15a71de65f892b4ae6bf9e0f41f)
- **Environment:** Xiaomi Pad 7 (HyperOS) + Focusrite Scarlett Solo 3rd Gen; точная версия Android и схема USB-подключения не указаны
- **Связанные документы:** [Test Strategy](../../TEST_STRATEGY.md) · [HIL checklist](../../HIL_CHECKLIST.md) · [Test Run #001](../runs/test-run-m1-001.md)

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

В диагностику добавлены `Format`, `HardwareFormat`, `FormatConversion`,
`PerformanceMode`, `Profile`. Критерий остаётся прежним: при сигнале только на
одном физическом входе `L/R independence ≈ 1,0` = настоящий стерео-канал,
`≈ 0` + WARNING = HAL по-прежнему дублирует. Проверка маски ослаблена только
для OpenSL ES (там нет API channel mask), фактические 2 канала проверяются всегда.

Если все четыре профиля дадут `0,00`, это подтверждённое ограничение audio policy
конкретного Xiaomi Pad 7 для данного USB-профиля; приложение обязано явно
блокировать запись с обещанием изоляции, а не подменять каналы
(см. `docs/HIL_CHECKLIST.md` §2 и `docs/ARCHITECTURE.md` §4).
