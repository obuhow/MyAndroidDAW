# Test Run #004 — M3 DSP Effects (Functional & HIL Acceptance)

- **Дата:** 2026-12-03
- **Тип прогона:** M3 Functional & HIL Acceptance — финальная приёмка этапа DSP Effects перед релизом `v0.3.0-m3`
- **Сборка:** `app-debug.apk`, финальный коммит M3 [`91bdf76`](https://github.com/obuhow/MyAndroidDAW/commit/91bdf76) (`feat/009-send-reverb-bus` после мёржа в `main`); `core-dsp` — 123/123 юнит-тестов (Release `-Werror`, ASan+UBSan, TSan)
- **Среда:** Xiaomi Pad 7 (HyperOS, landscape) + Focusrite Scarlett Solo 3rd Gen, дефолт `InputPreset::VoiceRecognition` (P6)
- **Связанные документы:** [Test Strategy](../../TEST_STRATEGY.md) · [UI Design](../../UI_DESIGN.md) · [Spec 007 — Channel EQ & Master Limiter](../../specs/007-channel-eq-master-limiter.md) · [Spec 008 — Real-Time FX UI & Persistence](../../specs/008-realtime-fx-ui-persistence.md) · [Spec 009 — Send Reverb Bus](../../specs/009-send-reverb-bus.md) · [Test Run #003](test-run-m2-003.md)
- **Итог:** **7 / 7 PASS** — критерии выхода M3 выполнены; регрессий M1/M2 нет.

> Финальная приёмочная проверка этапа M3 на целевой связке железа по [Test Strategy](../../TEST_STRATEGY.md). Прогон охватывает функциональные требования Specs 007–009 и выборочную регрессию M1/M2; полный HIL-чеклист M1 не повторялся целиком — непроверенные сценарии явно отмечены как `NOT RUN` ниже.

| ID | Проверка | Фактический результат | Статус |
| :--- | :--- | :--- | :---: |
| M3-01 | Per-Track Channel EQ & Live Frequency Curve | Кнопка **EQ** на канальной линейке открывает `ChannelEqSheet`; HPF (20–300 Гц) и 3-полосный EQ (Low / Mid Freq & Gain / High) слышны в реальном времени без щелчков, кривая АЧХ на Canvas обновляется плавно и совпадает со звуком (`dsp::ChannelEq::magnitudeDbAt`) | PASS |
| M3-02 | Master Limiter & Gain Reduction Meter (GR) | Кнопка **Lim** открывает `MasterLimiterDialog` (Ceiling, Release); перегруженный микс удерживается без клиппинга, янтарная шкала GR (0 .. −12 dB) на Master-секции отображает реальное ослабление, метроном не вызывает пампинг микса | PASS |
| M3-03 | Multi-Take Recording on Single Track | Запись нового отрезка на свободном участке дорожки добавляет новый клип, не удаляя ранее записанные дубли (после фикса `12c5f2f`); соблюдается лимит 16 клипов на дорожку, все дубли воспроизводятся и редактируются независимо | PASS |
| M3-04 | StereoReverb Send Bus & Presets | Слайдер **Rev** на дорожках и `MasterReverbDialog` (Vocal Plate, Small Room, Hall) формируют чистый стерео-хвост в реальном времени без влияния на метроном; пост-фейдерная логика (Mute / Solo / фейдер) работает корректно | PASS |
| M3-05 | Export WAV Parity & Reverb Tail | Export WAV (24-bit PCM / 32-bit Float) через `dsp::OfflineMixdown` применяет поканальный `ChannelEq`, шину `StereoReverb` (с плавным затуханием хвоста после окончания сухого клипа) и `MasterLimiter`; готовый файл в `Downloads/MyAndroidDAW/` звучит 1-в-1 с живым миксом | PASS |
| M3-06 | FX Undo/Redo & Project Persistence (JSON) | Настройки EQ, `reverbSend`, `MasterLimiter` и `MasterReverb` фиксируются в Undo/Redo (1 шаг на жест слайдера) и полностью восстанавливаются после перезапуска приложения; старые проекты M2 загружаются без ошибок | PASS |
| M3-07 | M1/M2 Regression Check | Изоляция каналов P6, Audio & USB Diagnostics, метроном (1/1, 3/4, 4/4, 6/8), овердаббинг, монтаж (Move/Trim/Split/Zoom) и скраббинг playhead работают без регрессий | PASS |

## Покрытие и ограничения (NOT RUN)

- **NOT RUN** в этом прогоне и не должны трактоваться как пройденные:
  - длительный стресс-тест CPU/батареи при 16 одновременно активных дорожках с EQ+Reverb;
  - замеры THD/АЧХ аппаратным аудиоанализатором;
  - автоматизированные UI-тесты уровня L4 (Compose UI Test).
- Протокол фиксирует ручную приёмку M3 и не заменяет регрессионный HIL-чеклист M1 целиком: его отдельные пункты (например, 60-секундный WAV на ПК) не повторялись.