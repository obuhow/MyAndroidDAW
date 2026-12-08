# AUD-10 — расчёт коэффициентов в реальном времени

Итоговое сравнение с базой AUD-10b приведено в разделе [AUD-10-FINAL](#aud-10-final) в конце отчёта. Ниже до этого раздела сохранён исходный аудит.

Аудируемый код: `800f0f36f2b6bd46eb346ce94fa5235501e6c020`, ветка `feat/m4-spec014-t8-intensity`.

**Вывод.** Общее требование `docs/ARCHITECTURE.md:69` и аналогичное правило для эффектов на строке 229 слишком строги: `docs/specs/012-unmasking-smart-reverb.md` прямо задаёт динамический peaking для SidechainDynamic каждые 16 кадров или при `|Δ| ≥ 0,05 dB`. Сигнал и состояние детектора доступны на audio thread. При этом подтверждена лишняя работа: SmartReverb повторяет расчёт фиксированных для текущего пресета коэффициентов, а DynamicBiquadEQ пересчитывает peaking даже при неизменном рассчитанном gain. Это дефекты стоимости; пропуск дедлайна на целевом устройстве не установлен.

## Маршрут и классификация

`app/src/main/cpp/AudioEngine.cpp:1314` → выходной `onAudioReady` при активном транспорте → чтение атомарных параметров EQ/лимитера и один `StyleSnapshot::load()` на callback → stereo clip sum → `reverbParamsFromSnapshot()` → `SignalPath::process()` на чанк. `SignalPath` обрабатывает DynamicBiquadEQ и ChannelEq на дорожке, unmasking на общей Keys-шине, reverb на общей send-шине и limiter на мастере. Other не получает style EQ/unmasking. Размер чанка не более 4096 кадров, 16 дорожек, до 16 clip slots на дорожку, до 8 полос DynamicBiquadEQ и до 6 полос unmasking. `N` — кадры чанка, `F` — кадры callback, `K = ceil(F/4096)`, `T` — дорожки с ChannelEq, `V` — Vocal-состояния с полосами (включая состояния, которые продвигаются в паузах), `B ≤ 8`, `U ≤ 6`. Для реального stereo `C = 2`; mono в `SignalPath` допускает `C = 1`. Границы таблицы — на чанк, кроме явно указанных; для callback суммируются по чанкам.

| Класс | Место, коэффициенты и причина | Поток, частота и верхняя граница | Минимальное решение |
|---|---|---|---|
| A | `SignalPath::prepare`, `SmartReverb::prepare`, `StereoReverb::prepare`: шаг gate, wet ramp, начальные wet HPF/LPF и duck attack/release, размеры delay lines и предзаданные allpass feedback; начальное состояние и настройка частоты | Control перед `requestStart`, 0 на RT; delay buffers выделяются заранее | Оставить в prepare; проверить согласование wet ramp ниже |
| A | `SignalPath::process`: `1−exp(−N/(Fs·10 ms))` для intensity, и `exp(−2N/(Fs·10 ms))` для отключённого Smart return при включённом Smart-пресете | RT: до 2 на чанк (основной после первого блока); первый `exp` исполняется и при установившемся target; только `N` и `Fs` | Пропуск при равенстве текущего/целевого значения; если нужно — cache по `N/Fs` или precompute с учётом переменных чанков |
| B | `ChannelEq::setParams → updateCoefficients`: HPF, low shelf, mid peak, high shelf (`b0,b1,b2,a1,a2`); принятие изменившихся clamped параметров или dirty после `prepare` | RT: до `4T` вызовов configure (в т.ч. Bypass); стабильные параметры уже отсекаются в `SignalPath` и в `ChannelEq` | Оставить границу блока и dirty-check; локальное обновление только изменившейся секции при наличии замера, без переноса состояния фильтра |
| A/B | `DynamicBiquadEQ::configureBand`: `exp` attack/release, bandpass детектора и начальный peaking на канал; изменение preset/activation, добавление/удаление полосы, rate при prepare | Control при prepare и RT через `updateBands`: максимум `VB(2+2·2)`, поскольку объект в SignalPath подготовлен на два канала даже для mono, считая по 2 envelope-скаляра и 2 biquad на канал (для верхней границы `B=8`, включая заменяемые слоты). Стабильные bands и изменение только depth/scale не конфигурируют фильтры | Сохранить state-preserving fast path; при оптимизации кэшировать частотно-зависимую часть peaking при настройке полосы, вне sample loop |
| C | `DynamicBiquadEQ::processSample`: gain из bandpass/envelope, затем полный peaking (sin/cos/pow и нормализация) | RT каждый frame × канал × active band × Vocal: до `N·C·V·B`; вызов безусловный, в том числе при gain=0, насыщении depth, нулевой intensity и `advance` на тишине. Глобально до `256N` stereo | Не пересчитывать для того же gain при валидном кэше для `Fs/f/Q`; учитывать reconfigure/reset и продолжать обновлять detector и delay state. Динамический gain оставить в RT |
| B | `SidechainUnmasker::updateStaticBands`: peaking Static Carve с `gainDb × intensity`; также изменение формы полосы/появление | RT, до `U` на Keys-шину, не на дорожку; при неизменной форме и effective gain 0 вызовов (включая насыщение clamp); при движении intensity возможны все `U` | Оставить проверку конфигурации; при необходимости кэшировать часть `Fs/f/Q` |
| A/B | `SidechainUnmasker::configureSidechainBand`: initial peaking + attack/release | RT при изменении формы/порогов/режима полосы или первом появлении, до `3U`; при неизменном config и при изменении только reduction controls — 0. Mode change сбрасывает runtime, сам `setMode` коэффициенты не рассчитывает | Оставить fast path; отделять invariant части только при измеримой пользе |
| C | `SidechainUnmasker::processDynamic`: linked stereo detector (max abs L/R), reduction и один peaking на полосу для обоих каналов | RT: период 16 frames с фазой через границу блока, либо `|Δ| ≥ 0,05 dB`/переход zero scale; при стабильном reduction до `U·ceil(N/16)`, общий максимум `UN`, независимо от количества Keys | Сохранить реакцию на сигнал и фазу; можно пропускать только тождественный пересчёт, сохраняя семантику latest gain и reset |
| B | `StyleSnapshot.h::reverbParamsFromSnapshot`: wet return dB→linear и отображение decay/damping/width | RT один раз на чанк при `smartReverbEnabled` даже при bypass; `pow` повторяется на неизменных данных | Кэшировать производные при изменении используемых полей; SPSC не менять |
| A/B | `SmartReverb::setParams`, `processWetStereoInPlace`, `StereoReverb::setParams`: 2 wet biquad + 2 duck envelope coeff, перевод pre-delay из ms в samples, comb feedback, damping и wet crossblend | RT в Smart mode: 4 набора/scalar, 1 delay conversion, 2 расчёта группы StereoReverb (в `setParams` и в wet processing); в ordinary mode 1 группа StereoReverb; стоимость не растёт с числом sends. Стабильность параметров ничего не отсекает | Dirty-check эффективных параметров с инвалидированием при prepare/rate; pre-delay вычислять при изменении ms/Fs, убрать второй `setParams` после проверки эквивалентности поведения прямого API |
| C | `SmartReverb::processWetStereoInPlace`: duck envelope и общий stereo gain `pow(10, reductionDb/20)` | RT до `N` gain conversions; даже при нулевом reduction, если ducking активен | Оставить огибающую и gain в RT; unity fast path при необходимости |
| B | `MasterLimiter::setParams`: linear ceiling + release coefficient; `AudioEngine::masterLimiter_` и `SignalPath::limiter_` | RT: до 2 scalars на callback для первого плюс 2 на чанк для второго (при неизменных latched params максимум одна пара за callback в `SignalPath`); уже guarded. Только второй обрабатывает звук | Оставить dirty-check; отдельно убрать лишний setter/экземпляр из AudioEngine после проверки использования |
| C | `MasterLimiter::processStereoInPlace`: stereo gain из peak, fast attack/экспоненциальный release | RT до `N` шагов, без ресинтеза release coefficient | Оставить |
| B | Смежная математика: linear pan/gain/send дорожки (`AudioEngine::panGains`, `SignalPath::computePanGains`) | RT до двух вычислений набора sin/cos и скалярных gain на дорожку/чанк (clip meter, mix), беспрепятственно повторяются при стабильных controls. Метроном отдельно генерирует oscillator/envelope только во время click | Оставить дешёвую арифметику; не считать её обновлением фильтра |

## RT и уже соблюдаемые требования

- На просмотренном пути coefficient processing нет `new`/`malloc`, роста контейнеров, мьютексов, I/O, JNI, `getTimestamp` или ожидания. Scratch и delay lines выделены в `prepare`; reset заполняет существующие массивы/буферы, его стоимость ограничена подготовленными размерами. `getTimestamp` и `clock_gettime` находятся в `AudioEngine::estimatedLatencyMs`, под control mutex, вне `onAudioReady`; `notify_all` находится в отдельном `onErrorAfterClose`. Метрики/снимки в callback используют атомики и очереди с заранее выделенной памятью.
- В просмотренных DSP-функциях отсутствуют локальные `static` с динамическим конструктором и `thread_local`; коэффициенты используют арифметику, `sin/cos/pow/exp/sqrt/log10` и ограниченные циклы. Это проверка исходников: холодные page faults, детали Android linker/libm и системный джиттер host-прогревом не проверяются.
- `StyleSnapshot` — POD payload и SPSC triple buffer с `static_assert` для lock-free индекса; снимок читается один раз вокруг цикла чанков. В RT нет парсинга пресетов. Изменение intensity не сбрасывает Dynamic EQ/Sidechain envelope. ChannelEq и limiter отсекают стабильные clamped параметры.
- Подготовка основных модулей использует фактическую частоту Oboe до старта, запасной вариант — 48 кГц. Biquad ограничивает частоту до `0,45·Fs`; detector/duck/limiter рассчитывают time constants от `Fs`, dynamic cadence привязана к кадрам, intensity `exp` — к длине фактического чанка. Pre-delay в frames учитывает `Fs`. `ChannelEq::prepare` помечает dirty при смене `Fs`; для `SidechainUnmasker` смена `Fs` отдельно при сохранённой прежней конфигурации не инвалидирует статические/динамические конфигурации (`prepare` вызывает `reset`, который сбрасывает историю, а не конфигурирует заново). Поэтому при повторном prepare того же `SignalPath` со стабильным Keys-пресетом Static Carve, либо для attack/release SidechainDynamic, возможны старые коэффициенты; peaking SidechainDynamic обновляется в первом кадре благодаря reset фазы. Рекомендация: инвалидировать rate-dependent bands при смене частоты.
- Wet ramp в `SignalPath` требует отдельного решения: коэффициент подготовлен на `Fs` как 10 ms, но применён дважды за стереокадр (потенциально разные множители L/R, эффективная постоянная времени 5 ms). Формула при отключённом return использует `2N` и повторяет данный темп. Это подтверждённое несоответствие комментарию, зафиксированное без реализации T10.1.
- WAV hook AUD-09: и `thread_local beforeNextPcmRead`, и его вызов в `WavFile.cpp` защищены `CORE_DSP_TEST_WAV_READ_HOOK`. `core-dsp/CMakeLists.txt` выставляет define только при `CORE_DSP_BUILD_TESTS`; Android `app/build.gradle.kts` передаёт `OFF`, а `app/src/main/cpp/CMakeLists.txt` принудительно устанавливает `OFF` перед подключением `core-dsp` для всех вариантов APK, включая Release. В production native library этот код не компилируется.

## Рекомендация

Уточнить `ARCHITECTURE.md:69,229`: готовить rate/config invariant части на control/prepare, разрешить ограниченный пересчёт по изменениям на границе блока, явно описать signal-dependent обработку из Spec 012 и её пределы. Первым отдельным изменением убрать повторы SmartReverb и пересинтез эквивалентного Dynamic EQ; отдельно исправить invalidation unmasker при смене rate. Сохранить фильтровое состояние и SPSC; не выносить динамический gain на control thread. Host timings характеризуют стоимость этого среза; для вывода о xruns нужен целевой Android прогон на Xiaomi Pad 7 + Scarlett Solo.

## Измерения host Release

AMD Ryzen 7 7840H, Linux x86_64, поток закреплён на логическом CPU 2 (`taskset -c 2`), GCC 11.4.0, `-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror`, без `-march=native` и fast-math. Stereo, 48 кГц. На каждую строку три независимых инициализации с 150 блоками прогрева и 300 измеряемыми блоками, итого 900 наблюдений. Использован детерминированный PCM (две синусоиды с модуляцией и разными фазами) в подготовленных буферах; активны четыре секции ChannelEq на каждой дорожке и master limiter. При автоматизации EQ меняется mid frequency (1/1,5 кГц), при автоматизации intensity цель чередуется 0,25/1,75. Это измерение `reverbParamsFromSnapshot` + `SignalPath::process`: без Oboe, поиска/суммирования клипов в Android, чтения RT-атомиков двигателя, метронома, публикации телеметрии и конкурирующего capture callback. Бюджет `N/48000`: 2,667 / 5,333 / 21,333 мс. Проценты в таблице — от бюджета при медиане и p99; max включает host scheduling и не является оценкой WCET.

Сценарии: **Stable** — один Vocal без style bands; **EQ** — Stable с изменением ChannelEq каждый блок; **Intensity** — Vocal + Keys, 6 полос Static Carve и меняющаяся intensity; **8 bands** — Vocal с 8 полосами Dynamic EQ; **3V+K+O** — 3 Vocal × 8 полос, Keys с 6 полосами SidechainDynamic, Other; **Smart** — один Vocal с ненулевым send, wet filters и ducking; **All/dyn**, **All/static** — 3V+K+O, EQ/intensity automation и Smart, два взаимоисключающих варианта обработки Keys. **All/stable** — вариант All/dyn без автоматизации; отдельный счётный прогон проверяет дополнительно по одному изменению preset/limiter в начале измеряемой части.

Тайминги собраны на бинарнике из исходных DSP-файлов без счётчиков (`build/aud-10/timing.txt`). Счётчики вставлены в копии исходников в `build/aud-10/instrumented/`; время в этом бинарнике не измеряется (`count.txt`). Запуск обоих: `python3 build/aud-10/run.py` из корня рабочей копии с локальными `bench.cpp` и `run.py`. Ниже число обновлений на блок, а не число отдельных записей `b0…a2`: один `configure` считается за 1 (даже Bypass), отдельно считаются envelope scalars, pre-delay, выходные gain conversions и группа derived coefficients StereoReverb за один вызов setter. Не включены pan, прогон состояния limiter по samples и собственно фильтрация. `Sp` — экспонента intensity; `CE` — ChannelEq; `DE` — signal-dependent peaking; `SC`/`SD` — Static Carve/SidechainDynamic peaking; `RV` — `4` (wet filters + duck attack/release) + `1` (pre-delay) + `2` (StereoReverb setter) + `1` (wet dB→linear); `DG` — duck gain; `Init` — условные конфигурационные коэффициенты Dynamic EQ, sidechain и лимитера. Нулевые значения опущены.

| Frames | Сценарий | Updates / блок | Медиана, мкс | p95, мкс | p99, мкс | Max, мкс | Бюджет med / p99 |
|---:|---|---|---:|---:|---:|---:|---:|
| 128 | Stable | Sp 1 | 2.704 | 2.835 | 2.865 | 6.381 | 0.10% / 0.11% |
| 128 | EQ | CE 4, Sp 1 | 2.945 | 2.985 | 3.025 | 5.590 | 0.11% / 0.11% |
| 128 | Intensity | SC 6, Sp 1 | 8.405 | 8.925 | 10.389 | 33.098 | 0.32% / 0.39% |
| 128 | 8 bands | DE 2048, Sp 1 | 89.136 | 93.363 | 95.968 | 128.044 | 3.34% / 3.60% |
| 128 | 3V+K+O | DE 6144, SD 48, Sp 1 | 281.512 | 298.752 | 301.457 | 314.600 | 10.56% / 11.30% |
| 128 | Smart | DG 128, Sp 1, RV 8 | 11.851 | 13.965 | 14.937 | 18.191 | 0.44% / 0.56% |
| 128 | All/dyn | CE 20, DE 6144, SD 48, DG 128, Sp 1, RV 8 | 293.523 | 312.356 | 317.275 | 335.846 | 11.01% / 11.90% |
| 128 | All/static | CE 20, DE 6144, SC 6, DG 128, Sp 1, RV 8 | 283.205 | 300.896 | 307.167 | 370.728 | 10.62% / 11.52% |
| 128 | All/stable | DE 6144, SD 48–95, DG 128, Sp 1, RV 8, Init 0–11 | 292.782 | 311.334 | 316.283 | 337.189 | 10.98% / 11.86% |
| 256 | Stable | Sp 1 | 5.249 | 5.549 | 5.911 | 31.375 | 0.10% / 0.11% |
| 256 | EQ | CE 4, Sp 1 | 5.670 | 5.741 | 7.534 | 16.960 | 0.11% / 0.14% |
| 256 | Intensity | SC 6, Sp 1 | 16.448 | 17.480 | 19.955 | 23.161 | 0.31% / 0.37% |
| 256 | 8 bands | DE 4096, Sp 1 | 174.695 | 186.756 | 189.582 | 207.803 | 3.28% / 3.55% |
| 256 | 3V+K+O | DE 12288, SD 96, Sp 1 | 562.493 | 595.310 | 598.446 | 643.484 | 10.55% / 11.22% |
| 256 | Smart | DG 256, Sp 1, RV 8 | 27.188 | 29.371 | 31.074 | 41.283 | 0.51% / 0.58% |
| 256 | All/dyn | CE 20, DE 12288, SD 96, DG 256, Sp 1, RV 8 | 591.684 | 649.736 | 864.551 | 941.285 | 11.09% / 16.21% |
| 256 | All/static | CE 20, DE 12288, SC 6, DG 256, Sp 1, RV 8 | 571.639 | 606.119 | 689.335 | 870.811 | 10.72% / 12.93% |
| 256 | All/stable | DE 12288, SD 96–155, DG 256, Sp 1, RV 8, Init 0–11 | 588.719 | 622.067 | 625.823 | 639.537 | 11.04% / 11.73% |
| 1024 | Stable | Sp 1 | 20.756 | 22.099 | 23.942 | 25.715 | 0.10% / 0.11% |
| 1024 | EQ | CE 4, Sp 1 | 21.167 | 23.831 | 27.357 | 72.046 | 0.10% / 0.13% |
| 1024 | Intensity | SC 6, Sp 1 | 64.653 | 68.901 | 71.586 | 76.684 | 0.30% / 0.34% |
| 1024 | 8 bands | DE 16384, Sp 1 | 704.371 | 742.127 | 747.927 | 796.302 | 3.30% / 3.51% |
| 1024 | 3V+K+O | DE 49152, SD 384, Sp 1 | 2295.693 | 2398.102 | 2565.695 | 3405.413 | 10.76% / 12.03% |
| 1024 | Smart | DG 1024, Sp 1, RV 8 | 110.243 | 121.572 | 128.285 | 135.537 | 0.52% / 0.60% |
| 1024 | All/dyn | CE 20, DE 49152, SD 384–390, DG 1024, Sp 1, RV 8 | 2402.179 | 2507.013 | 2651.877 | 3474.214 | 11.26% / 12.43% |
| 1024 | All/static | CE 20, DE 49152, SC 6, DG 1024, Sp 1, RV 8 | 2319.756 | 2426.763 | 2474.267 | 2573.119 | 10.87% / 11.60% |
| 1024 | All/stable | DE 49152, SD 384–431, DG 1024, Sp 1, RV 8, Init 0–11 | 2396.952 | 2506.123 | 2829.640 | 3426.011 | 11.24% / 13.26% |

В All/stable диапазон SidechainDynamic включает отклик на контрольную смену Q одной полосы; `Init` в этом блоке: 2 envelope + 4 biquad для одной Vocal-полосы, 3 для одной Keys-полосы и 2 для limiter. В исходном Stable/Smart стабильные параметры не обновляют limiter. Для сценариев без специального изменения preset совпала контрольная сумма выходных отсчётов инструментированного и чистого бинарников.

Главный вклад при масштабировании — Dynamic EQ: 8 полос одного stereo Vocal дают 2 048/4 096/16 384 peaking configure; три таких трека — 6 144/12 288/49 152. На постоянном Keys-пресете тестовый сигнал дал 48/96/384 обновлений SidechainDynamic за блок; 16 кадров — базовая периодичность, а не верхняя граница. В All/dyn медиана 11,01–11,26% бюджета, наибольший p99 по размерам — 16,21%; худший наблюдённый блок этого сценария использовал 17,65% бюджета. Повторный расчёт SmartReverb подтверждается счётчиками; разность времени между Stable и Smart включает обработку реверберации, поэтому её нельзя приписать одним коэффициентам.

Проверка baseline: CTest Linux Release с `-Werror`, 281/281.

Проверка APK: `./gradlew :app:assembleRelease --console=plain -q` прошёл. Для `arm64-v8a` и `x86_64` в native `RelWithDebInfo` compile command для `WavFile.cpp` отсутствует define hook. `llvm-nm -C` для `WavFile.cpp.o` и `llvm-nm -D -C` для каждого `libdaw_engine.so`, извлечённого из `app-release-unsigned.apk`, подтвердили наличие `WavReader` и отсутствие `beforeNextPcmRead`. SHA-256 локального APK: `a2b7d2fb0ed25d234f73ba98af1a00cf233a4c77b84b500ffb8af75a1a348ee1`.

## AUD-10-FINAL

База: `301734be920bee7d86a2aec4cd6024efbc7a9813` (AUD-10b, стереорампа wet 10 мс). Код: AUD-10c `8401701ea737dda1911aec763b4743771ab0775d`, AUD-10d `3d6edfa775defdd1e561860ba97a666219c27b19`. AUD-10e — коммит с этим разделом, `docs/ARCHITECTURE.md` и RT-разделом Spec 014.

- **Dynamic EQ:** gain сравнивается точно для каждой полосы и канала. `configureBand` заново рассчитывает фильтр для текущих `Fs/f/Q` и привязывает к нему кэш (0 dB); это охватывает `prepare`, замену конфигурации и активацию. Изменение только глубины или масштаба проверяется через заново вычисленный gain. Огибающая, история фильтра и фактическая телеметрия обновляются с прежней периодичностью; нулевая intensity оставляет dry PCM прозрачным.
- **SmartReverb / StereoReverb:** wet HPF/LPF, duck attack/release, pre-delay, feedback, damping и стереосмешивание обновляются по отдельности. `prepare` заново применяет коэффициенты и пересчитывает pre-delay в кадрах для новой частоты. Обычный `setParams`, включая изменение return gain, сохраняет буферы задержки. Повторный `StereoReverb::setParams` из wet processing исключён; прямой API работает также после `setParams` до `prepare` и после повторного `prepare` без нового setter.
- **RT-аудит:** проверки и синтез коэффициентов работают на заранее подготовленных полях объектов. В изменённом RT-пути нет heap allocation, мьютексов, I/O, JNI, `getTimestamp`, системных вызовов и ожиданий. Подготовка памяти и неизменных коэффициентов выполняется вне callback; при изменении настроек на границе блока допустим ограниченный пересчёт. Signal-dependent обновления остаются в audio thread с прежними правилами Dynamic EQ и SidechainDynamic. Стереорампа wet 10 мс сохранена.

### Побитовое сравнение

`cmp` подтвердил совпадение всех 45 763 840 Float32-отсчётов (`maxAbsError PCM = 0`) и всех 33 827 330 байт сериализованной телеметрии: фактические поканальные gain/detector Dynamic EQ, ReductionFrame шины Keys, ослабление лимитера и ducking прямого API. Отдельный прогон без счётчиков дал те же байты, что и диагностический. Сравнение включает прогрев, перенастройку частоты/Q, деактивацию и повторную активацию полосы, смену intensity и `prepare(44100)` после 48 кГц.

Прямой API SmartReverb: число операций за блок с одним изменившимся полем. `Stereo` считает три группы: feedback, damping, пару коэффициентов стереосмешивания. Для строки `prepare` считаются подготовка и первый следующий wet-блок, без повторного setter.

| Изменение | Wet EQ + duck, до → после | Pre-delay, до → после | Stereo, до → после |
|---|---:|---:|---:|
| Нет | 4 → 0 | 1 → 0 | 6 → 0 |
| HPF, LPF, attack или release (каждое отдельно) | 4 → 1 | 1 → 0 | 6 → 0 |
| Pre-delay | 4 → 0 | 1 → 1 | 6 → 0 |
| Room size, damping, width или return gain (каждое отдельно) | 4 → 0 | 1 → 0 | 6 → 1 |
| `prepare`, 48 → 44,1 кГц | 4 → 4 | 1 → 1 | 6 → 3 |

### Benchmark до / после

Та же методика, что у исходного аудита: Ryzen 7 7840H, CPU 2, GCC 11.4.0, `-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror`, stereo 48 кГц, три запуска по 150 блоков прогрева и 300 измеряемых блоков. В обоих бинарниках All/stable включает один контрольный шаг настроек. Счётчики и тайминг собраны разными бинарниками. Локальные исходники стенда, исходные значения и трассы: `build/aud-10/final/`, скрипт `bench_final.py`. Тайминг включает весь проход `reverbParamsFromSnapshot` + `SignalPath::process`.

DE — вызовы peaking по сигналу; RV — только оптимизированные группы SmartReverb/StereoReverb (4 wet EQ/duck + 1 pre-delay + 6 групп Stereo на базе). Бюджет `N/48000` показан для медианы/p99. PCM delta — максимум абсолютной разности.

| Кадры | Сценарий | DE / блок | RV / блок | median/p95/p99, мкс | Бюджет median/p99 | PCM delta |
|---:|---|---:|---:|---:|---:|---:|
| 128 | 8 bands | 2048 → 0 | — | 133.81/138.74/146.26 → 39.79/41.53/44.04 | 5.02%/5.48% → 1.49%/1.65% | 0 |
| 128 | Smart | — | 11 → 0 | 11.59/14.01/16.47 → 11.48/13.86/14.46 | 0.43%/0.62% → 0.43%/0.54% | 0 |
| 128 | All/dyn | 6144 → 0 | 11 → 0 | 301.73/313.47/319.55 → 150.81/157.29/163.43 | 11.32%/11.98% → 5.66%/6.13% | 0 |
| 128 | All/static | 6144 → 0 | 11 → 0 | 291.95/304.10/312.08 → 140.24/145.61/148.36 | 10.95%/11.70% → 5.26%/5.56% | 0 |
| 128 | All/stable | 6144 → 0–256 | 11 → 0–1 | 302.19/314.53/320.26 → 158.59/167.24/179.18 | 11.33%/12.01% → 5.95%/6.72% | 0 |
| 128 | 8 bands, 0 dB | 2048 → 0 | — | 74.03/78.53/84.26 → 35.96/36.62/39.92 | 2.78%/3.16% → 1.35%/1.50% | 0 |
| 128 | 8 bands, лимит | 2048 → 0 | — | 90.08/94.91/99.16 → 39.82/41.85/44.05 | 3.38%/3.72% → 1.49%/1.65% | 0 |
| 128 | 8 bands, переменный gain | 2048 → 2042–2048 | — | 89.95/95.39/102.57 → 95.31/139.07/141.31 | 3.37%/3.85% → 3.57%/5.30% | 0 |
| 256 | 8 bands | 4096 → 0 | — | 180.56/188.33/194.41 → 79.61/83.32/85.43 | 3.39%/3.65% → 1.49%/1.60% | 0 |
| 256 | Smart | — | 11 → 0 | 27.23/29.59/31.62 → 27.41/29.40/31.93 | 0.51%/0.59% → 0.51%/0.60% | 0 |
| 256 | All/dyn | 12288 → 0–957 | 11 → 0 | 608.68/634.13/706.37 → 308.43/338.04/344.98 | 11.41%/13.24% → 5.78%/6.47% | 0 |
| 256 | All/static | 12288 → 0–957 | 11 → 0 | 583.95/603.67/610.63 → 286.41/315.77/320.69 | 10.95%/11.45% → 5.37%/6.01% | 0 |
| 256 | All/stable | 12288 → 0–512 | 11 → 0–1 | 608.41/659.43/787.35 → 318.19/329.93/333.30 | 11.41%/14.76% → 5.97%/6.25% | 0 |
| 256 | 8 bands, 0 dB | 4096 → 0 | — | 148.20/159.60/186.49 → 71.49/74.48/76.61 | 2.78%/3.50% → 1.34%/1.44% | 0 |
| 256 | 8 bands, лимит | 4096 → 0 | — | 180.74/189.96/201.80 → 80.12/83.37/85.33 | 3.39%/3.78% → 1.50%/1.60% | 0 |
| 256 | 8 bands, переменный gain | 4096 → 4088–4096 | — | 181.15/188.72/195.22 → 189.92/197.17/202.31 | 3.40%/3.66% → 3.56%/3.79% | 0 |
| 1024 | 8 bands | 16384 → 0 | — | 734.58/797.71/874.94 → 321.42/332.71/345.10 | 3.44%/4.10% → 1.51%/1.62% | 0 |
| 1024 | Smart | — | 11 → 0 | 111.08/120.99/125.57 → 112.12/125.73/134.98 | 0.52%/0.59% → 0.53%/0.63% | 0 |
| 1024 | All/dyn | 49152 → 48–49150 | 11 → 0 | 2433.99/2487.95/2574.35 → 1823.53/2599.51/2689.42 | 11.41%/12.07% → 8.55%/12.61% | 0 |
| 1024 | All/static | 49152 → 48–49150 | 11 → 0 | 2351.62/2429.34/2763.91 → 1215.47/2510.39/2545.41 | 11.02%/12.96% → 5.70%/11.93% | 0 |
| 1024 | All/stable | 49152 → 1025–2048 | 11 → 0–1 | 2440.49/2508.37/2557.28 → 1276.36/1331.80/1548.72 | 11.44%/11.99% → 5.98%/7.26% | 0 |
| 1024 | 8 bands, 0 dB | 16384 → 0 | — | 595.55/618.61/829.12 → 286.95/295.47/299.30 | 2.79%/3.89% → 1.35%/1.40% | 0 |
| 1024 | 8 bands, лимит | 16384 → 0 | — | 727.30/750.77/779.74 → 321.51/331.30/336.46 | 3.41%/3.66% → 1.51%/1.58% | 0 |
| 1024 | 8 bands, переменный gain | 16384 → 16362–16384 | — | 726.33/746.76/756.76 → 761.67/782.28/789.75 | 3.40%/3.55% → 3.57%/3.70% | 0 |

Прочие счётчики совпали: 1 экспонента intensity на блок; Smart и все All дополнительно выполняют `N` duck gain conversions и 1 wet dB→linear; All/dyn и All/static выполняют по 20 обновлений ChannelEq, All/static — 6 Static Carve. SidechainDynamic в All/dyn: `48 / 96 / 384–390`, в All/stable: `48–95 / 96–155 / 384–431`; у контрольного изменения All/stable до 11 конфигурационных операций.

При фактическом 0 dB и насыщении `depthDb = −0,25 dB` в прогретых блоках не было ни одного обновления DE. При почти непрерывном изменении gain число обновлений близко к базе, медиана выросла примерно на 5–6%. В Smart изолированно уменьшение счётчиков не дало устойчивого выигрыша во времени. В All/dyn на 1024 кадрах улучшилась медиана, а p99 вырос с 12,07% до 12,61% бюджета.

### Проверки

| Проверка | Результат |
|---|---|
| Release, `-Wall -Wextra -Wpedantic -Werror` | 288/288 |
| ASan + UBSan, флаги `ci.yml` | 288/288 |
| TSan, флаги `ci.yml`, configure/build/ctest через `setarch "$(uname -m)" -R` | 288/288 |
| Полные списки `ctest -N` | Все 286 имён базы сохранены во всех трёх сборках; добавлены `DynamicBiquadEQTest.DynamicEqSkipsIdenticalCoefficientUpdates` и `SmartReverbTest.SmartReverbSkipsUnchangedParameterUpdates` |
| Android SDK из `local.properties`, `assembleDebug`, `testDebugUnitTest` | Успешно; Kotlin 109/109 |
| `clang-format --dry-run --Werror` (C++ core и Android), `git diff --check` | Успешно |
| Live / Float32 Export | 23 целевых теста, включая parity и wet ramp. Все опубликованные ошибки непосредственных сравнений Live ↔ Float32 Export равны 0; наибольшая опубликованная ошибка среди сопутствующих сравнений с эталонным DSP — `5.21541e-08`, ниже `2e-6` |

**Открытая проверка:** HIL на Xiaomi Pad 7 + Scarlett Solo 3rd Gen: RT-бюджет и 30 минут при 48 кГц / 256 кадров без xruns. Host-тайминги эту проверку не заменяют. Преобразование wet dB → linear в `reverbParamsFromSnapshot` остаётся одним вызовом на Smart-блок; в замерах оно учитывается отдельно от кэшированных коэффициентов реверберации.
