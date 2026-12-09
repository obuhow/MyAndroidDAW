# Spec 015 — M5 Deterministic Control & Analysis

> Этап: M5. Зависимости: Spec 014 (Smart Mixing Integration), M4 Go/No-Go ACCEPTED.
> Изолированный пакет `core-dsp`. Не изменяет существующие PitchTracker, FftAnalyzer,
> SignalPath, AudioEngine, OfflineMixdown, JNI, Kotlin, Gradle или CI.

## 1. Цель

Реализовать детерминированный оффлайн-анализ аудио и неизменяемую шкалу управления
(ModulationTimeline) для M5 Adaptive Acoustics. Контракт данных — `ModulationFrame`.

## 2. Область применения

### Входит
- Контракт `ModulationFrame` и `ActiveNote`.
- Детерминированный оффлайн-экстрактор признаков.
- Адаптер существующего `PitchTracker`.
- RMS, RMS dBFS, спектральный центроид, спектральная плоскость, HNR.
- Неизменяемая `ModulationTimeline`.
- Невладеющий sample-индексированный `TimelineReader`.
- Нейтральный fallback.
- Валидация ревизии.
- Детерминированная обработка отсутствующих данных.
- Unit-тесты, численные reference-тесты, RT-safety тесты.

### Не входит
MicroTuner, PDC, TimbralMirror, VoiceProfile, полифонический pitch, ActiveNote-экстракция,
bass-note detection, GhostHarmony, vibrato-rate, tempo, резонатор, изменения реверба,
Android-интеграция, native analysis worker, изменения схемы проекта, production
snapshot publication/reclamation, функциональность M6/M7.

Зарезервированные поля управления (vibratoRateHz, bpm, beatPhase, bassMidiNote,
activeNotes, keyRoot, scale) сохраняются нейтральными и невалидными; их значения
не синтезируются.

## 3. Контракт данных (`dsp::m5`)

Структуры фиксированного размера, trivially copyable, standard layout. Никаких
строк, векторов, указателей на владеющую память, shared_ptr, виртуальных методов
или динамически размерных членов в `ModulationFrame`.

`ActiveNote`: `midiNote`, нормализованная confidence/velocity, `startSample`, `endSample`
(project sample indices).

`ModulationFrame` содержит: `frameIndex` (int64), `revision` (uint64), `freqHz`,
`midiNote`, `centsDeviation`, `pitchConfidence`, `voiced`, `vocalEnvelope`,
`vocalRmsDb`, `spectralCentroidHz`, `spectralFlatness`, `hnrDb`, `vibratoRateHz`,
`bpm`, `beatPhase`, `bassMidiNote`, массив из 8 `ActiveNote`, `activeNoteCount`,
`keyRoot`, `scale` (Unknown/Major/Minor), `validFlags` (uint32).

Биты валидности: Envelope, Pitch, Spectral, HNR, Vibrato, ActiveNotes, Bass,
Tempo, Key. Бит валидности авторитетен; численный ноль сам по себе не означает
отсутствие данных.

Нейтральный кадр: freqHz=0; midiNote=-1; centsDeviation=0; pitchConfidence=0;
voiced=false; vocalEnvelope=0; vocalRmsDb=-120; spectralCentroidHz=0;
spectralFlatness=0; hnrDb=0; vibratoRateHz=0; bpm=120 (invalid); beatPhase=0;
bassMidiNote=-1; activeNoteCount=0; keyRoot=0 (invalid); scale=Unknown;
validFlags=0. Все числовые поля конечны.

Предоставляется constexpr-конструкция нейтрального кадра. Compile-time assertions
на trivial copyability и standard layout. Сырые байты структуры не сериализуются
как устойчивый файловый формат.

## 4. Вход и конфигурация анализа

Два выровненных моно PCM-потока: lead vocal (pitch/spectral/HNR) и aggregate
vocal (envelope/RMS). Вызывающий владеет обоими буферами на время синхронного
анализа. Допускается convenience-overload с одним потоком для обеих целей. Оба
потока описывают один и тот же project sample range. Отсутствующий lead vocal
допустим и делает pitch/spectral/HNR невалидными без подавления валидной
aggregate envelope. Автоматический выбор lead vocal не реализуется.

Конфигурация по умолчанию: Fs=48000, N=2048, H=512, алгоритм pitch=MPM,
minFreq=55, maxFreq=1760, порог confidence=0.7, порог тишины RMS=0.001.
Поддерживается только 48000 Hz; неподдерживаемые частоты дискретизации явно
отклоняются. N и H фиксированы в этой версии.

Санитизация входа: NaN/Inf заменяются на ноль в non-RT scratch-буфере; конечные
сэмплы сохраняются без нормализации/клиппирования; double-аккумуляторы где нужно.
Некорректная конфигурация даёт явную ошибку. Пустой вход валиден и даёт пустую
шкалу. Отклоняются несогласованные длины, отрицательные индексы и арифметическое
переполнение. Входной PCM не модифицируется.

## 5. Причинно-временная семантика

Все временные метки — project sample indices. Для project-aligned входа,
начинающегося с нуля: первый эффективный кадр t=N=2048; далее t=N+k*H, k>=0.
Окно анализа для кадра t: [t-N, t) (правый конец исключён). Кадр t не зависит
от PCM с индексом >= t. Частичные начальные окна и padded trailing кадры не
эмитятся. При L входных сэмплах: 0 если L<N, иначе 1+floor((L-N)/H).

T1 поддерживает полный project-aligned вход с нуля. Существующий PitchTracker
имеет другие frameIndex-семантики в offline/streaming; результаты явно
отображаются на эффективный end-exclusive timestamp окна анализа. Некаузальное
медианное сглаживание отключается. Поведение PitchTracker не изменяется.

## 6. Численное извлечение признаков

### 6.1 RMS и envelope (aggregate)
RMS = sqrt(sum(x[n]^2)/N); RMS_dBFS = 20*log10(max(RMS,1e-6));
vocalEnvelope = clamp(RMS,0,1). Double-аккумуляция. RMS dBFS не клэмпится к нулю.
Для точной тишины: envelope валиден, vocalEnvelope=0, vocalRmsDb=-120. Без
attack/release сглаживания.

### 6.2 Pitch (lead)
Reuse MPM PitchTracker. Валиден только если lead RMS>=0.001, tracker voiced,
частота конечна и в диапазоне, confidence конечен и >=0.7. Confidence
нормализуется в [0,1]. Конверсия в double: p=69+12*log2(f0/440);
midiNote=floor(p+0.5); centsDeviation=100*(p-midiNote). Ожидаемый residual
[-50,50). При невалидности: pitch invalid, voiced=false, freqHz=0, midiNote=-1,
centsDeviation=0, pitchConfidence=0. Без pitch hold/extrapolation.

### 6.3 Spectrum (lead)
Удаление среднего перед окном. Симметричное окно Ханна:
w[n]=0.5-0.5*cos(2*pi*n/(N-1)). N-точечный DFT. Используются положительные
бины k=1..N/2 (DC исключён). One-sided power: P[k]=2*|X[k]|^2/N^2; для
Найквиста множитель 2 опущен. f[k]=k*Fs/N. Центроид C=sum(f[k]P[k])/sum(P[k]).
Если знаменатель ноль/нечислен — spectral invalid. Плоскость:
F=exp(mean(log(max(P[k],1e-20))))/mean(max(P[k],1e-20)), natural log, double.
Клэмп [0,1]. Spectral валиден только при lead RMS>=0.001 и ненулевой не-DC
энергии. Pitch не требуется.

### 6.4 HNR (lead, только valid voiced pitch)
Pitch-synchronous normalized autocorrelation proxy. Mean-removed unwindowed окно.
tau=Fs/f0; l=floor(tau); alpha=tau-l. rho(j)=sum(y[n]y[n+j])/
sqrt(sum(y[n]^2)*sum(y[n+j]^2)) по n=0..N-j-1. Вычисляются rho(l), rho(l+1)
при валидных лагах. r=(1-alpha)*rho(l)+alpha*rho(l+1). Если r не конечен,
знаменатель невалиден или r<=0 — HNR invalid. rSafe=clamp(r,1e-6,1-1e-6);
HNR_dB=10*log10(rSafe/(1-rSafe)); клэмп [-60,60] dB. Double precision.

### 6.5 Независимая валидность
Тишина aggregate не инвалидирует валидный lead pitch. Невоiced broadband lead
может иметь валидные spectral при невалидных pitch/HNR. Отсутствующий lead не
инвалидирует aggregate envelope.

## 7. ModulationTimeline

Неизменяемая шкала: revision, algorithm version, sample rate, window size, hop size,
source length, contiguous fixed-size массив `ModulationFrame`. Конструкция и
аллокация строго non-RT. Валидация: согласованная ревизия, ожидаемое число кадров,
строго возрастающие timestamps, точный hop spacing, валидные sample bounds,
конечные поля, поддерживаемая конфигурация. Некорректные шкалы отклоняются.
Мутабельный доступ к frame storage после конструкции не экспонируется. Checked
arithmetic перед аллокацией. Консервативный бюджет хранения по умолчанию 64 MiB
для frame storage; при превышении — явная ошибка, без тихого усечения или
неограниченной аллокации. Допускается caller-provided меньший бюджет (тесты).
Размер `ModulationFrame` и байты на минуту анализа документируются.

Избегать дублирования полного project PCM во временных массивах; использовать
переиспользуемый window-sized scratch.

## 8. TimelineReader

Невладеющий reader по уже валидированной неизменяемой шкале. Владелец гарантирует
время жизни storage. Reader не приобретает/освобождает владение. Нет atomic
shared_ptr. Без аллокаций/деаллокаций/блокировок/ожидания/логирования/I/O/JNI/
системных вызовов. Операции noexcept. Для sample s: s<0, s<N, s>=sourceLength,
revision mismatch → neutral. Иначе кадр с наибольшим effective timestamp <= s.
index=floor((s-N)/H), checked bounds. O(1). Нет nearest-frame selection,
интерполяции, экстраполяции, stale-revision fallback. Валидный кадр с невалидным
pitch возвращается как есть. Поддержка произвольных seek без stateful scanning.
Предоставляется определение следующей control-frame boundary для будущей
DSP-интеграции (safe integer arithmetic). Пустая шкала/out-of-range → neutral и
индикация отсутствия применимого кадра.

T1 не реализует concurrent timeline replacement. Production publication/reclamation
требуют отдельного verified lifetime protocol в T7; невладеющий reader сам по себе
не решает concurrent publication.

## 9. Детерминизм и инвалидация

Шкала зависит от source PCM, project geometry, lead vocal assignment, mute/solo/gain,
analysis config, algorithm version. T1 получает revision от вызывающего.
Revision 0 зарезервирована для invalid/uninitialized. Вызывающий обязан выдать
новую revision при изменении любого релевантного источника/параметра. T1 не
генерирует project revision и не сохраняет кэш. Revision mismatch → neutral.

Для одинаковых входа, конфигурации и revision повторный анализ на одной сборке
даёт идентичные поля. Сырая память структур не сравнивается (padding). Reader
возвращает идентичные control fields для одного и того же project sample независимо
от block size, порядка чтения, предыдущего seek, числа предыдущих чтений и
задержки worker. Live и Offline в T7 должны использовать совместимые revisions и
эквивалентные source snapshots. Изолированные T1-тесты не дают права утверждать
production Live/Export parity.

## 10. Архитектурное отклонение от исходного latest-available SPSC дизайна

Исходная идея публикации «самого свежего» `ModulationFrame` через SPSC-очередь
заменена на неизменяемый snapshot (`ModulationTimeline`) с невладеющим
sample-индексированным reader. Это обеспечивает детерминированную привязку к
project sample index, O(1) lookup, отсутствие data race на payload и воспроизводимость.
SPSC остаётся транспортом кадров во время production (T7), но lifetime/reclamation
проектируются отдельно.

## 11. Тесты

GoogleTest, регистрация в CMake. Feature extractor numerical tests, timeline tests,
block-partition invariance, RT-safety. Численные пороги: RMS abs <=1e-6; RMS dBFS
abs <=1e-4 dB; MIDI/cents conversion <=1e-3 cents; pitch steady sine <=3 cents;
spectral centroid <=0.1 Hz; spectral flatness <=1e-5; HNR <=1e-3 dB против
независимой реализации заданного оценщика. Независимый slow direct DFT в тестах;
production FFT не используется для ожидаемых результатов. Шум с фиксированным seed.
Существующие тесты не ослабляются.

## 12. Файлы

Созданы:
`core-dsp/include/dsp/m5/M5Control.h`,
`core-dsp/include/dsp/m5/M5FeatureExtractor.h`,
`core-dsp/include/dsp/m5/ModulationTimeline.h`,
`core-dsp/src/m5/M5FeatureExtractor.cpp`,
`core-dsp/src/m5/ModulationTimeline.cpp`,
`core-dsp/tests/M5FeatureExtractorTest.cpp`,
`core-dsp/tests/ModulationTimelineTest.cpp`,
`core-dsp/tests/M5ControlRtSafetyTest.cpp`.

Изменён: `core-dsp/CMakeLists.txt`.

## 13. Ограничения реализации

- `core-dsp` не зависит от Android SDK/Oboe.
- Strict C++20, `-Wall -Wextra -Wpedantic -Werror`.
- В RT-пути (reader) нет new/malloc/контейнеров роста/мьютексов/I/O/JNI.
- ASan/UBSan/TSan прогоны (TSan недоступен в окружении из-за runtime).