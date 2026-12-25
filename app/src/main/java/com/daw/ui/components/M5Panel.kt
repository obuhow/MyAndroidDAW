package com.daw.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Button
import androidx.compose.material3.FilterChip
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import com.daw.ui.studio.M5PreparationStatus
import com.daw.ui.studio.MIN_GHOST_SUSTAIN_MS
import com.daw.ui.studio.M5SessionConfiguration
import com.daw.ui.studio.M5StyleSettings
import com.daw.ui.studio.M5VoiceMode
import com.daw.ui.studio.M5VoiceRegister
import com.daw.ui.studio.ProjectVoiceSection
import com.daw.ui.studio.VoiceProfile
import com.daw.ui.studio.toNativeVoiceSections
import com.daw.ui.theme.StudioColors
import com.daw.ui.theme.StudioText
import java.util.Locale
import kotlin.math.abs
import kotlin.math.roundToInt

@Composable
internal fun M5Panel(
    settings: M5StyleSettings,
    acceptedConfiguration: M5SessionConfiguration,
    status: M5PreparationStatus?,
    transportRunning: Boolean,
    applying: Boolean,
    selectedVocalName: String?,
    measuredRegisters: Set<String>,
    measuringRegister: String?,
    voiceSections: List<ProjectVoiceSection>,
    onCalibrate: (String) -> Unit,
    onApply: (M5StyleSettings, List<ProjectVoiceSection>) -> Unit,
    onRetry: () -> Unit,
) {
    var draft by remember(settings) { mutableStateOf(settings) }
    var sectionDraft by remember(voiceSections) {
        mutableStateOf(voiceSections.map { VoiceSectionDraft.from(it) })
    }
    var advanced by remember { mutableStateOf(false) }
    var sectionError by remember { mutableStateOf<String?>(null) }
    val acoustics = draft.adaptiveAcoustics
    val tuner = acoustics.microTuner
    val tail = draft.keysTailReturn
    val roles = draft.keysRoles
    val voiceRegisters = listOf("chest" to "Грудной", "falsetto" to "Фальцет")
    CompositionLocalProvider(LocalContentColor provides StudioColors.TextPrimary) {
        Column(
            Modifier.fillMaxWidth().testTag("m5_panel"),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Text("Адаптивная акустика · M5", style = StudioText.Mono)
            Text(
                m5StatusText(settings, status, acceptedConfiguration),
                color = StudioColors.Selection,
                modifier = Modifier.testTag("m5_status"),
            )
            if (status?.state == com.daw.ui.studio.M5PreparationState.Failed ||
                status?.state == com.daw.ui.studio.M5PreparationState.ResourceLimited) {
                TextButton(onClick = onRetry, modifier = Modifier.testTag("m5_retry")) {
                    Text("Повторить подготовку")
                }
            }
            M5Switch("Запросить M5", acoustics.enabled, "m5_enabled") {
                draft = draft.copy(adaptiveAcoustics = acoustics.copy(enabled = it))
            }

            Text("MicroTuner · подстройка клавиш к вокалу", style = StudioText.Mono, color = StudioColors.TextPrimary)
            M5Switch("Подстройка клавишного баса", tuner.enabled, "m5_tuner_enabled") {
                draft = draft.copy(adaptiveAcoustics = acoustics.copy(microTuner = tuner.copy(enabled = it)))
            }
            M5Slider("Сила подстройки", "0 % = исходная высота клавиш; 100 % = полное следование вокалу.", tuner.followAmount01, 0f..1f, "m5_follow_amount", ::percent) {
                draft = draft.copy(adaptiveAcoustics = acoustics.copy(microTuner = tuner.copy(followAmount01 = it)))
            }
            Text("Профиль голоса · набор формант и полос для выбранного регистра", color = StudioColors.TextPrimary)
            val autoAvailable = voiceRegisters.all { (id, _) -> id in measuredRegisters }
            val requestedMode = if (settings.voiceProfile.mode == "auto") "Авто" else "Ручной"
            val effectiveMode = when (status?.effectiveVoiceMode) {
                M5VoiceMode.Manual -> "Ручной"
                M5VoiceMode.Auto -> "Авто"
                M5VoiceMode.Section -> "Секция"
                M5VoiceMode.Base, null -> "Базовый"
            }
            Text("Запрошен: $requestedMode · Действует: $effectiveMode", Modifier.testTag("m5_voice_mode"))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                FilterChip(
                    selected = draft.voiceProfile.mode == "manual",
                    onClick = { draft = draft.copy(voiceProfile = draft.voiceProfile.copy(mode = "manual")) },
                    label = { Text("Ручной") },
                )
                FilterChip(
                    selected = draft.voiceProfile.mode == "auto",
                    enabled = autoAvailable,
                    onClick = {
                        val profiles = draft.voiceProfile.profiles
                        val missing = voiceRegisters.filter { (id, _) -> profiles.none { it.id == id } }
                        draft = draft.copy(voiceProfile = draft.voiceProfile.copy(
                            mode = "auto",
                            profiles = profiles + missing.map { (id, label) -> VoiceProfile(id, label) },
                        ))
                    },
                    modifier = Modifier.testTag("m5_voice_auto"),
                    label = { Text("Авто") },
                )
            }
            val autoStatus = when {
                !autoAvailable -> "Авто недоступен: нужны действующие калибровки обоих регистров."
                settings.voiceProfile.mode != "auto" -> "Калибровки обоих регистров готовы."
                !acceptedConfiguration.enabled -> "Авто ожидает включения M5."
                settings.voiceProfile.profiles.size != voiceRegisters.size -> "Авто недоступен: отсутствует профиль регистра."
                status?.fallbackReason != null -> "Авто недоступен: действует базовый тракт."
                status?.voiceObservation == null -> "Авто ожидает подготовленного воспроизведения."
                else -> "Калибровки обоих регистров готовы."
            }
            Text(autoStatus, style = MaterialTheme.typography.bodySmall, modifier = Modifier.testTag("m5_voice_auto_status"))
            val voice = status?.voiceObservation
            fun registerLabel(register: M5VoiceRegister?) = when (register) {
                M5VoiceRegister.Chest -> "Грудной"
                M5VoiceRegister.Falsetto -> "Фальцет"
                M5VoiceRegister.Unknown, null -> "—"
            }
            Text(
                if (voice == null) "Регистр · —" else
                    "Регистр · ${registerLabel(voice.register)} · Фальцет ${percent(voice.balance)} · " +
                        "Достоверность высоты ${percent(voice.pitchConfidence)} · " +
                        "Достоверность регистра ${percent(voice.classifierConfidence)}",
                modifier = Modifier.testTag("m5_register_meter"),
            )
            if (voice != null) {
                val bands = if (voice.usingBaseBands) "базовые" else "профильные"
                Text("Профиль · ${registerLabel(voice.effectiveProfile)} · Полосы вокала: $bands",
                    modifier = Modifier.testTag("m5_effective_voice_profile"))
            }
            Row(Modifier.testTag("m5_voice_profile"), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                voiceRegisters.forEach { (id, label) ->
                    FilterChip(
                        selected = draft.voiceProfile.mode == "manual" && draft.voiceProfile.active == id,
                        onClick = {
                            val profiles = draft.voiceProfile.profiles
                            val selected = if (profiles.any { it.id == id }) profiles else profiles + VoiceProfile(id, label)
                            draft = draft.copy(voiceProfile = draft.voiceProfile.copy(
                                mode = "manual", active = id, profiles = selected,
                            ))
                        },
                        modifier = Modifier.heightIn(min = 48.dp),
                        label = { Text(label) },
                    )
                }
            }
            Text(
                selectedVocalName?.let { "Клип для калибровки: $it" }
                    ?: "Выберите вокальный клип на таймлайне для калибровки.",
                style = MaterialTheme.typography.bodySmall,
                modifier = Modifier.testTag("m5_calibration_source"),
            )
            voiceRegisters.forEach { (id, label) ->
                TextButton(
                    onClick = { onCalibrate(id) },
                    enabled = selectedVocalName != null && !transportRunning && !applying,
                    modifier = Modifier.testTag("m5_calibrate_$id"),
                ) {
                    val action = when {
                        id == measuringRegister -> "Измерение…"
                        id in measuredRegisters -> "Измерено · повторить"
                        else -> "Измерить"
                    }
                    Text("$label: $action")
                }
            }
            Text("Секции проекта · абсолютная шкала сэмплов", style = StudioText.Mono, color = StudioColors.TextPrimary)
            Text(
                "Ручная политика применяется только в указанных интервалах. Пустой список оставляет выбор профиля без секционного override.",
                style = MaterialTheme.typography.bodySmall,
            )
            sectionDraft.forEachIndexed { index, section ->
                Row(
                    Modifier.fillMaxWidth().testTag("m5_voice_section_$index"),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    OutlinedTextField(
                        value = section.startSample,
                        onValueChange = { value ->
                            sectionDraft = sectionDraft.updated(index) { it.copy(startSample = value) }
                            sectionError = null
                        },
                        label = { Text("Начало") },
                        singleLine = true,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                        modifier = Modifier.weight(1f).testTag("m5_voice_section_${index}_start"),
                    )
                    OutlinedTextField(
                        value = section.endSample,
                        onValueChange = { value ->
                            sectionDraft = sectionDraft.updated(index) { it.copy(endSample = value) }
                            sectionError = null
                        },
                        label = { Text("Конец") },
                        singleLine = true,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                        modifier = Modifier.weight(1f).testTag("m5_voice_section_${index}_end"),
                    )
                    FilterChip(
                        selected = section.profile == "chest",
                        onClick = {
                            sectionDraft = sectionDraft.updated(index) {
                                it.copy(profile = if (it.profile == "chest") "falsetto" else "chest")
                            }
                            sectionError = null
                        },
                        label = { Text(if (section.profile == "chest") "Грудной" else "Фальцет") },
                        modifier = Modifier.heightIn(min = 48.dp),
                    )
                    TextButton(
                        onClick = {
                            sectionDraft = sectionDraft.toMutableList().also { it.removeAt(index) }
                            sectionError = null
                        },
                        modifier = Modifier.testTag("m5_voice_section_${index}_remove"),
                    ) { Text("Удалить") }
                }
            }
            TextButton(
                onClick = {
                    val start = sectionDraft.lastOrNull()?.endSample?.toLongOrNull() ?: 0L
                    val end = (start + 48_000L).coerceAtLeast(start + 1L)
                    sectionDraft = sectionDraft + VoiceSectionDraft(start.toString(), end.toString(), "chest")
                    sectionError = null
                },
                enabled = sectionDraft.size < 128,
                modifier = Modifier.testTag("m5_voice_section_add"),
            ) { Text("Добавить секцию") }
            sectionError?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            M5Slider("Бас", "Защищает басовую ноту от приглушения голосом.", roles.bassProtect01, 0f..1f, "m5_bass", ::percent) {
                draft = draft.copy(keysRoles = roles.copy(bassProtect01 = it))
            }
            M5Slider("Рисунок", "Насколько арпеджио уступает место голосу.", roles.riffDuckDb / 6f, 0f..1f, "m5_riff", ::percent) {
                draft = draft.copy(keysRoles = roles.copy(riffDuckDb = it * 6f))
            }
            M5Slider("Хвост клавиш", "Насколько высота хвоста реверберации следует за голосом.", tail.followAmount01, 0f..1f, "m5_keys_tail", ::percent) {
                draft = draft.copy(keysTailReturn = tail.copy(followAmount01 = it))
            }
            TextButton(onClick = { advanced = !advanced }, modifier = Modifier.testTag("m5_advanced_toggle")) {
                Text(if (advanced) "Скрыть расширенные настройки" else "Расширенно")
            }
            if (advanced) {
                Column(Modifier.testTag("m5_advanced"), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    M5AdvancedSettings(draft) { draft = it }
                    M5Slider("Предел сдвига хвоста", "Максимальная подстройка высоты возврата.", tail.maxShiftCents, 0f..50f, "m5_keys_tail_max_shift", { "${decimal(it)} ¢" }) {
                        draft = draft.copy(keysTailReturn = tail.copy(maxShiftCents = it))
                    }
                    M5Slider("Удержание высоты хвоста", "Сколько хвост удерживает последнюю подстройку после потери вокальной опоры.", tail.holdMs.toFloat(), 100f..1500f, "m5_keys_tail_hold", { "${it.roundToInt()} мс" }) {
                        draft = draft.copy(keysTailReturn = tail.copy(holdMs = it.roundToInt()))
                    }
                    M5Slider("Уровень хвоста", "Громкость подготовленного возврата.", tail.returnLevelDb, -24f..0f, "m5_keys_tail_level", ::decibels) {
                        draft = draft.copy(keysTailReturn = tail.copy(returnLevelDb = it))
                    }
                }
                M5Switch("Запрос движку · подготовленный хвост клавиш", tail.enabled, "m5_keys_tail_enabled") {
                    draft = draft.copy(keysTailReturn = tail.copy(enabled = it))
                }
            }
            val parsedSections = sectionDraft.toProjectVoiceSections()
            val request = draft.sessionConfiguration().copy(voiceSections = parsedSections.orEmpty())
            val requestChanged = acceptedConfiguration != request
            val unsupportedGhost = !draft.supportsGhostActivation(draft.sessionConfiguration())
            val unsupportedTuner = !draft.supportsTunerActivation(draft.sessionConfiguration())
            if (unsupportedGhost) Text("Длительность Ghost Harmony меньше 150 мс. Значение сохранено; запрос M5 недоступен.")
            if (unsupportedTuner) Text("MicroTuner требует положительный slew и поддерживает только TrackGlobal JI.")
            if (transportRunning && requestChanged) Text("Остановите транспорт, чтобы изменить запрос M5.")
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(
                    onClick = {
                        val sections = sectionDraft.toProjectVoiceSections()
                        if (sections == null) {
                            sectionError = "Проверьте секции: начало >= 0, конец > начала, интервалы не пересекаются."
                        } else {
                            onApply(draft, sections)
                        }
                    },
                    enabled = !applying && !unsupportedGhost && !unsupportedTuner &&
                        parsedSections != null &&
                        (draft != settings || requestChanged) &&
                        !(transportRunning && requestChanged),
                    modifier = Modifier.testTag("m5_apply"),
                ) { Text(if (requestChanged) "Отправить запрос M5" else "Сохранить настройки M5") }
                if (draft != settings) TextButton(onClick = { draft = settings }) { Text("Отменить правки") }
            }
        }
    }
}

private data class VoiceSectionDraft(
    val startSample: String,
    val endSample: String,
    val profile: String,
) {
    companion object {
        fun from(section: ProjectVoiceSection) = VoiceSectionDraft(
            section.startSample.toString(), section.endSample.toString(), section.profile,
        )
    }
}

private fun List<VoiceSectionDraft>.updated(
    index: Int,
    change: (VoiceSectionDraft) -> VoiceSectionDraft,
): List<VoiceSectionDraft> = toMutableList().also { it[index] = change(it[index]) }

private fun List<VoiceSectionDraft>.toProjectVoiceSections(): List<ProjectVoiceSection>? = runCatching {
    map { draft ->
        ProjectVoiceSection(
            draft.startSample.toLongOrNull() ?: error("invalid start"),
            draft.endSample.toLongOrNull() ?: error("invalid end"),
            draft.profile,
        )
    }.also { it.toNativeVoiceSections() }
}.getOrNull()

@Composable
private fun M5AdvancedSettings(settings: M5StyleSettings, change: (M5StyleSettings) -> Unit) {
    val a = settings.adaptiveAcoustics
    fun edit(value: com.daw.ui.studio.AdaptiveAcoustics) = change(settings.copy(adaptiveAcoustics = value))
    M5Slider("Биения: Fusion ↔ Friction · 0 / 6 / 12 ¢", "0 ¢ = чистое слияние; 6–12 ¢ = заметные биения.", a.microTuner.fusionFrictionCents, 0f..12f, "m5_fusion_friction", { "${decimal(it)} ¢" }, snap = { value ->
        listOf(0f, 6f, 12f).firstOrNull { abs(it - value) < 0.35f } ?: value
    }) { edit(a.copy(microTuner = a.microTuner.copy(fusionFrictionCents = it))) }
    M5Switch("Резонанс · голос возбуждает ноты клавиш", a.sympatheticResonator.enabled, "m5_sympathetic") {
        edit(a.copy(sympatheticResonator = a.sympatheticResonator.copy(enabled = it)))
    }
    M5Slider("Глубина резонанса", "Уровень отклика клавиш на голос.", a.sympatheticResonator.wetGainDb, -24f..-12f, "m5_sympathetic_depth", ::decibels) {
        edit(a.copy(sympatheticResonator = a.sympatheticResonator.copy(wetGainDb = it)))
    }
    M5Switch("Дыхание · клавиши освобождают место голосу", a.breathGroove.enabled, "m5_breath_groove") {
        edit(a.copy(breathGroove = a.breathGroove.copy(enabled = it)))
    }
    M5Slider("Глубина дыхания", "Максимальное приглушение клавиш.", a.breathGroove.maxDuckDb, 0f..2.5f, "m5_breath_depth", ::decibels) {
        edit(a.copy(breathGroove = a.breathGroove.copy(maxDuckDb = it)))
    }
    M5Switch("Призрачная гармония · тихий второй голос", a.ghostHarmony.enabled, "m5_ghost_harmony") {
        edit(a.copy(ghostHarmony = a.ghostHarmony.copy(enabled = it)))
    }
    M5Slider("Уровень гармонии", "Громкость второго голоса.", a.ghostHarmony.levelDb, -30f..-24f, "m5_ghost_level", ::decibels) {
        edit(a.copy(ghostHarmony = a.ghostHarmony.copy(levelDb = it)))
    }
    M5Slider("Фильтр гармонии", "Верхняя граница частот второго голоса.", a.ghostHarmony.lpfHz, 2500f..4000f, "m5_ghost_lpf", { "${it.roundToInt()} Гц" }) {
        edit(a.copy(ghostHarmony = a.ghostHarmony.copy(lpfHz = it)))
    }
    val sustain = a.ghostHarmony.minSustainMs
    OutlinedTextField(
        value = if (sustain == 0) "" else sustain.toString(),
        onValueChange = { text ->
            val duration = if (text.isEmpty()) 0 else text.toIntOrNull()
            if (duration != null && duration >= 0) {
                edit(a.copy(ghostHarmony = a.ghostHarmony.copy(minSustainMs = duration)))
            }
        },
        label = { Text("Удержание Ghost Harmony, мс") },
        supportingText = { Text("Минимум $MIN_GHOST_SUSTAIN_MS мс") },
        isError = sustain < MIN_GHOST_SUSTAIN_MS,
        singleLine = true,
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
        modifier = Modifier.fillMaxWidth().testTag("m5_ghost_sustain"),
    )
    M5Switch("Чистый строй Ghost Harmony", a.ghostHarmony.justIntonation, "m5_ghost_ji") {
        edit(a.copy(ghostHarmony = a.ghostHarmony.copy(justIntonation = it)))
    }
    M5Switch("Разрешить сексты Ghost Harmony", a.ghostHarmony.allowSixths, "m5_ghost_sixths") {
        edit(a.copy(ghostHarmony = a.ghostHarmony.copy(allowSixths = it)))
    }
    M5Switch("Чистый строй MicroTuner · простые отношения частот", a.microTuner.justIntonation, "m5_just_intonation") {
        edit(a.copy(microTuner = a.microTuner.copy(justIntonation = it)))
    }
    M5Switch("Запрос движку · насыщение Glue (2×)", a.glue.enabled, "m5_glue_enabled") {
        edit(a.copy(glue = a.glue.copy(enabled = it)))
    }
    M5Slider("Насыщение · Drive", "Добавляет гармоники и уплотняет микс.", a.glue.driveDb, 0f..12f, "m5_glue_drive", ::decibels) {
        edit(a.copy(glue = a.glue.copy(driveDb = it)))
    }
    M5Slider("Насыщение · Mix", "Доля обработанного сигнала.", a.glue.mix, 0f..1f, "m5_glue_mix", ::percent) {
        edit(a.copy(glue = a.glue.copy(mix = it)))
    }
}

@Composable
private fun M5Slider(
    label: String,
    explanation: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    tag: String,
    format: (Float) -> String,
    snap: (Float) -> Float = { it },
    change: (Float) -> Unit,
) {
    Column {
        Text("$label · ${format(value)}", style = StudioText.Mono)
        Text(explanation, style = MaterialTheme.typography.bodySmall)
        var dragging by remember(value) { mutableStateOf<Float?>(null) }
        Slider(
            value = dragging ?: value,
            onValueChange = { dragging = it },
            onValueChangeFinished = { dragging?.let { change(snap(it)) }; dragging = null },
            valueRange = range,
            modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag(tag),
        )
    }
}

@Composable
private fun M5Switch(label: String, checked: Boolean, tag: String, change: (Boolean) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(label, Modifier.weight(1f))
        Switch(checked, change, Modifier.heightIn(min = 48.dp).testTag(tag))
    }
}

private fun percent(value: Float) = "${(value * 100).roundToInt()} %"
private fun decimal(value: Float) = String.format(Locale.ROOT, "%.1f", value)
private fun decibels(value: Float) = "${decimal(value)} dB"
