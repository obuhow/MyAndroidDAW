#include "AudioEngine.h"
#include "JniValidation.h"

#include "dsp/FftAnalyzer.h"
#include "dsp/HandleRegistry.h"
#include "dsp/OfflineMixdown.h"
#include "dsp/PitchTracker.h"
#include "dsp/StylePresetTransaction.h"
#include "dsp/VoiceAnalyzer.h"
#include "dsp/WavFile.h"
#include "dsp/WavImporter.h"

#include <jni.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace daw::jni;
static_assert(static_cast<int>(dsp::InputSource::MonoIn1) == 0);
static_assert(static_cast<int>(dsp::InputSource::MonoIn2) == 1);
static_assert(static_cast<int>(dsp::InputSource::StereoIn12) == 2);

dsp::HandleRegistry<daw::AudioEngine> &engineRegistry() {
    static dsp::HandleRegistry<daw::AudioEngine> registry;
    return registry;
}

std::shared_ptr<daw::AudioEngine> fromHandle(jlong handle) noexcept try {
    return engineRegistry().acquire(static_cast<std::uint64_t>(handle));
} catch (...) {
    return {};
}

dsp::HandleRegistry<const daw::AudioEngine::ClipPayload> preparedClips;
dsp::HandleRegistry<const daw::AudioEngine::ExportStyle> exportStyles;
auto &m5ExportSnapshots() {
    static dsp::HandleRegistry<const dsp::M5ExportSnapshot, dsp::m5::M5MetadataAllocator<char>>
        snapshots(daw::AudioEngine::m5ExportAllocator());
    return snapshots;
}

struct ExportJob {
    explicit ExportJob(std::string path, bool m5) : outputPath(std::move(path)), requestedM5(m5) {}
    ~ExportJob() {
        if (rendered && !claimed) {
            std::error_code error;
            std::filesystem::remove(outputPath, error);
        }
    }
    const std::string outputPath;
    const bool requestedM5;
    std::atomic_bool cancelled{false};
    std::mutex mutex;
    std::string response;
    bool done = false;
    bool claimed = false;
    bool rendered = false;
};

std::string exportProcessingFields(const dsp::MixdownResult &result) {
    return "|" + std::to_string(static_cast<int>(result.requested)) + "|" +
           std::to_string(static_cast<int>(result.effective)) + "|" +
           std::to_string(static_cast<int>(result.fallbackReason)) + "|" +
           std::to_string(result.bundleIdentity.request) + "|" +
           std::to_string(result.bundleGeneration) + "|" +
           std::to_string(result.effectiveConfigurationIdentity) + "|" +
           (result.canSelectM4 ? "1" : "0");
}

struct ExportWorker {
    dsp::HandleRegistry<ExportJob> jobs;
    std::mutex mutex;
    std::weak_ptr<ExportJob> active;
    std::condition_variable wake;
    std::function<void()> pending;
    bool stopping = false;
    std::thread thread{[this] {
        for (;;) {
            std::function<void()> work;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || bool(pending); });
                if (stopping)
                    return;
                work = std::move(pending);
                pending = nullptr;
            }
            work();
        }
    }};
    ~ExportWorker() {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
            if (const auto job = active.lock())
                job->cancelled.store(true, std::memory_order_relaxed);
        }
        wake.notify_one();
        thread.join();
    }
};

ExportWorker &exportWorker() {
    static ExportWorker worker;
    return worker;
}

std::string copyString(JNIEnv *env, jstring value) {
    if (value == nullptr || env->ExceptionCheck())
        return {};
    const char *utf = env->GetStringUTFChars(value, nullptr);
    if (utf == nullptr)
        return {};
    const auto release = [env, value](const char *chars) {
        env->ReleaseStringUTFChars(value, chars);
    };
    const std::unique_ptr<const char, decltype(release)> owned(utf, release);
    return env->ExceptionCheck() ? std::string{} : std::string(utf);
}

template <typename Array> jsize arrayLength(JNIEnv *env, Array array) {
    if (env->ExceptionCheck())
        return -1;
    if (!array)
        return -1;
    const auto length = env->GetArrayLength(array);
    return env->ExceptionCheck() ? -1 : length;
}

void reportNativeFailure(JNIEnv *env) noexcept {
    if (env->ExceptionCheck())
        return;
    if (const auto type = env->FindClass("java/lang/IllegalStateException")) {
        env->ThrowNew(type, "Native audio command failed");
        env->DeleteLocalRef(type);
    }
}

jfloatArray floatArray(JNIEnv *env, std::span<const jfloat> values) {
    if (env->ExceptionCheck() || values.size() > static_cast<std::size_t>(INT32_MAX))
        return nullptr;
    const auto count = static_cast<jsize>(values.size());
    const auto array = env->NewFloatArray(count);
    if (array == nullptr || env->ExceptionCheck())
        return nullptr;
    if (!values.empty())
        env->SetFloatArrayRegion(array, 0, count, values.data());
    return env->ExceptionCheck() ? nullptr : array;
}

// Compact JSON number formatting for the voice-analysis document.
std::string jsonNumber(double value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", value);
    return std::string(buf);
}

// Spec 014: serialises the voice analysis for the Kotlin side.
std::string voiceAnalysisJson(const dsp::VoiceAnalysis &analysis, std::int32_t sampleRate) {
    std::string out = "{";
    out += "\"sampleRate\":" + jsonNumber(sampleRate);
    out += ",\"formants\":[";
    for (std::size_t i = 0; i < analysis.formants.size(); ++i) {
        if (i > 0) {
            out += ",";
        }
        out += "{\"hz\":" + jsonNumber(analysis.formants[i].first) +
               ",\"db\":" + jsonNumber(analysis.formants[i].second) + "}";
    }
    out += "],\"zones\":{";
    out += "\"boom\":" + std::string(analysis.boom ? "true" : "false");
    out += ",\"resonance\":" + std::string(analysis.resonance ? "true" : "false");
    out += ",\"sibilance\":" + std::string(analysis.sibilance ? "true" : "false");
    out += "},\"dynamicBands\":[";
    for (std::size_t i = 0; i < analysis.dynamicBands.size(); ++i) {
        const auto &b = analysis.dynamicBands[i];
        if (i > 0) {
            out += ",";
        }
        out += "{\"frequencyHz\":" + jsonNumber(b.frequencyHz) + ",\"q\":" + jsonNumber(b.q) +
               ",\"thresholdDb\":" + jsonNumber(b.thresholdDb) +
               ",\"ratio\":" + jsonNumber(b.ratio) + ",\"attackMs\":" + jsonNumber(b.attackMs) +
               ",\"releaseMs\":" + jsonNumber(b.releaseMs) +
               ",\"depthDb\":" + jsonNumber(b.depthDb) + "}";
    }
    out += "],\"staticCarveBands\":[";
    for (std::size_t i = 0; i < analysis.staticCarveBands.size(); ++i) {
        const auto &b = analysis.staticCarveBands[i];
        if (i > 0) {
            out += ",";
        }
        out += "{\"frequencyHz\":" + jsonNumber(b.frequencyHz) +
               ",\"gainDb\":" + jsonNumber(b.gainDb) + ",\"q\":" + jsonNumber(b.q) + "}";
    }
    out += "],\"sidechainBands\":[";
    for (std::size_t i = 0; i < analysis.sidechainBands.size(); ++i) {
        const auto &b = analysis.sidechainBands[i];
        if (i > 0) {
            out += ",";
        }
        out += "{\"frequencyHz\":" + jsonNumber(b.frequencyHz) + ",\"q\":" + jsonNumber(b.q) +
               ",\"thresholdDb\":" + jsonNumber(b.thresholdDb) +
               ",\"ratio\":" + jsonNumber(b.ratio) + ",\"attackMs\":" + jsonNumber(b.attackMs) +
               ",\"releaseMs\":" + jsonNumber(b.releaseMs) +
               ",\"maxReductionDb\":" + jsonNumber(b.maxReductionDb) + "}";
    }
    out += "]}";
    return out;
}
} // namespace

// --- Spec 013: reference tone + clip pitch analysis ----------------------------
extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativePlayReferenceTone(
    JNIEnv *, jobject, jlong handle, jfloat freqHz, jint durationMs) {
    if (!allFinite(freqHz))
        return;
    if (auto engine = fromHandle(handle)) {
        engine->playReferenceTone(freqHz, durationMs);
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeAnalyzeClipPitch(JNIEnv *env, jobject, jstring wavPath,
                                                            jlong trimStartFrames,
                                                            jlong lengthFrames, jint algo) try {
    if (wavPath == nullptr || !validGeometry(0, trimStartFrames, lengthFrames) ||
        (algo != 0 && algo != 1))
        return nullptr;
    const std::string path = copyString(env, wavPath);
    if (path.empty())
        return nullptr;

    dsp::WavReader reader;
    if (!reader.open(path))
        return nullptr;
    const std::uint32_t sr = reader.sampleRate();
    const std::uint16_t ch = reader.channels();
    const std::size_t total = reader.totalFrames();
    if (!validWavRate(sr, 1) || sr > std::numeric_limits<std::int32_t>::max() || total == 0 ||
        (ch != 1 && ch != 2) || total > std::vector<float>().max_size() / ch) {
        reader.close();
        return nullptr;
    }
    // read whole file into mono float buffer
    std::vector<float> interleaved(total * ch);
    std::size_t read = reader.readFrames(interleaved.data(), total);
    reader.close();
    if (read != total)
        return nullptr;

    std::vector<float> mono(total);
    if (ch == 1) {
        for (std::size_t i = 0; i < total; ++i)
            mono[i] = interleaved[i];
    } else {
        for (std::size_t i = 0; i < total; ++i) {
            mono[i] = 0.5f * (interleaved[i * ch] + interleaved[i * ch + 1]);
        }
    }

    // slice
    if (static_cast<std::uint64_t>(trimStartFrames) >= total)
        return nullptr;
    const auto start = static_cast<std::size_t>(trimStartFrames);
    const auto available = total - start;
    const auto len = lengthFrames == 0 || static_cast<std::uint64_t>(lengthFrames) > available
                         ? available
                         : static_cast<std::size_t>(lengthFrames);

    dsp::PitchTracker::Config cfg;
    cfg.sampleRate = static_cast<std::int32_t>(sr);
    cfg.algo = (algo == 0) ? dsp::PitchTracker::Algorithm::YIN : dsp::PitchTracker::Algorithm::MPM;
    dsp::PitchTracker pt(cfg);
    std::vector<dsp::PitchTracker::Result> results = pt.processOffline(mono.data() + start, len);

    // pack: [sampleRate, hopSize, count, (frameIndex, voiced, freq, midi, cents, conf)*count]
    const std::size_t count = results.size();
    if (count > (std::numeric_limits<jsize>::max() - 3U) / 6U)
        return nullptr;
    const std::size_t totalFloats = 3 + count * 6;
    std::vector<float> packed(totalFloats);
    packed[0] = static_cast<float>(sr);
    packed[1] = static_cast<float>(cfg.hopSize);
    packed[2] = static_cast<float>(count);
    std::size_t idx = 3;
    for (const auto &r : results) {
        packed[idx++] = static_cast<float>(r.frameIndex);
        packed[idx++] = r.voiced ? 1.0f : 0.0f;
        packed[idx++] = r.freqHz;
        packed[idx++] = static_cast<float>(r.midiNote);
        packed[idx++] = r.centsDeviation;
        packed[idx++] = r.confidence;
    }
    return floatArray(env, packed);
} catch (...) {
    return nullptr;
}

// Spec 014: offline vocal analysis. The clip is read, mixed down to mono and analysed
// with the core-dsp voice analyser (LTAS + formants + problem zones). The result is
// returned as a JSON document; the call runs on a worker thread, never in the callback.
extern "C" JNIEXPORT jstring JNICALL Java_com_daw_audio_AudioEngineBridge_nativeAnalyzeVoice(
    JNIEnv *env, jobject, jstring wavPath, jlong trimStartFrames, jlong lengthFrames) try {
    if (wavPath == nullptr || !validGeometry(0, trimStartFrames, lengthFrames))
        return nullptr;
    const std::string path = copyString(env, wavPath);
    if (path.empty())
        return nullptr;

    dsp::WavReader reader;
    if (!reader.open(path))
        return nullptr;
    const std::uint32_t sr = reader.sampleRate();
    const std::uint16_t ch = reader.channels();
    const std::size_t total = reader.totalFrames();
    if (!validWavRate(sr, 1) || sr > std::numeric_limits<std::int32_t>::max() || total == 0 ||
        (ch != 1 && ch != 2) || total > std::vector<float>().max_size() / ch) {
        reader.close();
        return nullptr;
    }
    std::vector<float> interleaved(total * ch);
    const std::size_t read = reader.readFrames(interleaved.data(), total);
    reader.close();
    if (read != total)
        return nullptr;

    std::vector<float> mono(total);
    if (ch == 1) {
        for (std::size_t i = 0; i < total; ++i)
            mono[i] = interleaved[i];
    } else {
        for (std::size_t i = 0; i < total; ++i) {
            mono[i] = 0.5f * (interleaved[i * ch] + interleaved[i * ch + 1]);
        }
    }

    if (static_cast<std::uint64_t>(trimStartFrames) >= total)
        return nullptr;
    const auto start = static_cast<std::size_t>(trimStartFrames);
    const auto available = total - start;
    const auto len = lengthFrames == 0 || static_cast<std::uint64_t>(lengthFrames) > available
                         ? available
                         : static_cast<std::size_t>(lengthFrames);

    dsp::VoiceAnalyzer analyzer(static_cast<double>(sr));
    const dsp::VoiceAnalysis analysis =
        analyzer.analyze(mono.data() + start, static_cast<std::size_t>(len));

    const std::string json = voiceAnalysisJson(analysis, static_cast<std::int32_t>(sr));
    return env->NewStringUTF(json.c_str());
} catch (...) {
    return nullptr;
}

extern "C" JNIEXPORT jlong JNICALL Java_com_daw_audio_AudioEngineBridge_nativeCreate(JNIEnv *,
                                                                                     jobject) {
    try {
        auto engine = std::make_unique<daw::AudioEngine>();
        return static_cast<jlong>(
            engineRegistry().insert(std::shared_ptr<daw::AudioEngine>(std::move(engine))));
    } catch (...) {
        return 0;
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeDestroy(JNIEnv *, jobject, jlong handle) try {
    if (const auto engine = fromHandle(handle))
        engine->closeM5ProjectContext();
    engineRegistry().erase(static_cast<std::uint64_t>(handle));
} catch (...) {
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeBeginM5ResourceUpdate(JNIEnv *, jobject, jlong handle,
                                                                 jboolean preserveBackings) try {
    if (const auto engine = fromHandle(handle)) {
        engine->beginM5ResourceUpdate(preserveBackings == JNI_TRUE);
        return JNI_TRUE;
    }
    return JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeFinishM5ResourceUpdate(
    JNIEnv *, jobject, jlong handle, jboolean coherent, jboolean replacedProject) try {
    if (const auto engine = fromHandle(handle))
        engine->finishM5ResourceUpdate(coherent == JNI_TRUE, replacedProject == JNI_TRUE);
} catch (...) {
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativePublishM5ProjectContext(JNIEnv *env, jobject,
                                                                   jlong handle, jstring projectId,
                                                                   jlong sessionGeneration) try {
    if (sessionGeneration <= 0 || projectId == nullptr || env->GetStringLength(projectId) > 128)
        return JNI_FALSE;
    if (const auto engine = fromHandle(handle))
        return engine->publishM5ProjectContext(copyString(env, projectId),
                                               static_cast<std::uint64_t>(sessionGeneration))
                   ? JNI_TRUE
                   : JNI_FALSE;
    return JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeM5ConfigurationRevisions(JNIEnv *env, jobject,
                                                                    jlong handle) try {
    const auto engine = fromHandle(handle);
    const auto context =
        engine ? engine->m5ProjectContext(/*forConfiguration=*/true) : std::nullopt;
    if (!context)
        return nullptr;
    const jlong values[]{static_cast<jlong>(context->engineEpoch),
                         static_cast<jlong>(context->sourceRevision),
                         static_cast<jlong>(context->settingsRevision)};
    auto result = env->NewLongArray(static_cast<jsize>(std::size(values)));
    if (result != nullptr)
        env->SetLongArrayRegion(result, 0, static_cast<jsize>(std::size(values)), values);
    return result;
} catch (...) {
    return nullptr;
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeMeasureM5VoiceRegister(
    JNIEnv *env, jobject, jlong handle, jstring projectId, jlong generation, jlong epoch,
    jlong sourceRevision, jlong settingsRevision, jint trackIndex, jlong clipId, jint profile) try {
    using dsp::m5::VoiceProfileIdentity;
    if (projectId == nullptr || env->GetStringLength(projectId) > 128 || generation <= 0 ||
        epoch <= 0 || sourceRevision <= 0 || settingsRevision <= 0 ||
        (profile != 1 && profile != 2))
        return nullptr;
    const auto engine = fromHandle(handle);
    const auto context = engine ? engine->m5ProjectContext() : std::nullopt;
    if (!context || context->projectId != copyString(env, projectId) ||
        context->sessionGeneration != static_cast<std::uint64_t>(generation) ||
        context->engineEpoch != static_cast<std::uint64_t>(epoch) ||
        context->sourceRevision != static_cast<std::uint64_t>(sourceRevision) ||
        context->settingsRevision != static_cast<std::uint64_t>(settingsRevision))
        return nullptr;

    std::uint64_t fingerprint = 0;
    const auto measured = engine->calibrateM5VoiceClip(
        *context, trackIndex, clipId,
        profile == 1 ? VoiceProfileIdentity::Chest : VoiceProfileIdentity::Falsetto, &fingerprint);
    if (!measured.ok)
        return nullptr;

    // Fingerprint, IEEE-754 bits for medians and scales, then measured eligibility.
    constexpr auto features = std::tuple_size_v<decltype(measured.profile.mu)>;
    std::array<jlong, 3 + 2 * features> values{};
    values[0] = std::bit_cast<jlong>(fingerprint);
    for (std::size_t index = 0; index < features; ++index) {
        values[1 + index] = std::bit_cast<jlong>(measured.profile.mu[index]);
        values[1 + features + index] = std::bit_cast<jlong>(measured.profile.sigma[index]);
    }
    values[1 + 2 * features] = static_cast<jlong>(measured.diagnostics.eligibleFrames);
    values[2 + 2 * features] = measured.diagnostics.eligibleSpanSamples;
    constexpr auto count = static_cast<jsize>(values.size());
    auto result = env->NewLongArray(count);
    if (result != nullptr)
        env->SetLongArrayRegion(result, 0, count, values.data());
    return result;
} catch (...) {
    return nullptr;
}

extern "C" JNIEXPORT jint JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetM5Configuration(
    JNIEnv *env, jobject, jlong handle, jstring projectId, jlong generation, jlong epoch,
    jlong sourceRevision, jlong settingsRevision, jint wireVersion, jint algorithmVersion,
    jint cacheVersion, jboolean enabled, jboolean keysTailEnabled, jfloat keysTailFollow,
    jfloat keysTailMaxShift, jint keysTailHoldMs, jfloat keysTailLevelDb, jboolean glueEnabled,
    jfloat glueDrive, jfloat glueBias, jfloat glueMix, jboolean glueOversample,
    jboolean breathEnabled, jfloat breathMaxDuck, jboolean breathBellows, jfloat tremoloDepth,
    jint tremoloDivision, jint tremoloPhase, jfloat microDetuneMs, jboolean ghostEnabled,
    jfloat ghostLevel, jfloat ghostLpf, jint ghostSustain, jboolean ghostJi, jboolean ghostSixths,
    jint ghostIntervalMask, jfloat tunerFollow, jfloat tunerFusion, jfloat tunerMaxShift,
    jfloat tunerSlew, jboolean tunerJi, jboolean tunerNoteEvent, jboolean keysRolesEnabled,
    jfloat bassProtection01, jfloat riffMaxCutDb, jfloat riffDuckDb, jfloatArray dynamic,
    jfloatArray unmask, jfloatArray reverb, jboolean dynamicEnabled, jboolean unmaskEnabled,
    jint unmaskMode, jboolean reverbEnabled, jint bypass, jfloat intensity, jboolean validateOnly,
    jlongArray acknowledgement, jint trackMask, jlongArray preparedLanes, jstring nextProject,
    jlong nextGeneration, jfloatArray trackMix, jdoubleArray masterMix, jint voiceProfileMask,
    jint voiceProfileActive, jint voiceProfileMode, jfloatArray chestVocal, jfloatArray chestKeys,
    jfloatArray falsettoVocal, jfloatArray falsettoKeys, jlongArray voiceSections,
    jlongArray voiceCalibration) try {
    using Engine = daw::AudioEngine;
    const auto invalid = static_cast<jint>(Engine::M5ConfigurationResult::Invalid);
    const auto engine = fromHandle(handle);
    if (!engine || !projectId || env->GetStringLength(projectId) > 128 || generation <= 0 ||
        epoch <= 0 || sourceRevision <= 0 || settingsRevision <= 0 || !acknowledgement ||
        env->GetArrayLength(acknowledgement) != 7 || bypass < -1 || bypass > 1)
        return invalid;
    const auto validBoolean = [](jboolean value) {
        return value == JNI_TRUE || value == JNI_FALSE;
    };
    for (auto value : {enabled, keysTailEnabled, glueEnabled, glueOversample, breathEnabled,
                       breathBellows, ghostEnabled, ghostJi, ghostSixths, tunerJi, tunerNoteEvent,
                       dynamicEnabled, unmaskEnabled, reverbEnabled, validateOnly})
        if (!validBoolean(value))
            return invalid;

    const auto id = copyString(env, projectId);
    Engine::M5ConfigurationRequest request{
        .projectId = id,
        .sessionGeneration = static_cast<std::uint64_t>(generation),
        .engineEpoch = static_cast<std::uint64_t>(epoch),
        .sourceRevision = static_cast<std::uint64_t>(sourceRevision),
        .expectedSettingsRevision = static_cast<std::uint64_t>(settingsRevision),
        .wireVersion = static_cast<std::uint32_t>(wireVersion),
        .algorithmVersion = static_cast<std::uint32_t>(algorithmVersion),
        .cacheVersion = static_cast<std::uint32_t>(cacheVersion),
        .enabled = enabled == JNI_TRUE,
        .keysTailEnabled = keysTailEnabled == JNI_TRUE,
        .glue = {.enabled = glueEnabled == JNI_TRUE,
                 .driveDb = glueDrive,
                 .bias = glueBias,
                 .mix = glueMix,
                 .oversampling = glueOversample == JNI_TRUE ? 2 : 1},
        .breath = {.enabled = breathEnabled == JNI_TRUE,
                   .maxDuckDb = breathMaxDuck,
                   .bellowsPolarity = breathBellows == JNI_TRUE},
        .tremolo = {.enabled = breathEnabled == JNI_TRUE,
                    .depth = tremoloDepth,
                    .division = tremoloDivision,
                    .stereoPhaseDeg = static_cast<double>(tremoloPhase)},
        .microDetune = {.enabled = breathEnabled == JNI_TRUE,
                        .amplitudeMs = microDetuneMs,
                        .stereoPhaseDeg = static_cast<double>(tremoloPhase)},
        .ghostSelector = {.allowSixths = ghostSixths == JNI_TRUE,
                          .justIntonation = ghostJi == JNI_TRUE,
                          .minSustainMs = ghostSustain,
                          .intervalMask = ghostIntervalMask},
        .ghost = {.levelDb = ghostLevel, .enabled = ghostEnabled == JNI_TRUE, .lpfHz = ghostLpf},
        .tuner = {.slewCentsPerSec = tunerSlew,
                  .followAmount01 = tunerFollow,
                  .fusionFrictionCents = tunerFusion,
                  .maxShiftCents = tunerMaxShift,
                  .justIntonation = tunerJi == JNI_TRUE,
                  .jiScope = tunerNoteEvent == JNI_TRUE
                                 ? dsp::m5::MicroTunerConfig::JiScope::NoteEvent
                                 : dsp::m5::MicroTunerConfig::JiScope::TrackGlobal,
                  .applyAuthoredCommand = true},
        .keysTail = {.followAmount01 = keysTailFollow,
                     .maxShiftCents = keysTailMaxShift,
                     .returnLevelDb = keysTailLevelDb,
                     .holdMs = static_cast<float>(keysTailHoldMs)},
        .keysRolesEnabled = keysRolesEnabled == JNI_TRUE,
        .bassProtection01 = bassProtection01,
        .riffMaxCutDb = riffMaxCutDb,
        .riffDuckDb = riffDuckDb,
        .bypass = bypass == -1 ? std::nullopt : std::optional{bypass == 1},
        .intensity = intensity,
    };
    std::array<float, dsp::DynamicBiquadEQ::kMaxBands * 8> dynamicValues{};
    request.voiceProfiles.presentMask = voiceProfileMask;
    request.voiceProfiles.active = voiceProfileActive;
    request.voiceProfiles.mode = voiceProfileMode;
    if (!voiceSections)
        return invalid;
    const auto sectionWords = env->GetArrayLength(voiceSections);
    constexpr auto maxSections = dsp::m5::VoiceProfileProjectionConfig::kMaxSections;
    if (sectionWords % 3 != 0 || sectionWords / 3 > static_cast<jsize>(maxSections))
        return invalid;
    std::array<jlong, maxSections * 3> sectionValues{};
    env->GetLongArrayRegion(voiceSections, 0, sectionWords, sectionValues.data());
    if (env->ExceptionCheck())
        return invalid;
    request.voiceProfiles.sectionCount = static_cast<std::size_t>(sectionWords / 3);
    for (std::size_t i = 0; i < request.voiceProfiles.sectionCount; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            request.voiceProfiles.sections[i][j] = sectionValues[3 * i + j];
    if (voiceCalibration) {
        // Header: required profile mask. Each record: profile, track, clip, trim,
        // length, fingerprint, eligible count/span, then four medians and scales.
        constexpr jsize fields = 16;
        const auto size = env->GetArrayLength(voiceCalibration);
        if (size < 1 || (size - 1) % fields != 0 || size > 1 + 2 * fields)
            return invalid;
        std::array<jlong, 1 + 2 * fields> words{};
        env->GetLongArrayRegion(voiceCalibration, 0, size, words.data());
        if (env->ExceptionCheck() || words[0] < 0 || words[0] > 3)
            return invalid;
        request.requiredVoiceCalibrationMask = static_cast<std::uint32_t>(words[0]);
        auto &inputs = request.voiceCalibration.emplace();
        for (jsize i = 1; i < size; i += fields) {
            const auto *v = words.data() + i;
            if (v[0] < 1 || v[0] > 2 || v[1] < 0 || v[1] >= static_cast<jlong>(dsp::kMaxTracks) ||
                inputs[v[0] - 1])
                return invalid;
            auto &input =
                inputs[v[0] - 1].emplace(static_cast<std::int32_t>(v[1]), v[2], v[3], v[4],
                                         std::bit_cast<std::uint64_t>(v[5]), v[6], v[7]);
            for (std::size_t feature = 0; feature < input.medians.size(); ++feature) {
                input.medians[feature] = std::bit_cast<double>(v[8 + feature]);
                input.scales[feature] = std::bit_cast<double>(v[12 + feature]);
            }
        }
    }
    const std::array<jfloatArray, 2> profileVocal{chestVocal, falsettoVocal};
    const std::array<jfloatArray, 2> profileKeys{chestKeys, falsettoKeys};
    for (std::size_t i = 0; i < 2; ++i) {
        if (!profileVocal[i] || !profileKeys[i])
            return invalid;
        const auto nv = env->GetArrayLength(profileVocal[i]);
        const auto nk = env->GetArrayLength(profileKeys[i]);
        if (!dsp::isStylePresetPayloadShapeValid(nv, nk, 11))
            return invalid;
        request.voiceProfiles.vocalSizes[i] = static_cast<std::size_t>(nv);
        request.voiceProfiles.keysSizes[i] = static_cast<std::size_t>(nk);
        env->GetFloatArrayRegion(profileVocal[i], 0, nv, request.voiceProfiles.vocal[i].data());
        env->GetFloatArrayRegion(profileKeys[i], 0, nk, request.voiceProfiles.keys[i].data());
        if (env->ExceptionCheck())
            return invalid;
    }
    std::array<float, dsp::SidechainUnmasker::kMaxBands * 8> unmaskValues{};
    std::array<float, 11> reverbValues{};
    if (dynamic || unmask || reverb) {
        if (!dynamic || !unmask || !reverb)
            return invalid;
        const auto nd = env->GetArrayLength(dynamic);
        const auto nu = env->GetArrayLength(unmask);
        const auto nr = env->GetArrayLength(reverb);
        if (!dsp::isStylePresetPayloadShapeValid(nd, nu, nr))
            return invalid;
        env->GetFloatArrayRegion(dynamic, 0, nd, dynamicValues.data());
        env->GetFloatArrayRegion(unmask, 0, nu, unmaskValues.data());
        env->GetFloatArrayRegion(reverb, 0, nr, reverbValues.data());
        request.style =
            Engine::M4StyleRequest{std::span(dynamicValues).first(static_cast<std::size_t>(nd)),
                                   std::span(unmaskValues).first(static_cast<std::size_t>(nu)),
                                   reverbValues,
                                   dynamicEnabled == JNI_TRUE,
                                   unmaskEnabled == JNI_TRUE,
                                   unmaskMode,
                                   reverbEnabled == JNI_TRUE};
    }
    if (env->ExceptionCheck())
        return invalid;
    std::vector<Engine::PreparedLaneClip> clips;
    std::array<Engine::ProjectTrackMix, dsp::kMaxTracks> strips{};
    std::optional<Engine::M5TimelineUpdate> timeline;
    if (trackMask >= 0) {
        constexpr jsize fields = 6;
        if (nextGeneration < 0 || (nextProject && env->GetStringLength(nextProject) > 128))
            return invalid;
        constexpr jsize stripFields = 15;
        constexpr jsize masterFields = 12;
        if (!trackMix || !masterMix || env->GetArrayLength(masterMix) != masterFields)
            return invalid;
        const auto stripSize = env->GetArrayLength(trackMix);
        std::array<jfloat, dsp::kMaxTracks * stripFields> stripValues{};
        std::array<jdouble, masterFields> master{};
        if (stripSize % stripFields != 0 || stripSize > std::ssize(stripValues))
            return invalid;
        env->GetFloatArrayRegion(trackMix, 0, stripSize, stripValues.data());
        env->GetDoubleArrayRegion(masterMix, 0, masterFields, master.data());
        const auto boolean = [](double value) { return value == 0 || value == 1; };
        const auto integer = [](double value, int min, int max) {
            return value >= min && value <= max && std::trunc(value) == value;
        };
        if (env->ExceptionCheck() ||
            !std::ranges::all_of(master,
                                 [](double v) {
                                     return std::isfinite(v) &&
                                            std::isfinite(static_cast<float>(v));
                                 }) ||
            !integer(master[1], 1, 16) || !integer(master[2], 1, 16) || !boolean(master[4]) ||
            !boolean(master[7]))
            return invalid;
        for (jsize i = 0; i < stripSize; i += stripFields) {
            const auto *v = stripValues.data() + i;
            if (!integer(v[0], 0, dsp::kMaxTracks - 1) || !integer(v[5], 0, 6) ||
                !integer(v[6], 0, 1) || !boolean(v[3]) || !boolean(v[4]) || !boolean(v[8]) ||
                !boolean(v[9]))
                return invalid;
            strips[i / stripFields] = {static_cast<std::size_t>(v[0]),
                                       {v[1], v[2], v[3] == 1, v[4] == 1},
                                       static_cast<dsp::TrackRole>(v[5]),
                                       v[7],
                                       {v[8] == 1, v[9] == 1, v[10], v[11], v[12], v[13], v[14]},
                                       static_cast<dsp::M5KeysRole>(static_cast<int>(v[6]))};
        }
        const Engine::ProjectMasterMix mix{
            master[0],
            {static_cast<std::uint32_t>(master[1]), static_cast<std::uint32_t>(master[2])},
            static_cast<float>(master[3]),
            {master[4] == 1, static_cast<float>(master[5]), static_cast<float>(master[6])},
            {master[7] == 1, static_cast<float>(master[8]), static_cast<float>(master[9]),
             static_cast<float>(master[10]), static_cast<float>(master[11])}};
        if (preparedLanes) {
            const auto size = env->GetArrayLength(preparedLanes);
            if (size % fields != 0 ||
                size / fields > static_cast<jsize>(dsp::kMaxTracks * Engine::kMaxClipsPerTrack))
                return invalid;
            std::vector<jlong> entries(static_cast<std::size_t>(size));
            env->GetLongArrayRegion(preparedLanes, 0, size, entries.data());
            if (env->ExceptionCheck())
                return invalid;
            clips.reserve(static_cast<std::size_t>(size / fields));
            for (jsize i = 0; i < size; i += fields) {
                const auto track = entries[i + 1];
                const auto id = entries[i + 2];
                const auto start = entries[i + 3], trim = entries[i + 4], length = entries[i + 5];
                auto clip = preparedClips.acquire(static_cast<std::uint64_t>(entries[i]));
                if (!clip || track < 0 || track >= static_cast<jlong>(dsp::kMaxTracks) || id < 0 ||
                    !validGeometry(start, trim, length))
                    return invalid;
                clips.push_back(
                    {static_cast<std::size_t>(track), id, start, trim, length, std::move(clip)});
            }
        }
        timeline.emplace(Engine::M5TimelineUpdate{
            preparedLanes != nullptr, static_cast<std::uint32_t>(trackMask), clips,
            nextProject ? copyString(env, nextProject) : std::string{},
            static_cast<std::uint64_t>(nextGeneration),
            std::span(strips).first(static_cast<std::size_t>(stripSize / stripFields)), mix});
        if (env->ExceptionCheck())
            return invalid;
    } else if (trackMask != -1 || preparedLanes || nextProject || nextGeneration != 0 || trackMix ||
               masterMix) {
        return invalid;
    }
    const auto ack = engine->updateM5Configuration(request, validateOnly == JNI_TRUE,
                                                   timeline ? &*timeline : nullptr);
    const jlong values[]{static_cast<jlong>(ack.projectKey),
                         static_cast<jlong>(ack.sessionGeneration),
                         static_cast<jlong>(ack.sourceRevision),
                         static_cast<jlong>(ack.expectedSettingsRevision),
                         static_cast<jlong>(ack.acceptedSettingsRevision),
                         static_cast<jlong>(ack.configurationIdentity),
                         static_cast<jlong>(ack.voiceCalibrationMask)};
    env->SetLongArrayRegion(acknowledgement, 0, static_cast<jsize>(std::size(values)), values);
    return static_cast<jint>(ack.result);
} catch (...) {
    return static_cast<jint>(daw::AudioEngine::M5ConfigurationResult::Invalid);
}

extern "C" JNIEXPORT jint JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSubmitM5Preparation(
    JNIEnv *env, jobject, jlong handle, jlong generation, jlong sourceRevision,
    jlong settingsRevision, jint requiredStreams, jstring cacheRoot) try {
    using Result = dsp::m5::M5RenderCoordinator::RequestResult;
    if (cacheRoot == nullptr || generation <= 0 || requiredStreams <= 0 ||
        env->GetStringLength(cacheRoot) > 4095)
        return static_cast<jint>(Result::Invalid);
    const auto engine = fromHandle(handle);
    const auto context = engine ? engine->m5ProjectContext() : std::nullopt;
    if (!context || context->sessionGeneration != static_cast<std::uint64_t>(generation) ||
        context->sourceRevision != static_cast<std::uint64_t>(sourceRevision) ||
        context->settingsRevision != static_cast<std::uint64_t>(settingsRevision))
        return static_cast<jint>(Result::Stale);
    const auto root = copyString(env, cacheRoot);
    if (root.empty() || root.find('\0') != root.npos)
        return static_cast<jint>(Result::Invalid);
    const auto result = engine->submitCurrentM5Preparation(
        context->projectId, context->sessionGeneration, static_cast<std::uint32_t>(requiredStreams),
        std::nullopt, std::filesystem::path(root), &*context);
    return static_cast<jint>(result);
} catch (...) {
    return static_cast<jint>(dsp::m5::M5RenderCoordinator::RequestResult::ResourceLimited);
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeCancelM5Preparation(
    JNIEnv *, jobject, jlong handle) try {
    if (const auto engine = fromHandle(handle))
        engine->cancelM5Preparation();
} catch (...) {
}

extern "C" JNIEXPORT jint JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeRetryM5Preparation(JNIEnv *, jobject, jlong handle) try {
    using Result = dsp::m5::M5RenderCoordinator::RequestResult;
    const auto engine = fromHandle(handle);
    return engine ? static_cast<jint>(engine->retryM5Preparation())
                  : static_cast<jint>(Result::Invalid);
} catch (...) {
    return static_cast<jint>(dsp::m5::M5RenderCoordinator::RequestResult::ResourceLimited);
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeAdvanceM5Preparation(JNIEnv *env, jobject,
                                                                jlong handle) try {
    const auto engine = fromHandle(handle);
    if (!engine)
        return nullptr;
    const auto status = engine->advanceM5Preparation();
    // V6 layout: M5PreparationStatus.decode. Zero request IDs denote no bundle.
    const auto mask = [](const auto &config) -> jlong {
        using namespace dsp::m5;
        return config ? M5PcmStream | (config->requireModulation ? M5ModulationStream : 0U) |
                            (config->requireHarmonic ? M5HarmonicStream : 0U) |
                            (config->keysTailEnabled ? M5KeysWetStream : 0U)
                      : 0;
    };
    const auto voiceBits = [](double value) -> jlong {
        return std::bit_cast<std::uint32_t>(static_cast<float>(value));
    };
    const auto &voice = status.voiceObservation;
    const jlong values[] = {
        6,
        static_cast<jlong>(status.state),
        static_cast<jlong>(status.selection),
        status.blockResult ? static_cast<jlong>(*status.blockResult) : -1,
        static_cast<jlong>(status.declaredLatencySamples),
        static_cast<jlong>(status.effectiveLatencySamples),
        static_cast<jlong>(status.sessionGeneration),
        static_cast<jlong>(status.sourceRevision),
        static_cast<jlong>(status.settingsRevision),
        mask(status.requested),
        mask(status.effective),
        status.requestedIdentity ? static_cast<jlong>(status.requestedIdentity->request) : 0,
        static_cast<jlong>(status.preparationGeneration),
        status.completedStreams,
        status.requiredStreams,
        status.ready ? 1 : 0,
        status.active ? static_cast<jlong>(status.active->identity.request) : 0,
        status.active ? static_cast<jlong>(status.active->generation) : 0,
        status.blockResult == dsp::m5::M5PathStatus::Ready && status.effective &&
                status.effective->glue.enabled
            ? static_cast<jlong>(
                  std::bit_cast<std::uint32_t>(static_cast<float>(status.effective->glue.mix)))
            : -1,
        static_cast<jlong>(status.effectiveConfigurationIdentity),
        status.blockResult == dsp::m5::M5PathStatus::Ready && status.effective
            ? (status.effective->ghost.enabled ? 1 : 0)
            : -1,
        static_cast<jlong>(status.effectiveVoiceMode),
        voice ? static_cast<jlong>(voice->registerResult.label) : -1,
        voice && voice->profileApplied
            ? (voice->effectiveProfile == dsp::m5::VoiceProfileIdentity::Chest ? 1 : 2)
            : 0,
        voice ? voiceBits(voice->registerResult.balance) : 0,
        voice ? voiceBits(voice->pitchConfidence) : 0,
        voice ? voiceBits(voice->registerResult.confidence) : 0,
        voice && voice->registerResult.valid ? 1 : 0,
        voice && !voice->usingBaseBands ? 1 : 0,
        voice ? static_cast<jlong>(voice->sampleIndex) : -1,
        static_cast<jlong>(status.failureReason)};
    auto result = env->NewLongArray(static_cast<jsize>(std::size(values)));
    if (result != nullptr)
        env->SetLongArrayRegion(result, 0, static_cast<jsize>(std::size(values)), values);
    return env->ExceptionCheck() ? nullptr : result;
} catch (...) {
    return nullptr;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeStartRecording(
    JNIEnv *env, jobject, jlong handle, jstring filePath, jint inputSource, jint inputDeviceId,
    jint captureProfile, jboolean allowDuplicatedCapture, jint trackIndex, jlong startFrame) try {
    if (!validTrack(trackIndex) || startFrame < 0 || captureProfile < 0 || captureProfile > 7)
        return JNI_FALSE;
    auto engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    try {
        const std::string path = copyString(env, filePath);
        if (path.empty())
            return JNI_FALSE;

        dsp::InputSource source;
        switch (inputSource) {
        case 0:
            source = dsp::InputSource::MonoIn1;
            break;
        case 1:
            source = dsp::InputSource::MonoIn2;
            break;
        case 2:
            source = dsp::InputSource::StereoIn12;
            break;
        default:
            return JNI_FALSE;
        }
        return engine->startRecording(
                   path, source, inputDeviceId, captureProfile, allowDuplicatedCapture == JNI_TRUE,
                   static_cast<std::int32_t>(trackIndex), static_cast<std::int64_t>(startFrame))
                   ? JNI_TRUE
                   : JNI_FALSE;
    } catch (...) {
        engine->stopRecording();
        return JNI_FALSE;
    }
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStopRecording(JNIEnv *env, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle))
        engine->stopRecording();
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeStartPlayback(
    JNIEnv *env, jobject, jlong handle, jstring filePath) try {
    auto engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    try {
        const std::string path = copyString(env, filePath);
        if (path.empty())
            return JNI_FALSE;
        return engine->startPlayback(path) ? JNI_TRUE : JNI_FALSE;
    } catch (...) {
        engine->stopPlayback();
        return JNI_FALSE;
    }
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStopPlayback(JNIEnv *env, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle))
        engine->stopPlayback();
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStartTransport(JNIEnv *, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle))
        return engine->startTransport() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStopTransport(JNIEnv *env, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle))
        engine->stopTransport();
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeRewindTransport(JNIEnv *env, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle))
        engine->rewindTransport();
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetPlayheadFrames(
    JNIEnv *env, jobject, jlong handle, jlong frame) try {
    if (frame < 0)
        return;
    if (auto engine = fromHandle(handle))
        engine->setPlayheadFrames(static_cast<std::int64_t>(frame));
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT jlong JNICALL Java_com_daw_audio_AudioEngineBridge_nativeBarBeatTickToFrame(
    JNIEnv *, jobject, jlong handle, jint bar, jint beat, jint tick) try {
    if (auto engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->barBeatTickToFrame(
            static_cast<int>(bar), static_cast<int>(beat), static_cast<int>(tick)));
    }
    return 0;
} catch (...) {
    return 0;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMetronomeEnabled(
    JNIEnv *, jobject, jlong handle, jboolean enabled) {
    if (auto engine = fromHandle(handle))
        engine->setMetronomeEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsMetronomeEnabled(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->isMetronomeEnabled() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetBpm(
    JNIEnv *env, jobject, jlong handle, jdouble bpm) try {
    if (!allFinite(bpm))
        return;
    if (auto engine = fromHandle(handle))
        engine->setBpm(static_cast<double>(bpm));
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetBpm(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->bpm();
    return 120.0;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTimeSignature(
    JNIEnv *env, jobject, jlong handle, jint numerator, jint denominator) try {
    if (auto engine = fromHandle(handle))
        engine->setTimeSignature(static_cast<int>(numerator), static_cast<int>(denominator));
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMetronomeGain(
    JNIEnv *, jobject, jlong handle, jfloat gain) {
    if (!allFinite(gain))
        return;
    if (auto engine = fromHandle(handle))
        engine->setMetronomeGain(static_cast<float>(gain));
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterGainDb(
    JNIEnv *, jobject, jlong handle, jfloat gainDb) {
    if (!allFinite(gainDb))
        return;
    if (auto engine = fromHandle(handle))
        engine->setMasterGainDb(static_cast<float>(gainDb));
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetOutputDeviceId(
    JNIEnv *env, jobject, jlong handle, jint deviceId) try {
    if (auto engine = fromHandle(handle))
        engine->setOutputDeviceId(static_cast<std::int32_t>(deviceId));
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetPlayheadFrames(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return static_cast<jlong>(engine->playheadFrames());
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRecordedFrames(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return static_cast<jlong>(engine->recordedFrames());
    return 0;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetBarBeatTick(JNIEnv *env, jobject, jlong handle) try {
    const auto engine = fromHandle(handle);
    const auto position = engine ? engine->barBeatTick() : std::array<std::int32_t, 3>{1, 1, 0};
    jintArray result = env->NewIntArray(3);
    if (result == nullptr || env->ExceptionCheck())
        return nullptr;
    env->SetIntArrayRegion(result, 0, 3, position.data());
    return env->ExceptionCheck() ? nullptr : result;
} catch (...) {
    reportNativeFailure(env);
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetMasterPeaks(JNIEnv *env, jobject, jlong handle) {
    const auto engine = fromHandle(handle);
    const auto peaks = engine ? engine->masterPeaks() : std::array<float, 2>{0.0F, 0.0F};
    return floatArray(env, peaks);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsTransportActive(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->isTransportActive() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeHasLiveOutput(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->hasLiveOutput() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeHasOutputStreamError(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->hasOutputStreamError() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRawInputPeakLeft(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->rawInputPeakLeft();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRawInputPeakRight(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->rawInputPeakRight();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRoutedPeak(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->routedPeak();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetChannelDifference(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->channelDifference();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetDetectorSelfTest(JNIEnv *, jobject) {
    return daw::AudioEngine::channelIndependenceSelfTest();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsChannelDuplicationDetected(JNIEnv *, jobject,
                                                                        jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->channelDuplicationDetected() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetInputStreamDiagnostics(JNIEnv *env, jobject,
                                                                     jlong handle) try {
    if (auto engine = fromHandle(handle)) {
        const std::string diagnostics = engine->inputStreamDiagnostics();
        return env->NewStringUTF(diagnostics.c_str());
    }
    return env->NewStringUTF("Audio engine unavailable");
} catch (...) {
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("Input diagnostics unavailable");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetOutputStreamDiagnostics(JNIEnv *env, jobject,
                                                                      jlong handle) try {
    if (auto engine = fromHandle(handle)) {
        const std::string diagnostics = engine->outputStreamDiagnostics();
        return env->NewStringUTF(diagnostics.c_str());
    }
    return env->NewStringUTF("Audio engine unavailable");
} catch (...) {
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("Output diagnostics unavailable");
}

extern "C" JNIEXPORT jstring JNICALL Java_com_daw_audio_AudioEngineBridge_nativeGetRecordingError(
    JNIEnv *env, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle)) {
        const std::string error = engine->recordingError();
        return env->NewStringUTF(error.c_str());
    }
    return env->NewStringUTF("Audio engine unavailable");
} catch (...) {
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("Recording diagnostics unavailable");
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetEstimatedLatencyMs(JNIEnv *, jobject,
                                                                 jlong handle) try {
    if (auto engine = fromHandle(handle))
        return engine->estimatedLatencyMs();
    return 0.0;
} catch (...) {
    return 0.0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetCaptureOverrunCount(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return static_cast<jlong>(engine->captureOverrunCount());
    return 0;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetOutputXRunCount(JNIEnv *, jobject, jlong handle) try {
    if (auto engine = fromHandle(handle))
        return engine->outputXRunCount();
    return -1;
} catch (...) {
    return -1;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsRecordingActive(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->isRecordingActive() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsPlaybackActive(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->isPlaybackActive() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeSetManualLatencyOffsetMs(JNIEnv *, jobject, jlong handle,
                                                                    jfloat offsetMs) {
    if (!allFinite(offsetMs))
        return;
    if (auto engine = fromHandle(handle))
        engine->setManualLatencyOffsetMs(offsetMs);
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetAutoLatencyEnabled(
    JNIEnv *, jobject, jlong handle, jboolean enabled) {
    if (auto engine = fromHandle(handle))
        engine->setAutoLatencyEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsAutoLatencyEnabled(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->isAutoLatencyEnabled() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetAutoLatencyOffsetFrames(JNIEnv *, jobject,
                                                                      jlong handle) {
    if (auto engine = fromHandle(handle))
        return static_cast<jlong>(engine->autoLatencyOffsetFrames());
    return 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsAutoLatencyAvailable(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->autoLatencyAvailable() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTotalLatencyOffsetFrames(JNIEnv *, jobject,
                                                                       jlong handle) {
    if (auto engine = fromHandle(handle))
        return static_cast<jlong>(engine->totalLatencyOffsetFrames());
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRecordingClipStartFrame(JNIEnv *, jobject,
                                                                      jlong handle) try {
    if (auto engine = fromHandle(handle))
        return engine->recordingClipStartFrame();
    return 0;
} catch (...) {
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeInvalidateAlignment(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        engine->invalidateAlignment();
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetCalibrationRoute(JNIEnv *env, jobject,
                                                               jlong handle) try {
    if (auto engine = fromHandle(handle)) {
        const auto route = engine->calibrationRoute();
        auto result = env->NewIntArray(static_cast<jsize>(route.size()));
        if (result && !env->ExceptionCheck())
            env->SetIntArrayRegion(result, 0, static_cast<jsize>(route.size()), route.data());
        return env->ExceptionCheck() ? nullptr : result;
    }
    return nullptr;
} catch (...) {
    return nullptr;
}

// --- Spec 005/006: multitrack clips, realtime mix and offline export -----------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeClearTrackClips(
    JNIEnv *env, jobject, jlong handle, jint trackIndex) try {
    if (!validTrack(trackIndex))
        return;
    if (auto engine = fromHandle(handle))
        engine->clearTrackClips(static_cast<std::int32_t>(trackIndex));
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeRetireTrack(
    JNIEnv *env, jobject, jlong handle, jint trackIndex) try {
    if (!validTrack(trackIndex))
        return;
    if (auto engine = fromHandle(handle)) {
        engine->retireTrack(static_cast<std::int32_t>(trackIndex));
    }
} catch (...) {
    reportNativeFailure(env);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeReadWavSampleRate(JNIEnv *env, jobject, jstring path) {
    try {
        const auto source = copyString(env, path);
        if (source.empty())
            return 0;
        dsp::WavReader reader;
        return reader.open(source) ? static_cast<jint>(reader.sampleRate()) : 0;
    } catch (...) {
        return 0;
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeAddTrackClip(
    JNIEnv *env, jobject, jlong handle, jint trackIndex, jlong clipId, jstring filePath,
    jlong startFrame, jlong trimStartFrames, jlong lengthFrames) {
    if (!validTrack(trackIndex) || clipId < 0 || filePath == nullptr ||
        !validGeometry(startFrame, trimStartFrames, lengthFrames))
        return JNI_FALSE;
    auto engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    try {
        const std::string path = copyString(env, filePath);
        if (path.empty())
            return JNI_FALSE;
        // The WAV file is decoded on the control thread, never inside the audio callback.
        // A missing file leaves the clip slot empty (silent) instead of crashing.
        return engine->addTrackClip(static_cast<std::int32_t>(trackIndex),
                                    static_cast<std::int64_t>(clipId), path,
                                    static_cast<std::int64_t>(startFrame),
                                    static_cast<std::int64_t>(trimStartFrames),
                                    static_cast<std::int64_t>(lengthFrames))
                   ? JNI_TRUE
                   : JNI_FALSE;
    } catch (...) {
        return JNI_FALSE;
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeUpdateTrackClip(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jlong clipId, jlong startFrame,
    jlong trimStartFrames, jlong lengthFrames) try {
    if (!validTrack(trackIndex) || clipId < 0 ||
        !validGeometry(startFrame, trimStartFrames, lengthFrames))
        return JNI_FALSE;
    auto engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    return engine->updateTrackClip(
               static_cast<std::int32_t>(trackIndex), static_cast<std::int64_t>(clipId),
               static_cast<std::int64_t>(startFrame), static_cast<std::int64_t>(trimStartFrames),
               static_cast<std::int64_t>(lengthFrames))
               ? JNI_TRUE
               : JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeRemoveTrackClip(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jlong clipId) try {
    if (!validTrack(trackIndex) || clipId < 0)
        return JNI_FALSE;
    auto engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    return engine->removeTrackClip(static_cast<std::int32_t>(trackIndex),
                                   static_cast<std::int64_t>(clipId))
               ? JNI_TRUE
               : JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackMixParams(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jfloat gain, jfloat pan, jboolean muted,
    jboolean solo) {
    if (!validTrack(trackIndex) || !allFinite(gain, pan))
        return;
    if (auto engine = fromHandle(handle)) {
        engine->setTrackMixParams(static_cast<std::int32_t>(trackIndex), gain, pan,
                                  muted == JNI_TRUE, solo == JNI_TRUE);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterGain(
    JNIEnv *, jobject, jlong handle, jfloat gain) {
    if (!allFinite(gain))
        return;
    if (auto engine = fromHandle(handle))
        engine->setMasterGain(gain);
}

// --- Spec 008: real-time channel EQ and master limiter --------------------------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackEqParams(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jboolean enabled, jboolean hpfEnabled,
    jfloat hpfFreqHz, jfloat lowGainDb, jfloat midGainDb, jfloat midFreqHz, jfloat highGainDb) {
    if (!validTrack(trackIndex) ||
        !allFinite(hpfFreqHz, lowGainDb, midGainDb, midFreqHz, highGainDb))
        return;
    if (auto engine = fromHandle(handle)) {
        dsp::ChannelEqParams params;
        params.enabled = enabled == JNI_TRUE;
        params.hpfEnabled = hpfEnabled == JNI_TRUE;
        params.hpfFreqHz = hpfFreqHz;
        params.lowGainDb = lowGainDb;
        params.midGainDb = midGainDb;
        params.midFreqHz = midFreqHz;
        params.highGainDb = highGainDb;
        engine->setTrackEqParams(static_cast<std::int32_t>(trackIndex), params);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterLimiterParams(
    JNIEnv *, jobject, jlong handle, jboolean enabled, jfloat ceilingDb, jfloat releaseMs) {
    if (!allFinite(ceilingDb, releaseMs))
        return;
    if (auto engine = fromHandle(handle)) {
        dsp::MasterLimiterParams params;
        params.enabled = enabled == JNI_TRUE;
        params.ceilingDb = ceilingDb;
        params.releaseMs = releaseMs;
        engine->setMasterLimiterParams(params);
    }
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetMasterGainReductionDb(JNIEnv *, jobject,
                                                                    jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->masterGainReductionDb();
    return 0.0F;
}

// --- Spec 009: master send reverb ------------------------------------------------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackReverbSend(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jfloat send) {
    if (!validTrack(trackIndex) || !allFinite(send))
        return;
    if (auto engine = fromHandle(handle)) {
        engine->setTrackReverbSend(static_cast<std::int32_t>(trackIndex), send);
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackRole(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jint role) {
    if (!validTrack(trackIndex) || !validRole(role))
        return JNI_FALSE;
    if (auto engine = fromHandle(handle)) {
        dsp::TrackRole r = dsp::TrackRole::Other;
        switch (role) {
        case 0:
            r = dsp::TrackRole::Vocal;
            break;
        case 1:
            r = dsp::TrackRole::Synth;
            break;
        case 2:
            r = dsp::TrackRole::Bass;
            break;
        case 3:
            r = dsp::TrackRole::Drums;
            break;
        case 4:
            r = dsp::TrackRole::Guitar;
            break;
        case 5:
            r = dsp::TrackRole::Keys;
            break;
        default:
            r = dsp::TrackRole::Other;
            break;
        }
        engine->setTrackRole(static_cast<std::int32_t>(trackIndex), r);
        return JNI_TRUE;
    }
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackM5KeysRole(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jint role) {
    if (!validTrack(trackIndex) || (role != 0 && role != 1))
        return JNI_FALSE;
    if (auto engine = fromHandle(handle)) {
        engine->setTrackM5KeysRole(static_cast<std::int32_t>(trackIndex),
                                   role == 1 ? dsp::M5KeysRole::Bass : dsp::M5KeysRole::Riff);
        return JNI_TRUE;
    }
    return JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetUnmaskReductionDb(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle))
        return engine->unmaskReductionDb();
    return 0.0F;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetStyleDynamicReductions(JNIEnv *env, jobject,
                                                                     jlong handle) {
    if (auto engine = fromHandle(handle)) {
        return floatArray(env, engine->styleDynamicReductions());
    }
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetStyleUnmaskReductions(JNIEnv *env, jobject,
                                                                    jlong handle) {
    if (auto engine = fromHandle(handle)) {
        return floatArray(env, engine->styleUnmaskReductions());
    }
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetStyleUnmaskChannelReductions(JNIEnv *env, jobject,
                                                                           jlong handle) {
    if (auto engine = fromHandle(handle)) {
        return floatArray(env, engine->styleUnmaskChannelReductions());
    }
    return nullptr;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTrackTelemetryGeneration(JNIEnv *, jobject,
                                                                       jlong handle,
                                                                       jint trackIndex) {
    if (auto engine = fromHandle(handle)) {
        if (trackIndex < 0 || trackIndex >= static_cast<jint>(dsp::kMaxTracks))
            return 0;
        return static_cast<jlong>(engine->trackTelemetryGeneration(trackIndex));
    }
    return 0;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTrackStyleDynamicReductions(JNIEnv *env, jobject,
                                                                          jlong handle,
                                                                          jint trackIndex,
                                                                          jlong trackId) {
    if (trackIndex < 0 || trackIndex >= static_cast<jint>(dsp::kMaxTracks) || trackId < 0) {
        return nullptr;
    }
    if (auto engine = fromHandle(handle)) {
        return floatArray(
            env, engine->trackDynamicReductions(trackIndex, static_cast<std::uint64_t>(trackId)));
    }
    return nullptr;
}

namespace {
template <std::size_t N>
jfloatArray detectorTelemetryArray(JNIEnv *env, const std::array<float, N> &detector,
                                   const std::array<float, N> &gain) {
    std::array<jfloat, 2 * N> pairs{};
    for (std::size_t i = 0; i < N; ++i) {
        pairs[2 * i] = detector[i];
        pairs[2 * i + 1] = gain[i];
    }
    return floatArray(env, pairs);
}
} // namespace

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTrackStyleDynamicTelemetry(JNIEnv *env, jobject,
                                                                         jlong handle,
                                                                         jint trackIndex,
                                                                         jlong trackId) {
    auto engine = fromHandle(handle);
    dsp::ReductionFrame frame{};
    if (engine && trackId >= 0 &&
        engine->readTrackReductionFrame(trackIndex, static_cast<std::uint64_t>(trackId), frame)) {
        return detectorTelemetryArray(env, frame.dynamicDetector, frame.dynamic);
    }
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetKeysStyleUnmaskTelemetry(JNIEnv *env, jobject,
                                                                       jlong handle) {
    auto engine = fromHandle(handle);
    dsp::ReductionFrame frame{};
    if (engine && engine->readKeysReductionFrame(frame)) {
        return detectorTelemetryArray(env, frame.unmaskDetector, frame.unmask);
    }
    return nullptr;
}

extern "C" JNIEXPORT jint JNICALL Java_com_daw_audio_AudioEngineBridge_nativeReadSpectrumSamples(
    JNIEnv *env, jobject, jlong handle, jfloatArray buffer) try {
    if (!buffer)
        return 0;
    if (auto engine = fromHandle(handle)) {
        const jsize len = arrayLength(env, buffer);
        constexpr auto size = daw::AudioEngine::spectrumFrameSamples();
        if (len < static_cast<jsize>(size))
            return 0;
        std::array<float, size> tmp;
        const std::size_t read = engine->readSpectrumSamples(tmp.data(), tmp.size());
        if (read > 0)
            env->SetFloatArrayRegion(buffer, 0, static_cast<jsize>(read), tmp.data());
        return env->ExceptionCheck() ? 0 : static_cast<jint>(read);
    }
    return 0;
} catch (...) {
    return 0;
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetAnalysisCounters(JNIEnv *env, jobject, jlong handle) {
    if (auto engine = fromHandle(handle)) {
        const auto counters = engine->analysisCounters();
        jlongArray arr = env->NewLongArray(static_cast<jsize>(counters.size()));
        if (arr && !env->ExceptionCheck()) {
            env->SetLongArrayRegion(arr, 0, static_cast<jsize>(counters.size()), counters.data());
        }
        return env->ExceptionCheck() ? nullptr : arr;
    }
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetSpectrumTrackIndex(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (trackIndex != -1 && !validTrack(trackIndex))
        return;
    if (auto engine = fromHandle(handle)) {
        engine->setSpectrumTrackIndex(static_cast<std::int32_t>(trackIndex));
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetAnalysisTrackIndex(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (trackIndex != -1 && !validTrack(trackIndex))
        return;
    if (auto engine = fromHandle(handle)) {
        engine->setAnalysisTrackIndex(static_cast<std::int32_t>(trackIndex));
    }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetSpectrumFrameStamp(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->spectrumFrameStamp());
    }
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetSpectrumFrameNumber(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->spectrumFrameStamp());
    }
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetSpectrumDropCount(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->spectrumDropCount());
    }
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeResetSpectrumBuffer(JNIEnv *, jobject, jlong handle) {
    if (auto engine = fromHandle(handle)) {
        engine->requestSpectrumReset();
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL Java_com_daw_audio_AudioEngineBridge_nativeComputeSpectrum(
    JNIEnv *env, jobject, jlong handle, jfloatArray samples, jint sampleRate) try {
    const auto engine = fromHandle(handle);
    if (!engine || sampleRate <= 0)
        return nullptr;
    const jsize len = arrayLength(env, samples);
    if (len <= 0 || len % 2 != 0)
        return nullptr;
    std::vector<float> input(len);
    env->GetFloatArrayRegion(samples, 0, len, input.data());
    if (env->ExceptionCheck() ||
        !std::all_of(input.begin(), input.end(), [](float value) { return allFinite(value); }))
        return nullptr;

    // Downmix stereo interleaved to mono.
    const std::size_t frames = static_cast<std::size_t>(len) / 2;
    std::vector<float> mono(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        mono[i] = 0.5f * input[2 * i] + 0.5f * input[2 * i + 1];
    }

    dsp::FftAnalyzer::Config cfg;
    cfg.fftSize = 4096;
    cfg.hopSize = 1024;
    cfg.sampleRate = sampleRate;
    dsp::FftAnalyzer analyzer(cfg);
    std::vector<float> spectrum = analyzer.computeLtas(mono.data(), mono.size());

    const auto arr = floatArray(env, spectrum);
    if (arr)
        engine->notifySpectrumComputed();
    return arr;
} catch (...) {
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterReverbParams(
    JNIEnv *, jobject, jlong handle, jboolean enabled, jfloat roomSize, jfloat damping,
    jfloat width, jfloat returnGain) {
    if (!allFinite(roomSize, damping, width, returnGain))
        return;
    if (auto engine = fromHandle(handle)) {
        dsp::ReverbParams params;
        params.enabled = enabled == JNI_TRUE;
        params.roomSize = roomSize;
        params.damping = damping;
        params.width = width;
        params.returnGain = returnGain;
        engine->setMasterReverbParams(params);
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeSampleChannelEqCurve(
    JNIEnv *env, jobject, jdouble sampleRate, jboolean enabled, jboolean hpfEnabled,
    jfloat hpfFreqHz, jfloat lowGainDb, jfloat midGainDb, jfloat midFreqHz, jfloat highGainDb,
    jdoubleArray freqsHz) try {
    if (freqsHz == nullptr || !(sampleRate > 0.0) ||
        !allFinite(sampleRate, hpfFreqHz, lowGainDb, midGainDb, midFreqHz, highGainDb)) {
        return nullptr;
    }
    const jsize count = arrayLength(env, freqsHz);
    if (count <= 0)
        return count == 0 ? env->NewFloatArray(0) : nullptr;
    std::vector<jdouble> freqs(static_cast<std::size_t>(count));
    env->GetDoubleArrayRegion(freqsHz, 0, count, freqs.data());
    if (env->ExceptionCheck() ||
        !std::all_of(freqs.begin(), freqs.end(), [](double value) { return allFinite(value); }))
        return nullptr;

    dsp::ChannelEqParams params;
    params.enabled = enabled == JNI_TRUE;
    params.hpfEnabled = hpfEnabled == JNI_TRUE;
    params.hpfFreqHz = hpfFreqHz;
    params.lowGainDb = lowGainDb;
    params.midGainDb = midGainDb;
    params.midFreqHz = midFreqHz;
    params.highGainDb = highGainDb;

    // Runs the real dsp::ChannelEq::magnitudeDbAt, so the UI curve is the exact
    // analytic response of the RBJ biquads and never a Kotlin re-implementation.
    const auto curve = daw::AudioEngine::sampleChannelEqCurve(
        static_cast<double>(sampleRate), params,
        std::span<const double>(freqs.data(), static_cast<std::size_t>(count)));

    return floatArray(env, curve);
} catch (...) {
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL Java_com_daw_audio_AudioEngineBridge_nativeGetTrackPeaks(
    JNIEnv *env, jobject, jlong handle, jint count) {
    if (count < 0 || count > static_cast<jint>(dsp::kMaxTracks))
        return nullptr;
    const auto engine = fromHandle(handle);
    const auto allPeaks =
        engine != nullptr ? engine->trackPeaks() : std::array<float, dsp::kMaxTracks>{};
    return floatArray(env, std::span(allPeaks).first(static_cast<std::size_t>(count)));
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeCaptureExportStyle(JNIEnv *, jobject, jlong handle) try {
    const auto engine = fromHandle(handle);
    return engine
               ? static_cast<jlong>(exportStyles.insert(
                     std::make_shared<const daw::AudioEngine::ExportStyle>(engine->exportStyle())))
               : 0;
} catch (...) {
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeReleaseExportStyle(JNIEnv *, jobject, jlong token) try {
    exportStyles.erase(static_cast<std::uint64_t>(token));
} catch (...) {
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeCaptureM5ExportSnapshot(JNIEnv *, jobject,
                                                                   jlong handle) try {
    const auto engine = fromHandle(handle);
    if (!engine)
        return 0;
    bool requested = false;
    auto snapshot = engine->captureM5ExportSnapshot(&requested);
    if (!snapshot)
        return requested ? -1 : 0;
    const auto token = m5ExportSnapshots().insert(std::allocate_shared<const dsp::M5ExportSnapshot>(
        daw::AudioEngine::m5ExportAllocator(), std::move(*snapshot)));
    return token != 0 ? static_cast<jlong>(token) : -2;
} catch (...) {
    return -2;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeReleaseM5ExportSnapshot(JNIEnv *, jobject,
                                                                   jlong token) try {
    m5ExportSnapshots().erase(static_cast<std::uint64_t>(token));
} catch (...) {
}

extern "C" JNIEXPORT jstring JNICALL Java_com_daw_audio_AudioEngineBridge_nativeStartExportMixToWav(
    JNIEnv *env, jobject, jlong styleToken, jlong m5SnapshotToken, jint m4FallbackReason,
    jobjectArray wavPaths, jlongArray startFrames, jlongArray trimStartFrames,
    jlongArray lengthFrames, jfloatArray gains, jfloatArray pans, jbooleanArray muted,
    jbooleanArray solo, jfloat masterGain, jstring outputWavPath, jint formatId,
    jbooleanArray eqEnabled, jbooleanArray eqHpfEnabled, jfloatArray eqHpfFreqHz,
    jfloatArray eqLowGainDb, jfloatArray eqMidGainDb, jfloatArray eqMidFreqHz,
    jfloatArray eqHighGainDb, jboolean limiterEnabled, jfloat limiterCeilingDb,
    jfloat limiterReleaseMs, jfloatArray reverbSends, jintArray trackRoles,
    jintArray trackM5KeysRoles, jintArray trackIndices, jlong exportStartFrame,
    jlong exportEndFrame, jboolean autoRange) try {
    using PathStatus = dsp::m5::M5PathStatus;
    const bool selectedM4 = m4FallbackReason != static_cast<jint>(PathStatus::Disabled);
    const bool requestedM5 = m5SnapshotToken != 0 || selectedM4;
    const auto jniError = [env, requestedM5](const std::string &message,
                                             PathStatus reason = PathStatus::Invalid) -> jstring {
        if (env->ExceptionCheck())
            return nullptr;
        dsp::MixdownResult failure;
        failure.requested = requestedM5 ? dsp::ExportProcessing::M5 : dsp::ExportProcessing::M4;
        failure.fallbackReason = reason;
        const auto response = "ERROR|" + message + exportProcessingFields(failure);
        return env->NewStringUTF(response.c_str());
    };

    if (selectedM4 &&
        (m5SnapshotToken != 0 || m4FallbackReason < static_cast<jint>(PathStatus::Missing) ||
         m4FallbackReason > static_cast<jint>(PathStatus::Unavailable))) {
        return jniError("Invalid M4 fallback selection");
    }
    if (wavPaths == nullptr || startFrames == nullptr || trimStartFrames == nullptr ||
        lengthFrames == nullptr || gains == nullptr || pans == nullptr || muted == nullptr ||
        solo == nullptr || outputWavPath == nullptr || trackRoles == nullptr ||
        trackM5KeysRoles == nullptr || trackIndices == nullptr) {
        return jniError("Missing export arguments");
    }
    if (formatId != 0 && formatId != 1) {
        return jniError("Unsupported WAV export format");
    }
    if (!allFinite(masterGain, limiterCeilingDb, limiterReleaseMs) ||
        (autoRange == JNI_FALSE && (exportStartFrame < 0 || exportEndFrame < 0))) {
        return jniError("Invalid export parameters");
    }
    const auto style = exportStyles.acquire(static_cast<std::uint64_t>(styleToken));
    if (!style)
        return jniError("Export snapshot is unavailable");
    const auto m5Snapshot =
        m5SnapshotToken == 0
            ? std::shared_ptr<const dsp::M5ExportSnapshot>{}
            : m5ExportSnapshots().acquire(static_cast<std::uint64_t>(m5SnapshotToken));
    if (m5SnapshotToken != 0 && !m5Snapshot)
        return jniError("M5 export snapshot is unavailable", dsp::m5::M5PathStatus::Missing);

    const jsize count = arrayLength(env, wavPaths);
    constexpr auto maxClips = dsp::kMaxTracks * daw::AudioEngine::kMaxClipsPerTrack;
    const std::array requiredLengths{
        arrayLength(env, startFrames),
        arrayLength(env, trimStartFrames),
        arrayLength(env, lengthFrames),
        arrayLength(env, gains),
        arrayLength(env, pans),
        arrayLength(env, muted),
        arrayLength(env, solo),
        arrayLength(env, trackRoles),
        arrayLength(env, trackM5KeysRoles),
        arrayLength(env, trackIndices),
    };
    if (!validArrayShape(count, maxClips, requiredLengths)) {
        return jniError("Export arrays must have the same non-zero length");
    }
    const bool hasEq = eqEnabled || eqHpfEnabled || eqHpfFreqHz || eqLowGainDb || eqMidGainDb ||
                       eqMidFreqHz || eqHighGainDb;
    const std::array eqLengths{
        arrayLength(env, eqEnabled),    arrayLength(env, eqHpfEnabled),
        arrayLength(env, eqHpfFreqHz),  arrayLength(env, eqLowGainDb),
        arrayLength(env, eqMidGainDb),  arrayLength(env, eqMidFreqHz),
        arrayLength(env, eqHighGainDb),
    };
    if ((reverbSends && arrayLength(env, reverbSends) != count) ||
        (hasEq && !validArrayShape(count, maxClips, eqLengths))) {
        return jniError("Incomplete export EQ or reverb array");
    }

    {
        std::vector<jlong> starts(static_cast<std::size_t>(count));
        std::vector<jlong> trims(static_cast<std::size_t>(count));
        std::vector<jlong> lengths(static_cast<std::size_t>(count));
        std::vector<jfloat> gainValues(static_cast<std::size_t>(count));
        std::vector<jfloat> panValues(static_cast<std::size_t>(count));
        std::vector<jboolean> mutedValues(static_cast<std::size_t>(count));
        std::vector<jboolean> soloValues(static_cast<std::size_t>(count));
        std::vector<jint> roleValues(static_cast<std::size_t>(count));
        std::vector<jint> m5KeysRoleValues(static_cast<std::size_t>(count));
        std::vector<jint> trackIndexValues(static_cast<std::size_t>(count));
        env->GetIntArrayRegion(trackIndices, 0, count, trackIndexValues.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetIntArrayRegion(trackRoles, 0, count, roleValues.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetIntArrayRegion(trackM5KeysRoles, 0, count, m5KeysRoleValues.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetLongArrayRegion(startFrames, 0, count, starts.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetLongArrayRegion(trimStartFrames, 0, count, trims.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetLongArrayRegion(lengthFrames, 0, count, lengths.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetFloatArrayRegion(gains, 0, count, gainValues.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetFloatArrayRegion(pans, 0, count, panValues.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetBooleanArrayRegion(muted, 0, count, mutedValues.data());
        if (env->ExceptionCheck())
            return nullptr;
        env->GetBooleanArrayRegion(solo, 0, count, soloValues.data());
        if (env->ExceptionCheck())
            return nullptr;

        // Spec 009: optional per-track reverb sends (null -> zeros), read before the
        // spec assembly below uses them.
        std::vector<jfloat> sendValues(static_cast<std::size_t>(count), 0.0F);
        if (reverbSends != nullptr) {
            env->GetFloatArrayRegion(reverbSends, 0, count, sendValues.data());
            if (env->ExceptionCheck())
                return nullptr;
        }

        // Spec 008: per-track EQ parameters for the offline mixdown. The arrays are
        // optional (legacy Kotlin callers may pass null), a null degrades to a bypass.
        std::vector<jboolean> eqEnabledValues;
        std::vector<jboolean> eqHpfEnabledValues;
        std::vector<jfloat> eqHpfFreqValues;
        std::vector<jfloat> eqLowGainValues;
        std::vector<jfloat> eqMidGainValues;
        std::vector<jfloat> eqMidFreqValues;
        std::vector<jfloat> eqHighGainValues;
        if (hasEq) {
            eqEnabledValues.resize(static_cast<std::size_t>(count));
            eqHpfEnabledValues.resize(static_cast<std::size_t>(count));
            eqHpfFreqValues.resize(static_cast<std::size_t>(count));
            eqLowGainValues.resize(static_cast<std::size_t>(count));
            eqMidGainValues.resize(static_cast<std::size_t>(count));
            eqMidFreqValues.resize(static_cast<std::size_t>(count));
            eqHighGainValues.resize(static_cast<std::size_t>(count));
            env->GetBooleanArrayRegion(eqEnabled, 0, count, eqEnabledValues.data());
            if (env->ExceptionCheck())
                return nullptr;
            env->GetBooleanArrayRegion(eqHpfEnabled, 0, count, eqHpfEnabledValues.data());
            if (env->ExceptionCheck())
                return nullptr;
            env->GetFloatArrayRegion(eqHpfFreqHz, 0, count, eqHpfFreqValues.data());
            if (env->ExceptionCheck())
                return nullptr;
            env->GetFloatArrayRegion(eqLowGainDb, 0, count, eqLowGainValues.data());
            if (env->ExceptionCheck())
                return nullptr;
            env->GetFloatArrayRegion(eqMidGainDb, 0, count, eqMidGainValues.data());
            if (env->ExceptionCheck())
                return nullptr;
            env->GetFloatArrayRegion(eqMidFreqHz, 0, count, eqMidFreqValues.data());
            if (env->ExceptionCheck())
                return nullptr;
            env->GetFloatArrayRegion(eqHighGainDb, 0, count, eqHighGainValues.data());
            if (env->ExceptionCheck())
                return nullptr;
        }

        std::vector<dsp::MixdownTrackSpec> specs;
        specs.reserve(static_cast<std::size_t>(count));
        std::array<std::size_t, dsp::kMaxTracks> clipsPerTrack{};
        for (jsize index = 0; index < count; ++index) {
            auto pathString = static_cast<jstring>(env->GetObjectArrayElement(wavPaths, index));
            const auto deleteRef = [env](jstring value) { env->DeleteLocalRef(value); };
            const std::unique_ptr<_jstring, decltype(deleteRef)> ownedPath(pathString, deleteRef);
            if (env->ExceptionCheck())
                return nullptr;
            if (pathString == nullptr) {
                return jniError("An export track has no WAV path");
            }
            std::string path = copyString(env, pathString);
            if (path.empty()) {
                return jniError("An export track has an empty WAV path");
            }

            const auto slot = static_cast<std::size_t>(index);
            if (!validTrack(trackIndexValues[slot]) || !validRole(roleValues[slot]) ||
                (m5KeysRoleValues[slot] != 0 && m5KeysRoleValues[slot] != 1) ||
                !validGeometry(starts[slot], trims[slot], lengths[slot]) ||
                !allFinite(gainValues[slot], panValues[slot], sendValues[slot])) {
                return jniError("Invalid export clip parameters");
            }
            dsp::MixdownTrackSpec spec;
            spec.trackIndex = static_cast<std::size_t>(trackIndexValues[slot]);
            if (++clipsPerTrack[spec.trackIndex] > daw::AudioEngine::kMaxClipsPerTrack)
                return jniError("Too many clips for an export track");
            spec.wavPath = std::move(path);
            spec.params.gain = gainValues[slot];
            spec.params.pan = panValues[slot];
            spec.params.muted = mutedValues[slot] == JNI_TRUE;
            spec.params.solo = soloValues[slot] == JNI_TRUE;
            spec.startFrame = static_cast<std::size_t>(starts[slot]);
            spec.trimStartFrames = static_cast<std::size_t>(trims[slot]);
            spec.lengthFrames = static_cast<std::size_t>(lengths[slot]);
            if (hasEq) {
                if (!allFinite(eqHpfFreqValues[slot], eqLowGainValues[slot], eqMidGainValues[slot],
                               eqMidFreqValues[slot], eqHighGainValues[slot]))
                    return jniError("Invalid export EQ parameters");
                spec.eq.enabled = eqEnabledValues[slot] == JNI_TRUE;
                spec.eq.hpfEnabled = eqHpfEnabledValues[slot] == JNI_TRUE;
                spec.eq.hpfFreqHz = eqHpfFreqValues[slot];
                spec.eq.lowGainDb = eqLowGainValues[slot];
                spec.eq.midGainDb = eqMidGainValues[slot];
                spec.eq.midFreqHz = eqMidFreqValues[slot];
                spec.eq.highGainDb = eqHighGainValues[slot];
            }
            spec.reverbSend = sendValues[slot];
            spec.role = static_cast<dsp::TrackRole>(roleValues[slot]);
            spec.m5KeysRole =
                m5KeysRoleValues[slot] == 1 ? dsp::M5KeysRole::Bass : dsp::M5KeysRole::Riff;
            specs.push_back(std::move(spec));
        }

        const std::string outputPath = copyString(env, outputWavPath);
        if (outputPath.empty()) {
            return jniError("Empty export output path");
        }
        const dsp::WavFormat format =
            formatId == 0 ? dsp::WavFormat::Pcm24 : dsp::WavFormat::Float32;
        dsp::MasterLimiterParams limiterParams;
        limiterParams.enabled = limiterEnabled == JNI_TRUE;
        limiterParams.ceilingDb = limiterCeilingDb;
        limiterParams.releaseMs = limiterReleaseMs;

        // Spec 013.1: the export range; legacy callers pass autoRange = true and
        // the frame values are ignored on the native side.
        dsp::ExportRange range;
        range.autoRange = autoRange == JNI_TRUE;
        range.startFrame = std::max<std::int64_t>(0, static_cast<std::int64_t>(exportStartFrame));
        range.endFrame = std::max<std::int64_t>(0, static_cast<std::int64_t>(exportEndFrame));

        // Spec 014: the export consumes the same roles, Dynamic EQ / unmasking bands and
        // SmartReverb and ordinary reverb as the live callback.
        dsp::SmartReverbParams smartReverbParams{};
        style->apply(specs, smartReverbParams);

        auto &worker = exportWorker();
        const std::lock_guard lock(worker.mutex);
        if (const auto active = worker.active.lock()) {
            const std::lock_guard state(active->mutex);
            if (!active->done)
                return jniError("An export is already in progress",
                                dsp::m5::M5PathStatus::Unavailable);
        }
        auto job = std::make_shared<ExportJob>(outputPath, requestedM5);
        const auto token = worker.jobs.insert(job);
        if (token == 0)
            return jniError("Could not register export");
        try {
            const std::string started = "STARTED|" + std::to_string(token);
            const auto reply = env->NewStringUTF(started.c_str());
            if (!reply || env->ExceptionCheck()) {
                worker.jobs.erase(token);
                return nullptr;
            }
            worker.pending = [job, specs = std::move(specs), format, masterGain, limiterParams,
                              range, smartReverbParams, style, m5Snapshot, selectedM4,
                              m4FallbackReason] {
                std::string response;
                bool rendered = false;
                try {
                    auto result = dsp::exportMixToWav(
                        specs, job->outputPath, format, masterGain, 1024, limiterParams,
                        smartReverbParams.masterReverb, range, smartReverbParams, style->intensity,
                        style->bypass, 48'000, m5Snapshot.get(), &job->cancelled);
                    if (selectedM4) {
                        result.requested = dsp::ExportProcessing::M5;
                        if (result.ok) {
                            result.fallbackReason = static_cast<PathStatus>(m4FallbackReason);
                            result.effectiveConfigurationIdentity = style->configurationIdentity;
                        }
                    }
                    rendered = result.ok;
                    const auto processing = exportProcessingFields(result);
                    response = result.ok ? "OK|" + std::to_string(result.framesWritten) + "|" +
                                               std::to_string(result.peakLinear) + "|" +
                                               std::to_string(result.sampleRate) + processing
                                         : "ERROR|" + result.error + processing;
                } catch (...) {
                    // An empty response with done=true is a failed job.
                }
                const std::lock_guard done(job->mutex);
                job->rendered = rendered;
                job->response = std::move(response);
                job->done = true;
            };
            worker.active = job;
            worker.wake.notify_one();
            return reply;
        } catch (...) {
            worker.jobs.erase(token);
            throw;
        }
    }
} catch (...) {
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("ERROR|Offline mixdown failed");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_daw_audio_AudioEngineBridge_nativePollExport(JNIEnv *env, jobject, jlong token) try {
    const auto job = exportWorker().jobs.acquire(static_cast<std::uint64_t>(token));
    if (!job)
        return env->NewStringUTF("ERROR|Export job is unavailable");
    const std::lock_guard lock(job->mutex);
    if (!job->done)
        return nullptr;
    if (job->response.empty() || job->cancelled.load(std::memory_order_relaxed)) {
        dsp::MixdownResult failure;
        failure.requested =
            job->requestedM5 ? dsp::ExportProcessing::M5 : dsp::ExportProcessing::M4;
        failure.fallbackReason = dsp::m5::M5PathStatus::Unavailable;
        const auto response = "ERROR|Offline mixdown failed" + exportProcessingFields(failure);
        return env->NewStringUTF(response.c_str());
    }
    const auto response = env->NewStringUTF(job->response.c_str());
    if (response && !env->ExceptionCheck() && job->response.starts_with("OK|"))
        job->claimed = true;
    return response;
} catch (...) {
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("ERROR|Offline mixdown failed");
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeReleaseExport(JNIEnv *, jobject, jlong token) try {
    auto &jobs = exportWorker().jobs;
    const auto key = static_cast<std::uint64_t>(token);
    if (const auto job = jobs.acquire(key)) {
        const std::lock_guard lock(job->mutex);
        job->cancelled.store(true, std::memory_order_relaxed);
    }
    jobs.erase(key);
} catch (...) {
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativePrepareClip(JNIEnv *env, jobject, jstring path) try {
    const auto source = copyString(env, path);
    return source.empty()
               ? 0
               : static_cast<jlong>(preparedClips.insert(daw::AudioEngine::decodeClip(source)));
} catch (...) {
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeReleasePreparedClip(JNIEnv *, jobject, jlong token) try {
    preparedClips.erase(static_cast<std::uint64_t>(token));
} catch (...) {
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativePreparedClipMatchesVoicePcm(JNIEnv *, jobject,
                                                                       jlong token, jlong trim,
                                                                       jlong length,
                                                                       jlong fingerprint) try {
    const auto payload = preparedClips.acquire(static_cast<std::uint64_t>(token));
    return payload &&
                   payload->matchesVoicePcm(trim, length, std::bit_cast<std::uint64_t>(fingerprint))
               ? JNI_TRUE
               : JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeAddPreparedClip(
    JNIEnv *, jobject, jlong handle, jlong token, jint trackIndex, jlong clipId, jlong startFrame,
    jlong lengthFrames) try {
    if (!validTrack(trackIndex) || clipId < 0 || !validGeometry(startFrame, 0, lengthFrames) ||
        lengthFrames == 0)
        return JNI_FALSE;
    const auto engine = fromHandle(handle);
    auto payload = preparedClips.acquire(static_cast<std::uint64_t>(token));
    return engine && payload &&
                   engine->addPreparedClip(trackIndex, clipId, std::move(payload), startFrame, 0,
                                           lengthFrames)
               ? JNI_TRUE
               : JNI_FALSE;
} catch (...) {
    return JNI_FALSE;
}

// --- Spec 013.1: WAV import -----------------------------------------------------

// Imports a WAV file and normalizes it to the project format (Pcm24 at
// `targetSampleRate`, mono/stereo kept). The resampling and the atomic
// `.tmp` + rename write live in `dsp::importAndNormalize`; this bridge only
// maps the error enum into an int array:
//   failure: [errorCode]
//   success: [0, channels, sampleRate, framesLow, framesHigh]
// (the frame count is a 64-bit value split into two 32-bit halves).
extern "C" JNIEXPORT jintArray JNICALL Java_com_daw_audio_AudioEngineBridge_nativeImportWav(
    JNIEnv *env, jobject, jstring srcPath, jstring dstPath, jint targetSampleRate) try {
    const auto failure = [&env](dsp::WavImportError code) {
        const jintArray result = env->ExceptionCheck() ? nullptr : env->NewIntArray(1);
        if (result == nullptr || env->ExceptionCheck())
            return result;
        const jint value = static_cast<jint>(code);
        env->SetIntArrayRegion(result, 0, 1, &value);
        return env->ExceptionCheck() ? nullptr : result;
    };

    if (srcPath == nullptr || dstPath == nullptr) {
        return failure(dsp::WavImportError::FileNotFound);
    }
    if (!validWavRate(targetSampleRate, 3))
        return failure(dsp::WavImportError::UnsupportedFormat);
    const std::string source = copyString(env, srcPath);
    const std::string destination = copyString(env, dstPath);
    if (source.empty() || destination.empty()) {
        return failure(dsp::WavImportError::FileNotFound);
    }
    std::error_code equivalentError;
    const auto temporary = destination + ".tmp";
    if (source == destination || source == temporary ||
        std::filesystem::equivalent(source, destination, equivalentError) ||
        std::filesystem::equivalent(source, temporary, equivalentError))
        return failure(dsp::WavImportError::WriteError);

    const dsp::WavImportResult result =
        dsp::importAndNormalize(std::filesystem::path(source), std::filesystem::path(destination),
                                static_cast<std::uint32_t>(targetSampleRate));
    if (!result.ok) {
        return failure(result.errorCode);
    }

    jintArray response = env->NewIntArray(5);
    if (response == nullptr || env->ExceptionCheck())
        return nullptr;
    const std::int64_t frames = result.frames;
    const jint values[5] = {
        static_cast<jint>(dsp::WavImportError::Ok),
        static_cast<jint>(result.channels),
        static_cast<jint>(result.sampleRate),
        static_cast<jint>(frames & 0xFFFFFFFFLL),
        static_cast<jint>((frames >> 32) & 0xFFFFFFFFLL),
    };
    env->SetIntArrayRegion(response, 0, 5, values);
    return env->ExceptionCheck() ? nullptr : response;
} catch (...) {
    return nullptr;
}
