# HIL — M4 T5: Live / Export parity

- Дата: 2026-12-07.
- Устройство: Xiaomi Pad 7 + Scarlett Solo 3rd Gen.
- Проверенный SHA: `ae5b48ca91ab458d0619889b91735020daa28975`.
- Источник HIL: подтверждение владельца.
- HIL: 8/8 PASS.
- C++: 239/239 PASS.
- Kotlin: 102/102 PASS.

| Проверка | Результат |
|---|---|
| StereoReverb без хрипа | PASS |
| Wide Ambient работает сразу | PASS |
| Vintage Warmth слышен | PASS |
| Intimate Vocal слышен | PASS |
| A/B переключается правильно | PASS |
| Хвост затухает при Send=0 | PASS |
| Слышимых щелчков при A/B нет | PASS |
| Export WAV соответствует Live | PASS |

30-минутный xrun-тест (48 кГц / 256 frames) не подтверждён этой приёмкой.

## Регрессионная проверка

В T5-R4 `SmartReverbSnapshotPreservesLiveWetLevel` заменён на
`FactorySmartReverbPresetsHaveCalibratedWetLevels`. Новый тест берёт параметры
Intimate Vocal, Vintage Warmth и Wide Ambient из factory JSON, публикует и
читает их через `dsp::StyleSnapshot`, затем вызывает production mapping
`dsp::reverbParamsFromSnapshot`. Он проверяет линейный return gain, измеряет
wet/dry и изменение уровня на выходе реального `dsp::SignalPath` и сравнивает
Live с WAV из `dsp::exportMixToWav`.

Прежнее независимое сравнение с вручную заданными параметрами legacy Live
для произвольного снапшота (включая посэмпловое равенство) удалено. Сравнение
уровней до и после калибровки теперь использует один production mapping.
Отдельные проверки `Bounded397HzToneDoesNotOverloadOrdinaryReverb` и
`StyleBypassRestoresMasterReverb` покрывают StereoReverb через snapshot.
