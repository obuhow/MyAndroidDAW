package com.daw.ui.components

import com.daw.ui.studio.M5PathStatus
import com.daw.ui.studio.M5PreparationState
import com.daw.ui.studio.M5PreparationStatus
import com.daw.ui.studio.M5SessionConfiguration
import com.daw.ui.studio.M5StyleSettings
import kotlin.math.roundToInt

internal fun m5StatusText(
    settings: M5StyleSettings,
    status: M5PreparationStatus?,
    request: M5SessionConfiguration = settings.sessionConfiguration(),
): String {
    if (request.copy(voiceSections = emptyList()) != settings.sessionConfiguration()) return "Настройки M5 сохранены · сохранённый запрос не активирован"
    if (!request.enabled) return "M5 выключен"
    if (status == null || status.requestedStreams != request.requiredStreams) return "M5 запрошен · ожидание статуса движка"
    return when (status.state) {
        M5PreparationState.Pending -> "Подготовка M5 · в очереди; пока звучит обычный микс"
        M5PreparationState.Rendering -> "Подготовка M5 · ${status.completedStreams}/${status.requiredStreamCount}; пока звучит обычный микс"
        M5PreparationState.Deferred -> "Подготовка M5 отложена; пока звучит обычный микс"
        M5PreparationState.Ready -> if (status.ready) {
            "M5 готов · включится при следующем запуске транспорта"
        } else {
            "M5 запрошен · ожидание подготовки"
        }
        M5PreparationState.Active -> when {
            status.blockResult == M5PathStatus.Ready && status.effectiveStreams == status.requestedStreams ->
                "M5 активен · задержка ${status.effectiveLatencySamples} отсч. (PDC)" +
                    (status.effectiveGlueMix?.let { " · Glue Mix ${(it * 100).roundToInt()}%" } ?: "") +
                    (status.effectiveGhostEnabled?.let { if (it) " · Ghost включён" else " · Ghost выключен" } ?: "")
            status.blockResult == null && status.effectiveStreams == status.requestedStreams ->
                "M5 выбран · ожидание первого аудиоблока"
            else -> "Обычный микс · ${m5FallbackText(status.fallbackReason)}"
        }
        M5PreparationState.Failed -> "Обычный микс · подготовка M5 не удалась"
        M5PreparationState.ResourceLimited -> "Обычный микс · лимит ресурсов M5"
        M5PreparationState.Cancelled -> "Обычный микс · подготовка M5 отменена"
        M5PreparationState.Stale -> "Обычный микс · данные M5 устарели"
        M5PreparationState.Disabled -> "M5 запрошен · подготовка ещё не началась"
        M5PreparationState.Shutdown -> "Обычный микс · подготовка M5 недоступна"
    }
}

private fun m5FallbackText(reason: M5PathStatus?): String = when (reason) {
    M5PathStatus.Missing -> "нет подготовленных данных M5"
    M5PathStatus.Stale -> "данные M5 устарели"
    M5PathStatus.Invalid -> "данные M5 не прошли проверку"
    else -> "M5 недоступен"
}
