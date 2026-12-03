# Test Run #003 — M2 Timeline & Rhythm (Functional & HIL Acceptance)

- **Дата:** 2026-12-03
- **Тип прогона:** M2 Functional & HIL Acceptance — финальная приёмка этапа Timeline & Rhythm перед релизом `v0.2.0-m2`
- **Сборка:** `app-debug.apk`, финальный коммит M2 [`24d3838`](https://github.com/obuhow/MyAndroidDAW/commit/24d3838) (`feat/006-timeline-editing-project-save` после мёржа в `main`); `core-dsp` — 90/90 юнит-тестов (Release `-Werror`, ASan+UBSan, TSan)
- **Среда:** Xiaomi Pad 7 (HyperOS, landscape) + Focusrite Scarlett Solo 3rd Gen, дефолт `InputPreset::VoiceRecognition` (P6)
- **Связанные документы:** [Test Strategy](../../TEST_STRATEGY.md) · [UI Design](../../UI_DESIGN.md) · [Spec 003 — Metronome & BPM Grid](../../specs/003-metronome-bpm-grid.md) · [Spec 004 — Studio UI & Metronome](../../specs/004-studio-ui-metronome.md) · [Spec 005 — Multi-Track Mixer & Export](../../specs/005-multitrack-mixer-export.md) · [Spec 006 — Timeline Editing & Project Save](../../specs/006-timeline-editing-project-save.md) · [Test Run #002](test-run-m1-002.md)
- **Итог:** **9 / 9 PASS** — критерии выхода M2 выполнены; регрессий M1 нет.

> Финальная приёмочная проверка этапа M2 на целевой связке железа по [Test Strategy](../../TEST_STRATEGY.md). Прогон охватывает функциональные требования Specs 003–006 и выборочную регрессию M1 (изоляция каналов, диагностика); полный HIL-чеклист M1 не повторялся целиком — непроверенные сценарии явно отмечены как `NOT RUN` ниже.

| ID | Проверка | Фактический результат | Статус |
| :--- | :--- | :--- | :---: |
| M2-01 | Studio UI & Transport Ergonomics (Spec 004/006) | Корректные системные отступы `WindowInsets.safeDrawing` на HyperOS; увеличенные кнопки транспорта (Rewind / Play / Stop / Record); переключение `[ Timeline \| Mixer ]`; полноэкранная ширина таймлайна при любом зуме | PASS |
| M2-02 | Sample-Accurate Metronome & Grid (Spec 003) | Чёткий акцент сильной доли; Tap Tempo; синхронное обновление клика и сетки для размеров 4/4, 3/4, 6/8, 1/1 | PASS |
| M2-03 | Multi-Track Recording (Overdubbing) & Arm Rec (Spec 005) | Переключение целевой дорожки (Arm Rec); запись 2+ дорожек под клик с звучанием ранее записанных дорожек; реальная огибающая волны — тишина рисуется ровной линией | PASS |
| M2-04 | Real-Time Mixer (Spec 005) | Чистое воспроизведение без искажений (после фикса `927f77e`); плавный отклик фейдеров Gain / Master и Pan; рабочие Mute / Solo; поканальные пик-метры | PASS |
| M2-05 | Timeline Editing: Move, Trim, Split, Snap, Zoom (Spec 006) | Перетаскивание выделенного клипа с Snap; неразрушающая обрезка краёв (Trim); нарезка по playhead (Split); Pinch-to-Zoom; правки отражаются в реальном звуке | PASS |
| M2-06 | Playhead Scrubbing & Manual Jump (Spec 006) | Тап/перетаскивание playhead на линейке тактов; ручной ввод Bar.Beat.Tick из шапки с автопрокруткой; старт Play/Record с выставленной позиции | PASS |
| M2-07 | Undo / Redo (до 10 шагов, Spec 006) | Отмена и повтор правок с корректной пересинхронизацией `AudioEngine` | PASS |
| M2-08 | Project Persistence (JSON, Spec 006) | Автосохранение и полное восстановление проекта (дорожки, клипы, волны, микс, BPM) после закрытия и повторного запуска приложения | PASS |
| M2-09 | Export WAV (OfflineMixdown) & M1 Regression | Чистый стерео WAV (24-bit PCM / 32-bit Float) в `Downloads/MyAndroidDAW/` с учётом обрезки и микса; изоляция каналов P6 и модальная шторка Audio & USB Diagnostics работают без регрессий | PASS |

## Покрытие и ограничения (NOT RUN)

- **NOT RUN** в этом прогоне и не должны трактоваться как пройденные:
  - длительный стресс-тест записи (сессия > 15 минут);
  - проверка на других моделях Android-планшетов (поведение на чужих OEM Audio HAL не подтверждено);
  - автоматизированные UI-тесты уровня L4 (Compose UI Test) — на момент прогона не реализованы.
- Протокол фиксирует ручную приёмку M2 и не заменяет регрессионный HIL-чеклист M1 целиком: его отдельные пункты (например, 60-секундный WAV на ПК) не повторялись.
