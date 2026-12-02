# Test Run #002 — M1 Audio Core (Targeted Retest: BUG-001)

- **Дата:** 2026-12-02
- **Тип прогона:** Targeted Retest — изоляция входных каналов (BUG-001)
- **Сборка:** `app-debug.apk`, ветка `fix/001-explicit-stereo-mask`, коммит `f7afdb3` (пресеты P4–P7, дефолт P6 — `InputPreset::VoiceRecognition`)
- **Среда:** Xiaomi Pad 7 (HyperOS) + Focusrite Scarlett Solo 3rd Gen. Точная версия Android и схема USB-подключения (прямое соединение/хаб, питание) не фиксировались.
- **Связанные документы:** [Test Strategy](../../TEST_STRATEGY.md) · [HIL checklist](../../HIL_CHECKLIST.md) · [Test Run #001](test-run-m1-001.md) · [BUG-001](../bugs/BUG-001-mono-channel-isolation.md)
- **Итог:** **2 / 2 PASS** — блокер BUG-001 закрыт; блокировка с M1 Definition of Done / FR-M1-02 снята.

> Целевой ретест, а не полная HIL-приёмка: по [Test Strategy](../../TEST_STRATEGY.md) сборка и эмулятор не заменяют проверку физической USB-маршрутизации. Прогон выполнен на целевой связке железа, но охватывает только два пункта [HIL checklist](../../HIL_CHECKLIST.md) §2 — остальные статусы ниже явно отмечены как `NOT RUN`.

| ID | Проверка | Ожидаемый результат | Фактический результат | Статус |
| :--- | :--- | :--- | :--- | :---: |
| TC-03 | Изоляция `Mono In 1 (XLR)` от Input 2 | Записывается только Input 1; сигнал только с Input 2 не попадает в mono-файл | При захвате через `InputPreset::VoiceRecognition` (P6) утечка с соседнего канала ниже −100 dBFS | PASS |
| TC-04 | Изоляция `Mono In 2 (Inst)` от Input 1 | Записывается только Input 2; сигнал только с Input 1 не попадает в mono-файл | При захвате через `InputPreset::VoiceRecognition` (P6) утечка с соседнего канала ниже −100 dBFS | PASS |

## Покрытие и ограничения

- PASS зафиксирован только для TC-03/TC-04 ([HIL checklist](../../HIL_CHECKLIST.md) §2.1–2.2). Результат закрывает дефект из [Test Run #001](test-run-m1-001.md) и [BUG-001](../bugs/BUG-001-mono-channel-isolation.md).
- **NOT RUN** в этом целевом ретесте: остальные пункты полного [HIL checklist](../../HIL_CHECKLIST.md), в том числе 60-секундный WAV на ПК (§3), сворачивание приложения (§5.3) и отзыв `RECORD_AUDIO` (§5.4). Эти сценарии не проверялись и не должны трактоваться как пройденные.
- Протокол не заменяет итоговую приёмку HIL по [Test Strategy](../../TEST_STRATEGY.md) §3 (HIL Gate) и не подтверждает поведение на других устройствах/OEM Audio HAL.
