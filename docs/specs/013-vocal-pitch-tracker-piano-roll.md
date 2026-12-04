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

`PitchRollSheet.kt` открывается кнопкой Pitch (`clip_pitch_button`) для выделенного
клипа с WAV, использует `safeDrawing`; переключатель MPM|YIN — `pitch_algo_toggle`;
canvas — `pitch_roll_canvas`.

### 4.1 Раскладка

- Фиксированная шапка вне прокрутки, одна строка <= **96 dp**: название тейка
  (12 sp), `In-Tune` 32–40 sp с диапазоном нот и средним отклонением налево;
  легенда `±15¢` / `±35¢` / `>35¢` (квадраты >= 12 dp, подписи 12 sp, шаг >= 12 dp),
  переключатель MPM|YIN, Play/Stop, `-`/`+` и X направо. Процент окрашен нейтрально
  ниже 50 %, жёлтым 50–79 %, зелёным от 80 %. Без voiced-кадров выводится
  «нет данных», а не 0 %.
- Левая колонка нот ровно **56 dp**: полоска клавиш 20 dp + ярлыки 36 dp; высота
  строки по умолчанию **36 dp**, диапазон **20–96 dp**. Чёрные клавиши — более
  тёмная заливка строки, белый цвет зарезервирован под подсветку эталонного тона.
- Тактовая линейка **28–32 dp**; canvas занимает всё оставшееся место, ширина —
  экран; горизонтальный скролл общий с линейкой, вертикальный — только внутри
  canvas.
- Inspector снизу: высота >= **48 dp** (фактически 54 dp), данные >= 14 sp,
  всегда виден и заполнен: без выделенного кадра показывает сводку (In-Tune,
  диапазон, среднее отклонение, такты). Долгое нажатие закрепляет inspector
  (PINNED), тап показывает без закрепления.
- Сводка считается только по voiced-кадрам с confidence >= **0.8** для MPM и
  >= **0.6** для YIN; диапазон — 2 %/98 % перцентили MIDI, чтобы одиночный
  выброс не растягивал ролл.

### 4.2 Тайминг

Все позиции (линейка, сетка, inspector, playhead, авто-скролл) считаются в кадрах
проекта через `PitchTimeline`: `clipStartFrame + frameIndex`. Нативный срез уже
начинается с `trimStartFrames`, поэтому trim повторно не прибавляется
(`PitchGeometry.clipOriginFrame`); playhead — `snapshot.playheadFrames`, как на
Timeline.

Важно: нативный `frameIndex` — это **смещение в сэмплах** внутри обрезанного
среза (`i * hopSize` в `PitchTracker::processOffline`), а не порядковый номер
кадра. Поэтому `hopSize` не умножается повторно: иначе кривая уезжает вправо,
а конец тактовой линейки раздувается в сотни раз. `trimStartFrames` передаётся только в `PitchClipRequest` (срез) —
без него линейка и inspector сдвигаются на весь обрезанный пре-ролл. Единицы:
`framesPerBeat = sampleRate * 60 / bpm`, `framesPerBar = framesPerBeat *
beatsPerBar`; bar/beat 1-based. При 120 BPM 4/4 такт 2 начинается на 2.0 s.

### 4.3 Жесты и зум

- Один `Modifier.pointerInput(Unit)`:
  - один палец — тап (reference tone + выбор кадра), долгое нажатие (pin),
    прокрутка по независимым осям;
  - два пальца — pinch: горизонтальный жест меняет time zoom, вертикальный —
    высоту строк; порог 8 % накапливается отдельно по каждой оси, изменения
    потребляются, прокрутка и долгое нажатие на время pinch отключены;
  - двойной тап сбрасывает зум/скролл к fit.
- Стартовый time zoom — fit по длине клипа, но не уже **1 s**; зум кнопками
  масштабируется вокруг playhead (или центра), `-` заблокирована на минимуме.
- `secondsVisible`, `scrollX`, `scrollY`, `rowHeightDp` сохраняются через
  `rememberSaveable`.
- Playhead синхронизирован с транспортом; авто-скролл не срабатывает, пока
  пользователь жестикулирует.
- Кривая интонации строится из заранее рассчитанных `Path` (без JNI и аллокаций
  в draw), толщина 3 dp.

### 4.4 Фоновый анализ

Анализ и чтение WAV выполняются только на `Dispatchers.IO`; `engineLock` не
удерживается во время анализа. Debug-сборка проверяет это через
`assertNotOnMainThread()` и StrictMode. Задача анализа отменяется при закрытии
шторки/смене клипа, результаты кэшируются по `wavPath|trim|length|algo`
(см. [BUG-002](../qa/bugs/BUG-002-pitch-analysis-anr.md)).

## 5. Сборка/доки
CMake guards. clang-format. Доки обновлены. `:app:testDebugUnitTest` содержит
`PitchTimingTest` (120 BPM, 4/4, клип с bar 5.1, кадр 2.58 s).