# Spec 017 — M5 TimbralMirror & VoiceProfile

Изолированный пакет `core-dsp`. Не изменяет production SignalPath, AudioEngine, JNI, Kotlin, Gradle, CI.

## 1. Scope and non-goals

Входит:
- `VoiceProfile` (калиброванный акустический референс).
- Калибровка профиля (non-RT).
- `RegisterEstimator` (Auto/Manual, confidence, hysteresis).
- `TimbralMirrorControl` (комплементарные цели, smoothing T95).
- `TimbralMirror` (4-band stereo EQ, prepared tables, bypass, reset).

Не входит:
- Интеграция в production SignalPath.
- Обработка/изменение vocal PCM.
- Persistence/UI (T8), snapshot publication (T7).

## 2. Data model

Namespace `dsp::m5`. Профили `Chest`/`Falsetto`. Фиксированная ёмкость, без строк/векторов/аллокаций в RT. Валидация атомарна.

## 3. Calibration

Non-RT builder. Вход: mono PCM, sample rate, identity, VoiceAnalyzer output, M5FeatureExtractor results. T1 семантика: 48000 Hz, окно 2048, hop 512, причинные кадры. Eligible frames: ValidPitch/Spectral/HNR, voiced, `pitchConfidence >= 0.7f` (порог в формате поля T1), конечные F0/centroid/flatness/HNR, F0/centroid>0, flatness in [0,1]. Требуется >=100 eligible frames spanning >=1 s. Иначе insufficient-data.

Признаки:
x0=log2(F0/220), x1=log2(centroid/1000), x2=log10(max(flatness,1e-8)), x3=HNR/10.
mu=median(x), sigma=max(1.4826*median(|x-mu|), floor), floor=[0.25,0.25,0.25,0.30].
Double precision. Median детерминированный (среднее двух средних для чётного N).

## 4. RegisterEstimator

Modes Auto/ManualChest/ManualFalsetto.

Auto:
z[p,i]=clamp((x[i]-mu[p,i])/sigma[p,i],-8,+8)
D[p]=sum(w[i]*z^2), w=[0.15,0.35,0.25,0.25]
bRaw=sigmoid((Dc-Df)/2) (stable)
fit=exp(-0.5*min(Dc,Df))
separation=|2*bRaw-1|
confidence=clamp(pitchConfidence*fit*separation,0,1)
Neutral if invalid features, missing profile, pitchConfidence<0.5, confidence<0.5, revision mismatch: balance=0.5, activity=0.

Manual: balance 0/1, activity=smoothstep(0.5,0.8,pitchConfidence) при valid voiced pitch и conf>=0.5.

Hysteresis label: Enter Falsetto balance>=0.65, Enter Chest balance<=0.35, 150 ms continuous evidence (project samples), retain inside deadband, clear pending on low-confidence/invalid, Unknown when inactive. Не добавляет задержку к continuous balance.

## 5. TimbralMirrorControl

Config: enabled, strength01 [0,1], lowShelfMaxDb, airMaxDb, lowerMidMaxCutDb, articulationMaxDb (>=0), smoothingMs [15,30], max abs gain 4 dB.

Weights:
falsettoWeight=smoothstep(0,1,b), chestWeight=1-falsettoWeight, s=strength*activity.
Targets:
lowShelfDb=+s*falsettoWeight*lowShelfMaxDb
airDb=+s*falsettoWeight*airMaxDb
lowerMidDb=-s*chestWeight*lowerMidMaxCutDb
articulationDb=+s*chestWeight*articulationMaxDb
Clamp [-4,+4]. Strength 0 или activity 0 → нулевые цели. Maxima применяются к
формуле признаков. Явные значения `BandGains` ограничиваются ±4 dB, затем
масштабируются на strength принимающего control/mirror. Именованные поля
соответствуют `BandId`; позиционные overloads сохраняют порядок
`lowShelf, air, lowerMid, articulation` только на границе API.

`TimbralFeatures` содержит уже подготовленные upstream `balance` и `activity`
(степень активности с учётом confidence). Конечные значения ограничиваются
[0,1]; `enabled=false`, нечисловые значения и нулевая activity подают нейтраль.
`TimbralMirrorControl` хранит requested targets даже в disabled; его
effective targets на это время нулевые.

Overload с внешним `TimbralMirrorControl` копирует effective **несглаженные**
цели один раз перед первым sample блока. `tick()` внешнего объекта не влияет на
рендер. Настройки источника формируют эти цели; локальный strength — отдельный
масштаб входа. Все audio overloads продвигают одну и ту же локальную траекторию
на sample; ни классификация, ни логарифмические преобразования признаков в них
не выполняются.

Smoothing T95:
a=exp(log(0.05)/(Fs*T95_s)), g[n]=a*g[n-1]+(1-a)*target[n]. Snap if |error|<1e-9.

## 6. EQ design

4 cascaded biquads at Fs=48000: `LowShelf` 100 Hz low shelf S=1; `LowerMid`
320 Hz peak Q=0.9; `Articulation` 2200 Hz peak Q=0.9; `Air` 7500 Hz high
shelf S=1. RBJ equations, normalize by a0.

R1: 0 dB uses the continuous RBJ representation `b0=1, b1=a1, b2=a2`.
Replacing that row with `(1,0,0,0,0)` disrupted the coefficient family on both
sides of zero and produced a measurable transient even with DF-I.

## 7. Coefficient preparation

Outside RT: gain range -4..+4 dB, step 0.05, 161 entries/band, double precision. Immutable during processing. Runtime: bounded lookup + linear interpolation of coefficients by smoothed gain. No `prepare`, trigonometry, `pow`, `exp`, `log` or RBJ design in process(). Schur stability: 1+a1+a2>0, 1-a1+a2>0, 1-a2>0.

`prepare` and `setConfig` are non-RT. The 48 kHz defaults above are used for
acceptance; coefficients and ramp durations are rebuilt for the supplied
validated sample rate. Named frequency fields take precedence over legacy
aliases when non-default. The preliminary coefficient update interval has been
removed: table lookup follows the smoothed gain per sample.

## 8. Filter state

Direct form I in double precision, independent L/R state, identical
coefficients/control. Each stage stores two input histories and two output
deviations `d=y−x`; the recurrence is
`d[n]=(b0−1)x[n]+(b1−a1)x[n−1]+(b2−a2)x[n−2]−a1*d[n−1]−a2*d[n−2]`.
This is DF-I with the input subtracted algebraically, so exact cancellation at
0 dB follows from the recurrence when the residual decays. Denormal flush
threshold is 1e-30. For zero deviation the stage returns the input directly,
including signed zero. Prior residual state decays through the neutral RBJ
poles. No history reset on gain, feature or bypass updates. No saturation/limiter.

## 9. Bypass and lifecycle

prepare/reset/process/latencySamples/diagnostics. Max block 4096. In-place stereo. Arbitrary partitions.

Bypass:
- Initially disabled config: bit-exact passthrough, zero latency.
- Runtime disable/enable: one reversible sample-indexed smoothstep phase.
  End to end takes 20 ms by default (960 samples at 48 kHz), with exact dry
  from the final disable sample. Updates during a ramp reverse from its current
  phase. Wet gains and histories track the latest request in shadow throughout
  bypass. A later enable needs no repeat of the request.
- Strength zero → exact dry immediately on a fresh instance, otherwise after
  the gain trajectory and filter residual have settled.
- `setRevision` withdraws cached targets and keeps a bypassed mirror dry until
  a valid new request. External controls/features must carry the current
  revision (initial isolated revision `0`). A mismatch withdraws the request;
  an ordinary neutral frame in the current revision follows gain smoothing.
  Explicit gains are an update for the current local revision.

`latencySamples()=0`. `reset()` clears cached requests, gains, histories, and
the ramp state without allocation, retaining the configured enable and revision.
A subsequent explicit update or a submitted valid snapshot is new input.
Reset is not a seamless live transition; call it at a safe transport boundary
or under an approved transition mechanism.

## 10. RT safety

After prepare: zero alloc/dealloc, no locks/waits/I/O/JNI/logging/syscalls/FFT/shared_ptr. Instrumented counters required. Max block 4096, continuous changes, transitions, bypass, neutralization, reset, repeated processing. Host timings 128/256/512.

## 11. Numerical verification

Cover profiles, estimator, control, static FR, coefficient tables, transitions, stability, stereo, determinism, bypass/reset as in task.

## 12. Future integration

Document only: affects Keys/Riff; vocal PCM unchanged; M4 EQ remains; no production routing decision in isolated package.

## 13. Allowed files

As specified.

## 14. Feature normalization

Features are computed as x0=log2(F0/220), x1=log2(centroid/1000), x2=log10(max(flatness,1e-8)), x3=HNR/10. Each calibrated profile stores mu and sigma (robust). At estimation, z=(x-mu)/sigma clamped to [-8,+8].

## 15. Confidence semantics

confidence = clamp(pitchConfidence * fit * separation, 0, 1), fit=exp(-0.5*min(Dc,Df)), separation=|2*bRaw-1|. Engineering score, not probability. Neutral when confidence<0.5.

## 16. Determinism

Processing is deterministic for identical inputs, control events and partitions. Bitwise equality when arithmetic order identical; otherwise maxAbsError<=2e-6.

## 17. Numerical acceptance criteria

Static FR deviation <=0.5 dB; coefficient interpolation error <=0.05 dB; all poles strictly inside unit circle; T95 15-30 ms; transition clicks <=-60 dBFS in documented fixtures; zero algorithmic latency; deterministic partitions.

### Independent audit transition fixture (M5-T3-R1)

- Mono input copied to both channels: `float(0.5*sin((2π*180/48000)*n))`,
  phase starts at `n=0` and advances continuously for 2,880,000 samples
  (60 seconds). Callback size 512, short final callback.
- At samples `0, 1024, 2048, ...` advance the unsigned 32-bit LCG twice:
  `state = 1664525*state + 1013904223`, initial state `0xC0FFEE`. Convert each
  state to `float` before `double` division by `4294967295.0`; scale to ±4 dB
  using `-4+8*u`. For draws `lo, hi` request
  `{LowShelf=lo, LowerMid=-lo, Articulation=-hi, Air=hi}`. The original external
  control variant instead uses `balance=0.5+0.5*(hi/4)` and `activity=1`; this
  representable trajectory is also tested through `TimbralFeatures`.
- Toggle at `0, 51200, 102400, ...`, enabled on even toggle indices; update
  gains before toggling when both events coincide. Test no changes, bypass
  alone, both gain paths alone/with toggles, equivalent features alone/with
  toggles, and an independent exact-coefficient DF-I reference. Preserve the
  original external source-enable variant and also test real mirror bypass
  with external controls and features.
- Feed the output through two cascaded normalized RBJ high-pass sections,
  each at 2 kHz with `Q=0.7071067811865476`. Keep detector history across
  warm-up; take the maximum absolute detector output from sample 48128
  (the first callback boundary at/after one second) through end of stream.
  The peak limit is 0.001 (−60 dBFS). Default gain T95 is 15 ms.

## 18. Known limitations

Real-world vocal-register classification quality and subjective musical usefulness are HIL items. No production integration in T3.
