# Spec 016 — M5 MicroTuner & PDC

> Этап: M5. Зависимости: Spec 015 (M5 Deterministic Control & Analysis), M4 Go/No-Go ACCEPTED.
> Изолированный пакет `core-dsp`. Не изменяет T1 public contracts, M4 production code, SignalPath, AudioEngine, OfflineMixdown, JNI, Kotlin, Gradle, CI.

## 1. Цель

Реализовать изолированные C++20 основы MicroTuner (стабильный вокальный pitch-residual control + stereo fractional-delay pitch shifter) и PDC (fixed-capacity latency planner + prepared integer delay line) для M5.

## 2. Область применения

### Входит
- `MicroTunerControl`: потребление T1 `ModulationFrame`, confidence gating, causal robust filtering, follow, output smoothing, invalid handling, reset.
- `VoiceMasterMicroTuner`: stereo pitch shifter с shared delay trajectories, zero-shift fixed delay, exact bypass, latency reporting.
- `DelayCompensation`: fixed-capacity planner и prepared stereo integer delay line.
- Независимые численные, временные и RT-тесты.

### Не входит
Vocal pitch correction, automatic key/chord detection, Just Intonation, polyphonic tuning, production PDC integration, Live/Export integration, overdub latency modifications, Android UI, M6/M7. Just Intonation deferred.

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

## 4. Stereo pitch shifter

Prepared time-domain dual fractional-delay pitch shifter, small shifts ±50 cents, Fs=48000, max block 4096. Stereo channels share delay trajectories, read phases, crossfade weights, tuning command.

Delay: `q[n]=n-d[n]`, `q[n+1]-q[n]=r[n]`, `d[n+1]-d[n]=1-r[n]`. Two taps half cycle: `dA=dMin+W*phi`, `dB=dMin+W*frac(phi+0.5)`, `phi=frac(phi+(1-r)/W)`. Nominal center delay 960, sweep width 960 => dMin=480, dMax=1440, center=960.

Crossfade: `wA=sin(pi*phi)^2`, `wB=1-wA`. Four-point cubic Lagrange interpolation. Prevent read-before-write/OOB. Prepare all storage before processing. No alloc/locks/I/O/JNI/logging/syscalls/unbounded loops in processing.

Zero-shift enabled: single fixed integer delay equal to declared nominal latency (960), no dual stationary copies. Deterministic bounded transition between fixed-delay zero-shift and dual-tap with prepared crossfade >=20 мс. Measure artifacts.

Exact disabled: copy input unchanged, zero latency, no tail.

In-place and out-of-place supported.

Latency contract: distinguish declared nominal alignment latency, min/max read delay, measured impulse support, exact zero-shift delay. Nonzero shifts report variation; no sample-exact PDC claim for nonzero. If 20 ms design fails quality, stop with measurements.

Safety: finite normalized input + valid control => finite output; no clipping/limiter; nonfinite controls neutral fallback; preserve stereo relationships; reset clears all state without alloc.

## 5. Delay compensation foundation

Fixed-capacity planner up to 16 parallel paths. Each path bounded serial latencies. `pathLatency=sum`, `maxLatency=max`, `compensation=max-pathLatency`. Checked integer arithmetic. Reject negative, capacity overflow, arithmetic overflow, compensation exceeding prepared capacity. No silent truncation. At least 4096 samples compensation at 48k.

DelayLine: stereo, exact integer delay, zero-delay bit-transparent passthrough, arbitrary block partition, in-place/out-of-place, reset clears history, no runtime ownership changes. Config delay changes only stopped-transport preparation. No live delay mutation.

Production rules documented for T7.

## 6. Tests

As specified in task (numerical, temporal, RT, determinism). Independent references; no production algorithm-generated expecteds.

## 7. Verification

Release/ASan+UBSan/TSan sequential, clang-format, git diff --check, JUnit XML in build dirs.

## 8. Acceptance criteria

Spec exists and matches implementation; M4 unchanged; T1 contracts preserved; all control accuracy; vibrato suppression; pitch accuracy/RMS; exact disabled passthrough; exact enabled zero-shift latency; PDC arithmetic/alignment; no RT allocs; determinism/block partition; all tests; sanitizers clean; resource compliance; JUnit XMLs; CI.
