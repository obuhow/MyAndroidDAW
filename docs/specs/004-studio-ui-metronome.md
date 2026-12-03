# Spec 004: Studio UI Shell & Real-Time Metronome Integration (`app/`)

* **Milestone:** M2 (Timeline & Rhythm)
* **Branch:** `feat/004-studio-ui-metronome`
* **Status:** Ready for implementation
* **Related:** `docs/UI_DESIGN.md`, `docs/specs/003-metronome-bpm-grid.md`, `docs/adr/004-usb-input-preset.md`

## 1. Цель
Перевести Android-приложение (`app/`) с отладочного экрана M1 Test Harness на студийный интерфейс из `docs/UI_DESIGN.md` (Studio Minimalism, landscape для Xiaomi Pad 7) и интегрировать `dsp::TempoGrid` + `dsp::Metronome` в Oboe `AudioEngine`, чтобы на реальном железе работали транспорт, сэмпл-точный клик, отображение `Bar.Beat.Tick` и полная диагностика M1 в модальной шторке.

## 2. Нативный слой (`AudioEngine` + `JniBridge`)

### 2.1. Интеграция `dsp::Metronome` и `dsp::TempoGrid` в `AudioEngine`
* Добавить в `AudioEngine` поля:
  * `dsp::Metronome metronome_;`
  * `std::atomic<int64_t> playheadFrames_{0};`
  * `std::atomic<bool> isPlaying_{false};`
* В `onAudioReady` выходного потока (строго lock-free, без аллокаций, мьютексов, I/O и JNI):
  * Если активен `Play` или `Record`:
    1. Обнулить выходной стерео-буфер.
    2. Если воспроизводится записанный WAV — подмешать его сэмплы в буфер (моно дублировать в L/R) с применением громкости дорожки/мастера.
    3. Вызвать `metronome_.mixIntoStereo(outStereo, numFrames, currentPlayheadFrame)` (аддитивно подмешивает клик, если метроном включён).
    4. Увеличить `playheadFrames_` на `numFrames` (`fetch_add`).
    5. Обновить атомарные пики мастера `masterPeakLeft_` / `masterPeakRight_`.
  * **Важно:** нажатие **Play** должно запускать выходной Oboe-поток и метроном **даже если ещё не записан ни один WAV** (чтобы метроном и playhead работали с первой секунды запуска).
* Методы управления из UI (через JNI):
  * `startPlayback()` / `stopTransport()` / `rewindTransport()` (сброс `playheadFrames_` в `0`)
  * `setMetronomeEnabled(bool)`
  * `setBpm(double bpm)` (клэмп `[20.0, 300.0]`)
  * `setTimeSignature(int numerator, int denominator)`
  * `setMetronomeGain(float gain)`
  * `getPlayheadFrames(): Long`
  * `getBarBeatTick(): IntArray` (или расчёт через `dsp::TempoGrid` на стороне C++ → `[bar, beat, tick]`)
  * `getMasterPeaks(): FloatArray` (`[left, right]`)
* **Сохранение M1:** запись в WAV (`Mono In 1`, `Mono In 2`, `Stereo 1-2`), выбор `deviceId`, `InputPreset` (`P4–P7`, дефолт `P6 VoiceRecognition`), `Raw L / Raw R / Routed` пики и телеметрия открытого потока остаются полностью рабочими.

## 3. Android UI (`app/src/main/java/com/daw/ui/...`)

Реализовать строго по `docs/UI_DESIGN.md` с разбиением на читаемые файлы (`theme/StudioTheme.kt`, `components/TopTransportBar.kt`, `screens/TimelineScreen.kt`, `screens/MixerScreen.kt`, `components/DiagnosticsSheet.kt`):

1. **Визуальная система (`StudioTheme.kt`):**
   * Точные HEX-токены из `docs/UI_DESIGN.md` (`#121316`, `#1B1D22`, `#252830`, `#2E323C`, `#434957`, `#E8EAED`, `#8E94A0`, Rec `#FF453A`, Solo `#FFD60A`, Mute `#4C8DF6`, Waveform `#C4C9D4`, Selection `#8AB4F8`).
   * `FontFamily.Monospace` для таймкода `Bar.Beat.Tick`, BPM и dB.
   * Принудительная альбомная ориентация в `AndroidManifest.xml` (`screenOrientation="landscape"` или `sensorLandscape`).

2. **Top Transport Bar (`56 dp`, единая для обоих экранов):**
   * Слева: кликабельная пилюля статуса USB `[● Focusrite 48k · 30ms]` (`testTag = "usb_status_pill"`). Показывает статус подключения, `sampleRate` и `latency`; по тапу открывает шторку диагностики.
   * Центр: кнопки `Rewind`, `Play` (`testTag = "transport_play"`), `Stop`, `Record` (`testTag = "transport_record"`), моноширинный счётчик `001.1.00`, кнопка `BPM` (тап открывает компактный поповер/диалог с `-1/+1`, слайдером, выбором размера `4/4`, `3/4`, `6/8` и кнопкой **Tap Tempo**), переключатель метронома `▲`.
   * Справа: сегментный переключатель **`[ Timeline | Mixer ]`** (`testTag = "tab_timeline"`, `testTag = "tab_mixer"`).

3. **Экран 1 — Timeline (`TimelineScreen.kt`):**
   * Левая колонка (`Track Headers`): список дорожек (по умолчанию 1 активная дорожка `Track 1`, привязанная к записи/воспроизведению M1, плюс кнопка `[+ Add]` для добавления UI-дорожек), на каждой дорожке: выбор входа (`In 1` / `In 2` / `St`), кнопки `Arm Rec`, `M`, `S` и компактный уровень.
   * Верхняя полоса справа (`Edit & Ruler Bar`): кнопки `Snap`, `Split` (`testTag = "clip_split"`), `Del` и линейка тактов `| 1 | 2 | 3 | 4 |`.
   * Рабочая область (`Timeline Canvas`): сетка тактов и долей, плавно движущийся вертикальный **Playhead** (синхронизирован с `playheadFrames` с частотой ~30–60 Гц вне audio callback), отображение записанного клипа на `Track 1` с возможностью выделения тапом.

4. **Экран 2 — Mixer (`MixerScreen.kt`):**
   * Горизонтально прокручиваемые канальные линейки (`~112 dp` шириной): название, выбор входа, слайдер `Pan` (двойной тап → `Center`), `Arm / M / S`, высокий вертикальный фейдер (`~60%` высоты, двойной тап → `0.0 dB`), Peak Meter и подпись dB.
   * Закреплённая справа **Master-секция**: стерео Peak Meter (`L/R`), Master Fader, числовой уровень и кнопка **`Export WAV`** (`testTag = "export_wav"`, открывает диалог выбора `24-bit PCM` / `32-bit Float` с понятным статусом; полный многодорожечный экспорт будет подключён в следующей итерации).

5. **Модальная шторка — Audio & USB Diagnostics (`DiagnosticsSheet.kt`):**
   * Вмещает всю отладочную функциональность M1 Test Harness:
     * Выбор входного `DeviceId` (автовыбор USB при наличии).
     * Переключатель `InputPreset` (`P4–P7`, дефолт `P6 VoiceRecognition` с пометкой *Recommended for HyperOS*).
     * Три раздельных индикатора в реальном времени: `Raw L (In 1)`, `Raw R (In 2)`, `Routed`.
     * Телеметрия Oboe: `API`, `ChannelCount`, `SampleRate`, `FramesPerBurst`, `SharingMode`, `Estimated Latency`, `XRuns`.

## 4. Критерии приёмки (Acceptance Criteria)
1. Нативный C++ код (`AudioEngine`, `JniBridge`) собирается под `arm64-v8a` в GitHub Actions без ошибок и предупреждений; в `onAudioReady` нет аллокаций, мьютексов, I/O и JNI.
2. Все существующие 83 теста `core-dsp` проходят (Release, ASan+UBSan, TSan), `clang-format --dry-run --Werror` зелёный.
3. GitHub Actions джоба `android-build` успешно собирает и выкладывает `app-debug.apk`.
4. На экране присутствуют все обязательные `testTag` из `docs/UI_DESIGN.md` (`transport_play`, `transport_record`, `tab_timeline`, `tab_mixer`, `usb_status_pill`, `clip_split`, `export_wav`).
