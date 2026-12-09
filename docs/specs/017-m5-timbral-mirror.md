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

Non-RT builder. Вход: mono PCM, sample rate, identity, VoiceAnalyzer output, M5FeatureExtractor results. T1 семантика: 48000 Hz, окно 2048, hop 512, причинные кадры. Eligible frames: ValidPitch/Spectral/HNR, voiced, pitchConfidence>=0.7, конечные F0/centroid/flatness/HNR, F0/centroid>0, flatness in [0,1]. Требуется >=100 eligible frames spanning >=1 s. Иначе insufficient-data.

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
Clamp [-4,+4]. Disabled/strength 0/activity 0 => all 0.

Smoothing T95:
a=exp(log(0.05)/(Fs*T95_s)), g[n]=a*g[n-1]+(1-a)*target[n]. Snap if |error|<1e-9.

## 6. EQ design

4 cascaded biquads: Low shelf 100 Hz S=1; Peaking 320 Hz Q=0.9; Peaking 2200 Hz Q=0.9; High shelf 7500 Hz S=1. Fs=48000. RBJ equations, normalize by a0. Zero-dB band uses exact identity (1,0,0,0,0), not cancelling poles/zeros.

## 7. Coefficient preparation

Outside RT: gain range -4..+4 dB, step 0.05, 161 entries/band, double precision. Immutable during processing. Runtime: bounded lookup + linear interpolation of coefficients by smoothed gain. No trig/pow/exp in process(). Schur stability: 1+a1+a2>0, 1-a1+a2>0, 1-a2>0.

## 8. Filter state

Direct-form transposed, independent L/R state, identical coeffs/control. No history reset on control update. Denormal flush threshold 1e-30. No saturation/limiter.

## 9. Bypass and lifecycle

prepare/reset/process/latencySamples/diagnostics. Max block 4096. In-place stereo. Arbitrary partitions.

Bypass:
- Initially disabled config: bit-exact passthrough, zero latency.
- Runtime disable: smooth dry/wet over 20 ms, continue state update, after completion output input exactly.
- Runtime enable: crossfade 20 ms.
- Strength zero => exact neutral passthrough.
latencySamples()=0. Reset clears all state, no alloc.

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

## 18. Known limitations

Real-world vocal-register classification quality and subjective musical usefulness are HIL items. No production integration in T3.
