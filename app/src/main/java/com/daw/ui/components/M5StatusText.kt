package com.daw.ui.components

import com.daw.ui.studio.M5PathStatus
import com.daw.ui.studio.M5PreparationState
import com.daw.ui.studio.M5PreparationStatus
import com.daw.ui.studio.M5PreparationFailureReason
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
    val effective = when {
        status.blockResult == M5PathStatus.Ready && status.effectiveStreams != 0 ->
            "M5 активен · задержка ${status.effectiveLatencySamples} отсч. (PDC)" +
                (status.effectiveGlueMix?.let { " · Glue Mix ${(it * 100).roundToInt()}%" } ?: "") +
                (status.effectiveGhostEnabled?.let { if (it) " · Ghost включён" else " · Ghost выключен" } ?: "")
        status.blockResult == null && status.effectiveStreams != 0 ->
            "M5 выбран · ожидание первого аудиоблока"
        else -> null
    }
    val preparation = when (status.state) {
        M5PreparationState.Pending -> "Подготовка M5 · в очереди"
        M5PreparationState.Rendering -> "Подготовка M5 · ${status.completedStreams}/${status.requiredStreamCount}"
        M5PreparationState.Deferred -> "Подготовка M5 отложена"
        M5PreparationState.Ready -> if (status.ready) {
            "M5 готов · включается на границе текущего воспроизведения"
        } else {
            "M5 запрошен · ожидание подготовки"
        }
        M5PreparationState.Active -> return effective ?: "Обычный микс · ${m5FallbackText(status.fallbackReason)}"
        M5PreparationState.Failed -> "Подготовка M5 не удалась: ${m5FailureText(status.failureReason)}"
        M5PreparationState.ResourceLimited -> "Достигнут лимит ресурсов M5: ${m5FailureText(status.failureReason)}"
        M5PreparationState.Cancelled -> "Подготовка M5 отменена"
        M5PreparationState.Stale -> "Данные M5 устарели"
        M5PreparationState.Disabled -> "M5 запрошен · подготовка ещё не началась"
        M5PreparationState.Shutdown -> "Подготовка M5 недоступна"
    }
    if (effective != null) return "$effective · $preparation"
    return when (status.state) {
        M5PreparationState.Ready, M5PreparationState.Disabled -> preparation
        else -> "$preparation; пока звучит обычный микс"
    }
}

private fun m5FallbackText(reason: M5PathStatus?): String = when (reason) {
    M5PathStatus.Missing -> "нет подготовленных данных M5"
    M5PathStatus.Stale -> "данные M5 устарели"
    M5PathStatus.Invalid -> "данные M5 не прошли проверку"
    else -> "M5 недоступен"
}

private fun m5FailureText(reason: M5PreparationFailureReason): String = when (reason) {
    M5PreparationFailureReason.InvalidContext -> "контекст проекта устарел"
    M5PreparationFailureReason.InvalidStreams -> "запрошены несовместимые потоки"
    M5PreparationFailureReason.InvalidRange -> "некорректный диапазон клипов"
    M5PreparationFailureReason.MissingBassPcm -> "нет подготовленного баса"
    M5PreparationFailureReason.MissingVocalPcm -> "нет подготовленного вокала"
    M5PreparationFailureReason.MissingKeysSendPcm -> "нет источника посыла клавиш"
    M5PreparationFailureReason.InvalidPcmSource -> "исходный PCM не прошёл проверку"
    M5PreparationFailureReason.InvalidVoicePolicy -> "профиль голоса не прошёл проверку"
    M5PreparationFailureReason.ResourceLimited -> "недостаточно зарезервированных ресурсов"
    M5PreparationFailureReason.WorkerFailed -> "фоновый рендер завершился с ошибкой"
    M5PreparationFailureReason.ActivationUnavailable -> "движок не смог включить подготовленный тракт"
    M5PreparationFailureReason.None -> "неизвестная причина"
}
