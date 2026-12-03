# Spec 013: Vocal Pitch Tracker (MPM / YIN) & Piano Roll UI (`core-dsp` + `app/`)

* **Milestone:** M4 (Smart Mixing, Vocal Assistant & Overdubbing)
* **Branch:** `feat/013-vocal-pitch-tracker-piano-roll`
* **Status:** Implemented
* **Related:** `docs/M4_SMART_MIXING.md` (§4, §6.4, §8), `docs/UI_DESIGN.md`, `docs/TEST_STRATEGY.md`

## 1. Цель
Реализовать в `core-dsp` детерминированный детектор основного тона вокала (`dsp::PitchTracker` на MPM/YIN без ML) и добавить в `app/` интерактивный экран/шторку Piano Roll + Pitch Curve.

## 2. DSP-ядро (`core-dsp`)

### 2.1 `dsp::PitchTracker` (`include/dsp/PitchTracker.h`, `src/PitchTracker.cpp`)
Чистый C++20, без ML и внешних библиотек; независим от Android SDK/Oboe.

API согласно спецификации (Config, Result, processOffline, processBlock, getLastResults, утилиты freqToMidiFloat/freqToMidiAndCents/midiToFreqHz, medianSmooth3).

### 2.2 Формулы
MIDI = 69 + 12*log2(f0/440); midiNote=clamp(round(MIDI),0,127); cents=(MIDI-midiNote)*100.

MPM: NSDF для лагов [minLag,maxLag], первый ключевой максимум >=0.93*globalMax, параболическая интерполяция, confidence=clamp(peak,0,1).

YIN: difference d(tau), CMNDF d'(tau), первый локальный минимум ниже порога, параболическая интерполяция, confidence=clamp(1-minDiff,0,1).

Фильтрация: RMS<silence или confidence<threshold или freq вне диапазона -> unvoiced.

medianSmooth3 в processOffline: одиночный voiced между двумя unvoiced гасится; три подряд voiced -> freq=медиана трёх.

## 3. Нативный слой
nativeAnalyzeClipPitch(wavPath, trimStartFrames, lengthFrames, algo): FloatArray упаковка [sampleRate,hopSize,count,(frameIndex,voiced,freq,midi,cents,confidence)*count].

nativePlayReferenceTone(freqHz, durationMs) -> AudioEngine::playReferenceTone (lock-free sine, fade-in/out 10ms).

## 4. Compose UI
PitchRollSheet.kt, кнопка Pitch (clip_pitch_button), переключатель MPM|YIN (pitch_algo_toggle), canvas (pitch_roll_canvas), safeDrawing, тап по ноте -> reference tone, долгое нажатие -> inspector.

## 5. Сборка/доки
CMake guards. clang-format. Доки обновлены.