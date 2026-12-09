# Spec 016 — M5 MicroTuner & PDC

> Этап: M5. Зависимости: Spec 015 (M5 Deterministic Control & Analysis), M4 Go/No-Go ACCEPTED.
> Изолированный пакет `core-dsp`. Не изменяет T1 public contracts, M4 production code, SignalPath, AudioEngine, OfflineMixdown, JNI, Kotlin, Gradle, CI.

## 1. Цель

Реализовать изолированные C++20 основы MicroTuner (стабильный вокальный pitch-residual control + общий микро-сдвиг полифонического стереосигнала по интонации вокала) и PDC (fixed-capacity latency planner + prepared integer delay line) для M5. Сдвиг применяется к синтезатору; вокальный PCM не изменяется.

## 2. Область применения

### Входит
- `MicroTunerControl`: потребление T1 `ModulationFrame`, confidence gating, causal robust filtering, follow, output smoothing, invalid handling, reset.
- `VoiceMasterMicroTuner`: изолированный non-RT stereo renderer, управляющая траектория T1/T2, точные bypass/нейтральный рендер и выровненная длина.
- `DelayCompensation`: fixed-capacity planner и prepared stereo integer delay line.
- Независимые численные и временные тесты, проверка контракта renderer и сохранение RT-контрактов управления/PDC.

### Не входит
Vocal pitch correction, automatic key/chord detection, независимая подстройка отдельных нот аккорда, Just Intonation, production PDC/SignalPath integration, Live/Export integration, overdub latency modifications, Android UI, M6/M7.

## 3. MicroTunerControl

Namespace `dsp::m5`. Потребляет T1 `ModulationFrame` на его точный effective sample timestamp. Control rate `Fc = 48000/512 = 93.75 Hz`.

Валидный pitch требует: ValidPitch flag, voiced=true, конечная частота, confidence >= 0.7, поддерживаемый диапазон частот.

`p = 69 + 12*log2(f0/440)` (double). Residual `delta = 100*(p - floor(p+0.5))`.

Не сглаживать абсолютный MIDI pitch.

### 3.1 Note boundary handling

Residual циклический modulo 100 cents. Для каждого нового валидного residual выбирается представитель modulo 100, ближайший к предыдущему принятому unwrapped residual. Точные ничьи разрешаются детерминированно. При установлении новой ноты разрешается re-anchor к ближайшему семитоновому представлению. Переход ноты не вносит 100-cent импульс в отфильтрованную команду.

Фиксированная история 15 control frames. Требуется 3 последовательных валидных кадра до захвата управления. Отсутствующие кадры не интерпретируются как измеренный нулевой pitch. После reset фильтр инициализируется из первого приобретённого robust residual.

### 3.2 Robust filter

Causal median до 15 валидных residual в текущем непрерывном валидном сегменте. Fixed-size storage, без heap allocation при update. Затем Butterworth 2-й порядок low-pass: Fs=93.75, fc=0.5, Q=1/sqrt(2), bilinear/RBJ коэффициенты, double precision. Нечисловые значения отклоняются.

### 3.3 Invalid pitch

При невалидном pitch: hold последней принятой цели <=100 мс, затем возврат к нейтралу с tau=150 мс. После 1 с непрерывного невалидного pitch цель точно 0 и сброс истории. Timestamps sample-based. Синтетические нули не подаются в median. Reacquisition после длинного невалидного сегмента сбрасывает unwrapping. Revision mismatch/seek/reset немедленно отбрасывают состояние.

### 3.4 Follow and output

Follow in [0,1]. `targetCents = clamp(filteredResidual,-50,+50)*follow`. `r = exp2(targetCents/1200)`. Sample-rate smoothing tau=20 мс: `a=exp(-1/(Fs*tau))`, `c[n]=a*c[n-1]+(1-a)*targetCents`. Итог clamp ±50. Follow=0 — точная disabled конфигурация. Нет live latency switching.

## 4. Stereo pitch renderer (T2-R4)

### API и границы

`VoiceMasterMicroTuner::render()` принимает два входных и два непересекающихся выходных
PCM spans, неизменяемый `ModulationTimeline`, ожидаемую ревизию и начальный project sample.
Успешный результат занимает ровно запрошенный диапазон, сохраняя входной PCM. Состояние
спектрального ядра начинается заново на границе запроса; независимые рендеры соседних
фрагментов не эквивалентны рендеру единого диапазона. История **управления** при seek
воспроизводится от project sample 0. `reset()` очищает диагностические значения;
они публикуются только после успешного синхронного рендера.

Адаптер применяет T1 кадр до `tick()` на его точном effective timestamp. По окончании
timeline подаёт neutral event на границе и затем раз в 512 samples. При отсутствии timeline
или несовпадении ревизии результат нейтрален. Из прежнего `MicroTunerConfig` применяются
`sampleRate` (48 kHz для enabled), `confidenceThreshold` и `followAmount01`; остальные
поля не меняют этот алгоритм. Размер/конец запроса ограничен `INT32_MAX` samples.

`PitchShiftKernel` — заменяемая граница: PCM и команды cents на локальной оси samples.
Он не зависит от проекта, `ModulationTimeline`, follow, PDC или SignalPath.
Прежний `process()` удалён: renderer предназначен для worker/offline и может выделять
память. Scratch ограничен размером FFT, таблицей фильтра и кольцевыми буферами; длина
PCM не увеличивает scratch. Рендер не выполняет файловый I/O. Отмена проверяется между
STFT кадрами и блоками копирования/анализа control; частичный результат отбрасывается.

### Математика

- `r[u] = exp2(clamp(c[u],-50,+50)/1200)`; нечисловая команда означает `r=1`.
  `F[0]=0`, `F[u+1]=F[u]+r[u]`. Компенсированная сумма `r[u]-1` прибавляется
  к целому `u`; внутри интервала отображение линейное. Для padding используется
  первый/последний ratio, PCM за границами равен нулю.
- FFT 4096, analysis hop 512. Кадр с центром `u=m*512` имеет окно
  `[u-2048,u+2048)`; synthesis center равен `round(F[u])`. Используется фактическая
  разность целочисленных synthesis centers; округление не меняет накопленное `F`.
  Periodic Hann для analysis/synthesis, прямой FFT без масштабирования, inverse с
  `1/N`. WOLA делит на сумму квадратов Hann при фактических placement.
- Межкадровая фаза измеряется по `arg(XL*conj(prevXL)+XR*conj(prevXR))`, с вычитанием
  ожидаемого advance и wrap в `[-π,π]`. Собственная частота `ωinst` уточняется
  остатком. В correction coordinates `q=θ−φ` шаг равен
  `q←wrap(q+ωinst*(actualHs−Ha))`. Correction общая для L/R, identity-lock к
  ближайшему пику по `|XL|²+|XR|²`; его предыдущее значение переносится через
  область пика при перемещении. Порог мощности пика —
  `max(1e-24, 1e-10*maxBinPower)`. При модуле межкадрового cross-product
  ниже этого порога исходная correction равна нулю. DC/Nyquist сохраняют
  signed real значения; отрицательные бины сопряжены.
  Сдвига бинов, коррекции gain, limiter и dry mix нет.
- Для компактных событий (≥90% энергии окна в радиусе 16 samples от максимума)
  общая линейная поправка фазы ставит максимум в `F[peak]`. Это не гарантирует
  сохранение атаки, смешанной с сильным тональным сигналом.
- Resampler: 64-tap Blackman sinc, cutoff 21 kHz при Fs=48 kHz,
  1024 phase intervals, DC normalization и линейная интерполяция между строками.
  Чтение `floor(F[u])-31 ... floor(F[u])+32`; выход имеет ту же ось `u` и исходную
  длину. Верхние частоты ослаблены для подавления aliasing.

### Нейтральное состояние и задержка

Disabled и полностью нейтральный enabled запрос — побитовая копия без смещения.
Запросы, содержащие ненулевой сдвиг, используют одно состояние спектра, включая
переходы через ноль; подмена dry PCM или сброс фазы на переходах не производится.
Начальные/конечные окна дополняются нулями; выводятся только samples запрошенного
диапазона. `latencySamples() == 0` описывает выровненную ось renderer; одному
центрированному окну нужно 2047 будущих входных samples. Для расписания с WOLA и
правым sinc support необходима причинная задержка до 4188 samples (87.25 мс при
48 kHz; максимум на −50 cents). Цель 960 samples не достигнута для streaming;
режим интеграции требует отдельного решения архитектора.

## 5. Delay compensation foundation

Fixed-capacity planner up to 16 parallel paths. Each path bounded serial latencies. `pathLatency=sum`, `maxLatency=max`, `compensation=max-pathLatency`. Checked integer arithmetic. Reject negative, capacity overflow, arithmetic overflow, compensation exceeding prepared capacity. No silent truncation. At least 4096 samples compensation at 48k.

DelayLine: stereo, exact integer delay, zero-delay bit-transparent passthrough, arbitrary block partition, in-place/out-of-place, reset clears history, no runtime ownership changes. Config delay changes only stopped-transport preparation. No live delay mutation.

Production rules documented for T7.

## 6. Tests

Независимые спектральные и временные оценки. Матрица синусов и дополнительные
басовые тоны: ошибка ≤0.5 cents, отклонение RMS ≤1 dB, finite выход без клиппера.
Для разрешимых полифонических компонент: ≤0.5 cents и амплитудное отклонение ≤1 dB.
Контроль проверяется по sample-indexed событиям с разбиением управляющей траектории,
renderer — повторным рендером и отменой.

## 7. Verification

Release/ASan+UBSan/TSan sequential, clang-format, git diff --check, JUnit XML in build dirs.

## 8. Acceptance criteria

Spec соответствует реализации; M4 и T1-контракты сохранены; проходят строгие gates
pitch/RMS и компонент, точный bypass и enabled zero-shift alignment, PDC
arithmetic/alignment, детерминизм и non-RT contract. RT-требования T1 и PDC
сохраняются. Полная приёмка требует успешных Release/sanitizers, JUnit и CI;
результат рендера не разрешает включать его в production SignalPath.
