# Spec 002: Multi-Track Mixer & Raw WAV Export (`core-dsp`)

* **Milestone:** M1 (Audio Core)
* **Branch:** `feat/002-multitrack-mixer`
* **Status:** Ready for implementation

## 1. Цель
Реализовать в независимом C++20 модуле `core-dsp` lock-free многодорожечный микшер (Gain, Pan, Mute, Solo, Master Gain) и оффлайн-экспорт сырого микса из набора WAV-дорожек в итоговый стерео WAV-файл (24-bit PCM или 32-bit Float), чтобы закрыть кодовую часть этапа M1.

## 2. Интерфейс и архитектура (`core-dsp`)

### 2.1. `dsp::TrackMixParams` и `dsp::Mixer` (`include/dsp/Mixer.h`, `src/Mixer.cpp`)
* Константы: `kMaxTracks = 16` (фиксированный верхний предел без динамических аллокаций в `process`).
* `struct TrackMixParams`:
  * `float gain = 1.0f;` (линейный коэффициент, `>= 0.0f`; хелпер `dbToLinear(float db)` с `-inf` при `<= -96 dB`)
  * `float pan = 0.0f;` (`-1.0f` = Left, `0.0f` = Center, `+1.0f` = Right; equal-power pan law: `L = cos(theta)`, `R = sin(theta)`, где `theta = (pan + 1.0f) * pi / 4.0f`)
  * `bool muted = false;`
  * `bool solo = false;`
* `struct TrackBufferView`:
  * `const float* data = nullptr;` (interleaved, `channels` = 1 или 2)
  * `uint32_t channels = 1;`
  * `size_t numFrames = 0;`
* `class Mixer`:
  * `void setMasterGain(float gain) noexcept;`
  * `void mixBlock(std::span<const TrackBufferView> tracks, std::span<const TrackMixParams> params, float* outStereoInterleaved, size_t numFrames) const noexcept;`
    * Обнуляет `outStereoInterleaved` (`2 * numFrames` сэмплов).
    * Логика **Solo/Mute:** если хотя бы у одной дорожки `solo == true`, звучат только дорожки с `solo == true` (игнорируя их `muted`, либо документировано `solo && !muted` — выбрать стандартное DAW-поведение: `solo` имеет приоритет над `muted`). Если ни одна дорожка не в `solo`, звучат все дорожки с `muted == false`.
    * Для моно-дорожки (`channels == 1`): `L += s * gain * panL`, `R += s * gain * panR`.
    * Для стерео-дорожки (`channels == 2`): `L += inL * gain * panL`, `R += inR * gain * panR` (balance/pan с сохранением стереобазы).
    * Применяет `masterGain_` и защиту от `NaN`/`Inf` (замена невалидных входных значений на `0.0f` или проверка в тестах).
    * **Без клиппинга внутри `mixBlock`** (оставляет headroom в float32; клиппинг/ограничение — на уровне `WavWriter` для PCM24 или будущего Limiter в M3).

### 2.2. `dsp::OfflineMixdown` (`include/dsp/OfflineMixdown.h`, `src/OfflineMixdown.cpp`)
* `struct MixdownTrackSpec`:
  * `std::string wavPath;`
  * `TrackMixParams params;`
* `struct MixdownResult`:
  * `bool ok = false;`
  * `size_t framesWritten = 0;`
  * `float peakLinear = 0.0f;`
  * `std::string error;`
* Функция `MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks, const std::string& outputWavPath, WavFormat outputFormat, float masterGain = 1.0f, size_t blockSize = 1024)`:
  * Открывает все входные WAV через `dsp::WavReader`.
  * Проверяет совпадение `sampleRate` всех дорожек (при несовпадении возвращает `ok = false` с понятной ошибкой; пустой список дорожек → `ok = false`).
  * Читает дорожки блоками по `blockSize` фреймов до окончания самой длинной дорожки (более короткие дорожки после EOF дополняются тишиной).
  * Сводит каждый блок через `dsp::Mixer::mixBlock(...)`, обновляет `peakLinear` и пишет результат в стерео `dsp::WavWriter` (`outputFormat`: `Pcm24` или `Float32`).

## 3. Ограничения
* `Mixer::mixBlock` строго `noexcept`, **без аллокаций, мьютексов и I/O** (готов к вызову в real-time аудиопотоке).
* `core-dsp` остаётся полностью независимым от Android SDK / Oboe.
* Сборка с `-Wall -Wextra -Wpedantic -Werror`, форматирование по `.clang-format`.

## 4. Критерии приёмки (Acceptance Criteria)
1. Новые юнит-тесты в `core-dsp/tests/MixerTest.cpp` и `OfflineMixdownTest.cpp` проверяют:
   * Суммирование 2+ моно и стерео дорожек с точным расчётом `Gain` и `MasterGain`.
   * Equal-power `Pan` (`-1.0` → только L, `+1.0` → только R, `0.0` → равная энергия `~0.7071` в L и R).
   * Логику `Mute` и `Solo` (одна и несколько дорожек в Solo, приоритет Solo над Mute).
   * Инварианты сигнала: тишина → тишина, конечные входы не дают `NaN`/`Inf`.
   * `OfflineMixdown`: экспорт 2 дорожек разной длины (mono + stereo) в WAV 24-bit PCM и 32-bit Float, обратное чтение через `WavReader` и проверка длительности, числа каналов (2) и ожидаемых значений сэмплов.
   * Ошибки: несовпадение `sampleRate` или пустой список дорожек возвращают `ok = false`.
2. Все тесты `core-dsp` проходят в **Release**, **ASan/UBSan** и **TSan** (`setarch -R`).
3. `clang-format --dry-run --Werror` проходит без ошибок.