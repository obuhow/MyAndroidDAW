# BUG-002: ANR при открытии Pitch Roll (анализ интонации блокирует главный поток)

- **Severity:** Major — UI зависает и система показывает ANR
- **Priority:** High
- **Status:** Fixed — подтверждено сборкой и unit-тестом, ожидает HIL-ретеста
- **Found in:** ветка `feat/013-pitch-roll-polish`, база [`4eda891`](https://github.com/obuhow/MyAndroidDAW/commit/4eda891)
- **Environment:** Xiaomi Pad 7 (HyperOS) + Focusrite Scarlett Solo 3rd Gen
- **Связанные документы:** [Spec 013](../../specs/013-vocal-pitch-tracker-piano-roll.md) · [ARCHITECTURE.md](../../ARCHITECTURE.md) · [UI_DESIGN.md §5.5](../../UI_DESIGN.md)

## Симптом

При открытии Piano Roll (кнопка `clip_pitch_button`) или переключении алгоритма
`MPM (Vocal)` / `YIN (Clean)` интерфейс на несколько секунд перестаёт реагировать.
На длинных клипах система показывает диалог **Application Not Responding**: главный
поток не обрабатывает ввод дольше `5 s`.

Симптом воспроизводился тем надёжнее, чем длиннее WAV и чем чаще пользователь
трогал клавиши/транспорт во время анализа.

## Причина

Анализ интонации сам по себе шёл на `Dispatchers.IO`
(`StudioSession.analyzeClipPitch`, база `4eda891`, строки 718–726), но **вся
нативная операция была обёрнута в `synchronized(engineLock)`**:

```kotlin
// StudioSession.kt @ 4eda891:718-726
suspend fun analyzeClipPitch(...): FloatArray = withContext(Dispatchers.IO) {
    synchronized(engineLock) {
        AudioEngineBridge.nativeAnalyzeClipPitch(wavPath, trimStartFrames, lengthFrames, algo)
    }
}
```

`nativeAnalyzeClipPitch` читает и анализирует весь файл, поэтому удерживает
`engineLock` секундами. В это время главный поток вызывает функции, которые берут
тот же lock и **не являются suspend**:

- `playReferenceTone()` — `StudioSession.kt @ 4eda891:711-715`, вызывается из
  `PitchRollSheet` по тапу на клавишу/кадр (main thread);
- `barBeatTickToFrame()` — `StudioSession.kt @ 4eda891:431-434`, вызывается из UI
  при пересчёте позиции;
- `readSnapshot()`/`poll()` и другие короткие UI-запросы к движку.

Пока анализ держал `engineLock`, любой такой вызов на main thread блокировался на
мьютексе. Главный поток не мог обработать input → ANR.

Дополнительно UI-состояние анализа запускалось из `rememberCoroutineScope()` без
отмены и кэша: `StudioApp.kt @ 4eda891:700-708` и `1086-1094`. Повторное
переключение алгоритма или закрытие шторки оставляло «висящий» анализ, а результат
мог перезаписать состояние уже другой шторки.

## Исправление

1. **Нативный анализ вынесен из `engineLock`.** Анализатор только открывает и
   читает WAV, он не трогает состояние `AudioEngine`, поэтому lock ему не нужен.
   Теперь `playReferenceTone()` и транспорт не ждут анализа:
   `app/src/main/java/com/daw/ui/studio/StudioSession.kt:721-732`.
2. **Debug-only защита от main thread.** `assertNotOnMainThread()` вызывается в
   `analyzeClipPitch` (`StudioSession.kt:727`) и `loadClipPeaks`
   (`StudioSession.kt:358`). В debug-сборке попытка выполнить блокирующую
   операцию на UI-потоке сразу падает с понятной ошибкой
   (`StudioSession.kt:941-948`).
3. **StrictMode в debug.** `MainActivity.onCreate` включает
   `detectAll().penaltyLog()` для thread и VM policy только при
   `BuildConfig.DEBUG` (`app/src/main/java/com/daw/MainActivity.kt:22-28`), чтобы
   новые блокировки I/O на главном потоке были видны в logcat.
4. **Управляемая задача анализа.** В `StudioApp` добавлены:
   - `pitchCache` с ключом `wavPath|trimStartFrames|lengthFrames|algo`
     (`StudioApp.kt:154-155`);
   - `loadPitchAnalysis()` с отменой предыдущего `Job` и повторным использованием
     кэша (`StudioApp.kt:157-183`);
   - `DisposableEffect(pitchSheetOpen, selectedClipId)` — отмена анализа при
     закрытии шторки и смене клипа (`StudioApp.kt:185-191`).
5. **Корректная отмена.** `CancellationException` пробрасывается, а `finally`
   гарантированно снимает `pitchLoading`; при отмене UI не остаётся в состоянии
   «Analyzing…» навсегда.

## Доказательства и проверка

| Проверка | Где | Результат |
|---|---|---|
| Анализ больше не держит `engineLock` | `StudioSession.kt:721-732` | `nativeAnalyzeClipPitch` вне `synchronized` |
| Блокирующий вызов на main thread запрещён | `StudioSession.kt:727`, `358`, `941-948` | debug `check()` бросает исключение |
| StrictMode логирует I/O на main | `MainActivity.kt:22-28` | только `BuildConfig.DEBUG` |
| Анализ отменяется при закрытии/смене клипа | `StudioApp.kt:185-191` | `DisposableEffect` + `Job.cancel()` |
| Повторный анализ берётся из кэша | `StudioApp.kt:157-183` | ключ включает WAV, trim, length, algo |
| Тайминг кадров учитывает trim | `PitchTiming.kt:28-44` | unit-тест `PitchTimingTest` |

Сборка и тесты:

```text
./gradlew :app:testDebugUnitTest :app:assembleDebug --offline
BUILD SUCCESSFUL
```

## Остаточный риск

- `analyzeClipPitch` всё ещё вызывается из `rememberCoroutineScope`, но теперь
  только через `loadPitchAnalysis` и всегда на `Dispatchers.IO`.
- Если нативный анализатор когда-нибудь начнёт обращаться к `engineHandle`,
  вынос из `engineLock` станет небезопасным. Это зафиксировано комментарием в
  `StudioSession.kt:724-726`; при изменении контракта JNI lock нужно вернуть и
  вместо него сделать анализ асинхронным по отношению к UI.
- HIL-ретест на устройстве (открытие длинного клипа, переключение алгоритма во
  время анализа, тап по клавишам) ещё не выполнен.
