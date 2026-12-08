#include "AudioEngine.h"

#include "dsp/FftAnalyzer.h"
#include "dsp/OfflineMixdown.h"
#include "dsp/PitchTracker.h"
#include "dsp/VoiceAnalyzer.h"
#include "dsp/WavFile.h"
#include "dsp/WavImporter.h"

#include <jni.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {
static_assert(static_cast<int>(dsp::InputSource::MonoIn1) == 0);
static_assert(static_cast<int>(dsp::InputSource::MonoIn2) == 1);
static_assert(static_cast<int>(dsp::InputSource::StereoIn12) == 2);

daw::AudioEngine *fromHandle(jlong handle) noexcept {
    return reinterpret_cast<daw::AudioEngine *>(static_cast<std::uintptr_t>(handle));
}

std::string copyString(JNIEnv *env, jstring value) {
    if (value == nullptr)
        return {};
    const char *utf = env->GetStringUTFChars(value, nullptr);
    if (utf == nullptr)
        return {};
    std::string result(utf);
    env->ReleaseStringUTFChars(value, utf);
    return result;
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
    if (auto *engine = fromHandle(handle)) {
        engine->playReferenceTone(freqHz, durationMs);
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeAnalyzeClipPitch(JNIEnv *env, jobject, jstring wavPath,
                                                            jlong trimStartFrames,
                                                            jlong lengthFrames, jint algo) {
    if (wavPath == nullptr)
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
    if (sr == 0 || total == 0) {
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
    std::int64_t start = trimStartFrames;
    std::int64_t len = lengthFrames;
    if (len <= 0)
        len = static_cast<std::int64_t>(total) - start;
    if (start < 0)
        start = 0;
    if (start + len > static_cast<std::int64_t>(total))
        len = static_cast<std::int64_t>(total) - start;
    if (len <= 0)
        return nullptr;

    dsp::PitchTracker::Config cfg;
    cfg.sampleRate = static_cast<std::int32_t>(sr);
    cfg.algo = (algo == 0) ? dsp::PitchTracker::Algorithm::YIN : dsp::PitchTracker::Algorithm::MPM;
    dsp::PitchTracker pt(cfg);
    std::vector<dsp::PitchTracker::Result> results = pt.processOffline(mono.data() + start, len);

    // pack: [sampleRate, hopSize, count, (frameIndex, voiced, freq, midi, cents, conf)*count]
    const std::size_t count = results.size();
    const std::size_t totalFloats = 3 + count * 6;
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(totalFloats));
    if (arr == nullptr)
        return nullptr;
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
    env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(totalFloats), packed.data());
    return arr;
}

// Spec 014: offline vocal analysis. The clip is read, mixed down to mono and analysed
// with the core-dsp voice analyser (LTAS + formants + problem zones). The result is
// returned as a JSON document; the call runs on a worker thread, never in the callback.
extern "C" JNIEXPORT jstring JNICALL Java_com_daw_audio_AudioEngineBridge_nativeAnalyzeVoice(
    JNIEnv *env, jobject, jstring wavPath, jlong trimStartFrames, jlong lengthFrames) {
    if (wavPath == nullptr)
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
    if (sr == 0 || total == 0) {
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

    std::int64_t start = trimStartFrames;
    std::int64_t len = lengthFrames;
    if (len <= 0)
        len = static_cast<std::int64_t>(total) - start;
    if (start < 0)
        start = 0;
    if (start + len > static_cast<std::int64_t>(total))
        len = static_cast<std::int64_t>(total) - start;
    if (len <= 0)
        return nullptr;

    dsp::VoiceAnalyzer analyzer(static_cast<double>(sr));
    const dsp::VoiceAnalysis analysis =
        analyzer.analyze(mono.data() + start, static_cast<std::size_t>(len));

    const std::string json = voiceAnalysisJson(analysis, static_cast<std::int32_t>(sr));
    return env->NewStringUTF(json.c_str());
}

extern "C" JNIEXPORT jlong JNICALL Java_com_daw_audio_AudioEngineBridge_nativeCreate(JNIEnv *,
                                                                                     jobject) {
    try {
        auto engine = std::make_unique<daw::AudioEngine>();
        return static_cast<jlong>(reinterpret_cast<std::uintptr_t>(engine.release()));
    } catch (...) {
        return 0;
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeDestroy(JNIEnv *,
                                                                                     jobject,
                                                                                     jlong handle) {
    delete fromHandle(handle);
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeStartRecording(
    JNIEnv *env, jobject, jlong handle, jstring filePath, jint inputSource, jint inputDeviceId,
    jint captureProfile, jboolean allowDuplicatedCapture, jint trackIndex, jlong startFrame) {
    auto *engine = fromHandle(handle);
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
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStopRecording(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        engine->stopRecording();
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeStartPlayback(
    JNIEnv *env, jobject, jlong handle, jstring filePath) {
    auto *engine = fromHandle(handle);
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
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStopPlayback(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        engine->stopPlayback();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStartTransport(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->startTransport() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeStopTransport(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        engine->stopTransport();
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeRewindTransport(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        engine->rewindTransport();
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetPlayheadFrames(
    JNIEnv *, jobject, jlong handle, jlong frame) {
    if (auto *engine = fromHandle(handle))
        engine->setPlayheadFrames(static_cast<std::int64_t>(frame));
}

extern "C" JNIEXPORT jlong JNICALL Java_com_daw_audio_AudioEngineBridge_nativeBarBeatTickToFrame(
    JNIEnv *, jobject, jlong handle, jint bar, jint beat, jint tick) {
    if (auto *engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->barBeatTickToFrame(
            static_cast<int>(bar), static_cast<int>(beat), static_cast<int>(tick)));
    }
    return 0;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMetronomeEnabled(
    JNIEnv *, jobject, jlong handle, jboolean enabled) {
    if (auto *engine = fromHandle(handle))
        engine->setMetronomeEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsMetronomeEnabled(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->isMetronomeEnabled() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetBpm(JNIEnv *,
                                                                                    jobject,
                                                                                    jlong handle,
                                                                                    jdouble bpm) {
    if (auto *engine = fromHandle(handle))
        engine->setBpm(static_cast<double>(bpm));
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetBpm(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->bpm();
    return 120.0;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTimeSignature(
    JNIEnv *, jobject, jlong handle, jint numerator, jint denominator) {
    if (auto *engine = fromHandle(handle))
        engine->setTimeSignature(static_cast<int>(numerator), static_cast<int>(denominator));
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMetronomeGain(
    JNIEnv *, jobject, jlong handle, jfloat gain) {
    if (auto *engine = fromHandle(handle))
        engine->setMetronomeGain(static_cast<float>(gain));
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterGainDb(
    JNIEnv *, jobject, jlong handle, jfloat gainDb) {
    if (auto *engine = fromHandle(handle))
        engine->setMasterGainDb(static_cast<float>(gainDb));
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetPlayheadFrames(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(engine->playheadFrames());
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRecordedFrames(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(engine->recordedFrames());
    return 0;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetBarBeatTick(JNIEnv *env, jobject, jlong handle) {
    const auto position = fromHandle(handle) != nullptr ? fromHandle(handle)->barBeatTick()
                                                        : std::array<std::int32_t, 3>{1, 1, 0};
    jintArray result = env->NewIntArray(3);
    if (result == nullptr)
        return nullptr;
    env->SetIntArrayRegion(result, 0, 3, position.data());
    return result;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetMasterPeaks(JNIEnv *env, jobject, jlong handle) {
    const auto peaks = fromHandle(handle) != nullptr ? fromHandle(handle)->masterPeaks()
                                                     : std::array<float, 2>{0.0F, 0.0F};
    jfloatArray result = env->NewFloatArray(2);
    if (result == nullptr)
        return nullptr;
    env->SetFloatArrayRegion(result, 0, 2, peaks.data());
    return result;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsTransportActive(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->isTransportActive() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeHasOutputStreamError(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->hasOutputStreamError() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRawInputPeakLeft(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->rawInputPeakLeft();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRawInputPeakRight(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->rawInputPeakRight();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRoutedPeak(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->routedPeak();
    return 0.0F;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetChannelDifference(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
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
    if (auto *engine = fromHandle(handle))
        return engine->channelDuplicationDetected() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetInputStreamDiagnostics(JNIEnv *env, jobject,
                                                                     jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        const std::string diagnostics = engine->inputStreamDiagnostics();
        return env->NewStringUTF(diagnostics.c_str());
    }
    return env->NewStringUTF("Audio engine unavailable");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetRecordingError(JNIEnv *env, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        const std::string error = engine->recordingError();
        return env->NewStringUTF(error.c_str());
    }
    return env->NewStringUTF("Audio engine unavailable");
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetEstimatedLatencyMs(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->estimatedLatencyMs();
    return 0.0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetCaptureOverrunCount(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(engine->captureOverrunCount());
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetPlaybackUnderrunCount(JNIEnv *, jobject,
                                                                    jlong handle) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(engine->playbackUnderrunCount());
    return 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsRecordingActive(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->isRecordingActive() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsPlaybackActive(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->isPlaybackActive() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeSetManualLatencyOffsetMs(JNIEnv *, jobject, jlong handle,
                                                                    jfloat offsetMs) {
    if (auto *engine = fromHandle(handle))
        engine->setManualLatencyOffsetMs(offsetMs);
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetAutoLatencyEnabled(
    JNIEnv *, jobject, jlong handle, jboolean enabled) {
    if (auto *engine = fromHandle(handle))
        engine->setAutoLatencyEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsAutoLatencyEnabled(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->isAutoLatencyEnabled() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetAutoLatencyOffsetFrames(JNIEnv *, jobject,
                                                                      jlong handle) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(engine->autoLatencyOffsetFrames());
    return 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeIsAutoLatencyAvailable(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->autoLatencyAvailable() ? JNI_TRUE : JNI_FALSE;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTotalLatencyOffsetFrames(JNIEnv *, jobject,
                                                                       jlong handle) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(engine->totalLatencyOffsetFrames());
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL Java_com_daw_audio_AudioEngineBridge_nativeComputeClipStartFrame(
    JNIEnv *, jobject, jlong handle, jlong engineFrameAtRecordStart) {
    if (auto *engine = fromHandle(handle))
        return static_cast<jlong>(
            engine->computeClipStartFrame(static_cast<std::int64_t>(engineFrameAtRecordStart)));
    return engineFrameAtRecordStart;
}

// --- Spec 005/006: multitrack clips, realtime mix and offline export -----------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeClearTrackClips(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (auto *engine = fromHandle(handle))
        engine->clearTrackClips(static_cast<std::int32_t>(trackIndex));
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeRetireTrack(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (auto *engine = fromHandle(handle)) {
        engine->retireTrack(static_cast<std::int32_t>(trackIndex));
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeAddTrackClip(
    JNIEnv *env, jobject, jlong handle, jint trackIndex, jlong clipId, jstring filePath,
    jlong startFrame, jlong trimStartFrames, jlong lengthFrames) {
    auto *engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    try {
        const std::string path = copyString(env, filePath);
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
    jlong trimStartFrames, jlong lengthFrames) {
    auto *engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    return engine->updateTrackClip(
               static_cast<std::int32_t>(trackIndex), static_cast<std::int64_t>(clipId),
               static_cast<std::int64_t>(startFrame), static_cast<std::int64_t>(trimStartFrames),
               static_cast<std::int64_t>(lengthFrames))
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeRemoveTrackClip(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jlong clipId) {
    auto *engine = fromHandle(handle);
    if (engine == nullptr)
        return JNI_FALSE;
    return engine->removeTrackClip(static_cast<std::int32_t>(trackIndex),
                                   static_cast<std::int64_t>(clipId))
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackMixParams(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jfloat gain, jfloat pan, jboolean muted,
    jboolean solo) {
    if (auto *engine = fromHandle(handle)) {
        engine->setTrackMixParams(static_cast<std::int32_t>(trackIndex), gain, pan,
                                  muted == JNI_TRUE, solo == JNI_TRUE);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterGain(
    JNIEnv *, jobject, jlong handle, jfloat gain) {
    if (auto *engine = fromHandle(handle))
        engine->setMasterGain(gain);
}

// --- Spec 008: real-time channel EQ and master limiter --------------------------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackEqParams(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jboolean enabled, jboolean hpfEnabled,
    jfloat hpfFreqHz, jfloat lowGainDb, jfloat midGainDb, jfloat midFreqHz, jfloat highGainDb) {
    if (auto *engine = fromHandle(handle)) {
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
    if (auto *engine = fromHandle(handle)) {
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
    if (auto *engine = fromHandle(handle))
        return engine->masterGainReductionDb();
    return 0.0F;
}

// --- Spec 009: master send reverb ------------------------------------------------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackReverbSend(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jfloat send) {
    if (auto *engine = fromHandle(handle)) {
        engine->setTrackReverbSend(static_cast<std::int32_t>(trackIndex), send);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetTrackRole(
    JNIEnv *, jobject, jlong handle, jint trackIndex, jint role) {
    if (auto *engine = fromHandle(handle)) {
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
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_daw_audio_AudioEngineBridge_nativeApplyStylePreset(
    JNIEnv *env, jobject, jlong handle, jfloatArray dynamicArray, jfloatArray unmaskArray,
    jfloatArray reverbArray, jboolean dynamicEnabled, jboolean unmaskEnabled, jint mode,
    jboolean reverbEnabled) {
    auto *engine = fromHandle(handle);
    if (engine == nullptr || dynamicArray == nullptr || unmaskArray == nullptr ||
        reverbArray == nullptr)
        return JNI_FALSE;
    const auto copyArray = [env](jfloatArray array, std::vector<float> &out) {
        const jsize size = env->GetArrayLength(array);
        out.resize(static_cast<std::size_t>(size));
        if (size > 0)
            env->GetFloatArrayRegion(array, 0, size, out.data());
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return false;
        }
        return true;
    };
    std::vector<float> dynamic, unmask, reverb;
    if (!copyArray(dynamicArray, dynamic) || !copyArray(unmaskArray, unmask) ||
        !copyArray(reverbArray, reverb))
        return JNI_FALSE;
    return engine->applyStylePreset(dynamic, unmask, reverb, dynamicEnabled == JNI_TRUE,
                                    unmaskEnabled == JNI_TRUE, mode, reverbEnabled == JNI_TRUE)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetUnmaskReductionDb(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->unmaskReductionDb();
    return 0.0F;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetStyleDynamicEq(
    JNIEnv *env, jobject, jlong handle, jboolean enabled, jfloatArray freqs, jfloatArray qs,
    jfloatArray thresholds, jfloatArray ratios, jfloatArray attacks, jfloatArray releases,
    jfloatArray depths, jint count) {
    if (auto *engine = fromHandle(handle)) {
        std::vector<dsp::DynamicBandConfig> bands(count > 0 ? count : 0);
        for (int i = 0; i < count && i < static_cast<int>(dsp::DynamicBiquadEQ::kMaxBands); ++i) {
            dsp::DynamicBandConfig &b = bands[static_cast<std::size_t>(i)];
            if (freqs) {
                jfloat v;
                env->GetFloatArrayRegion(freqs, i, 1, &v);
                b.frequencyHz = v;
            }
            if (qs) {
                jfloat v;
                env->GetFloatArrayRegion(qs, i, 1, &v);
                b.q = v;
            }
            if (thresholds) {
                jfloat v;
                env->GetFloatArrayRegion(thresholds, i, 1, &v);
                b.thresholdDb = v;
            }
            if (ratios) {
                jfloat v;
                env->GetFloatArrayRegion(ratios, i, 1, &v);
                b.ratio = v;
            }
            if (attacks) {
                jfloat v;
                env->GetFloatArrayRegion(attacks, i, 1, &v);
                b.attackMs = v;
            }
            if (releases) {
                jfloat v;
                env->GetFloatArrayRegion(releases, i, 1, &v);
                b.releaseMs = v;
            }
            if (depths) {
                jfloat v;
                env->GetFloatArrayRegion(depths, i, 1, &v);
                b.depthDb = v;
            }
            b.isActive = true;
        }
        engine->setStyleDynamicEq(enabled == JNI_TRUE, bands.data(),
                                  count > 0 ? static_cast<std::size_t>(count) : 0);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetStyleUnmasking(
    JNIEnv *env, jobject, jlong handle, jint mode, jfloatArray staticFreqs, jfloatArray staticGains,
    jfloatArray staticQs, jint staticCount, jfloatArray sideFreqs, jfloatArray sideQs,
    jfloatArray sideThresholds, jfloatArray sideRatios, jfloatArray sideAttacks,
    jfloatArray sideReleases, jfloatArray sideMaxReductions, jint sideCount) {
    if (auto *engine = fromHandle(handle)) {
        std::vector<dsp::StaticCarveBand> staticBands(staticCount > 0 ? staticCount : 0);
        for (int i = 0; i < staticCount && i < static_cast<int>(dsp::SidechainUnmasker::kMaxBands);
             ++i) {
            dsp::StaticCarveBand &b = staticBands[static_cast<std::size_t>(i)];
            if (staticFreqs) {
                jfloat v;
                env->GetFloatArrayRegion(staticFreqs, i, 1, &v);
                b.frequencyHz = v;
            }
            if (staticGains) {
                jfloat v;
                env->GetFloatArrayRegion(staticGains, i, 1, &v);
                b.gainDb = v;
            }
            if (staticQs) {
                jfloat v;
                env->GetFloatArrayRegion(staticQs, i, 1, &v);
                b.q = v;
            }
            b.isActive = true;
        }
        std::vector<dsp::SidechainBandConfig> sideBands(sideCount > 0 ? sideCount : 0);
        for (int i = 0; i < sideCount && i < static_cast<int>(dsp::SidechainUnmasker::kMaxBands);
             ++i) {
            dsp::SidechainBandConfig &b = sideBands[static_cast<std::size_t>(i)];
            if (sideFreqs) {
                jfloat v;
                env->GetFloatArrayRegion(sideFreqs, i, 1, &v);
                b.frequencyHz = v;
            }
            if (sideQs) {
                jfloat v;
                env->GetFloatArrayRegion(sideQs, i, 1, &v);
                b.q = v;
            }
            if (sideThresholds) {
                jfloat v;
                env->GetFloatArrayRegion(sideThresholds, i, 1, &v);
                b.thresholdDb = v;
            }
            if (sideRatios) {
                jfloat v;
                env->GetFloatArrayRegion(sideRatios, i, 1, &v);
                b.ratio = v;
            }
            if (sideAttacks) {
                jfloat v;
                env->GetFloatArrayRegion(sideAttacks, i, 1, &v);
                b.attackMs = v;
            }
            if (sideReleases) {
                jfloat v;
                env->GetFloatArrayRegion(sideReleases, i, 1, &v);
                b.releaseMs = v;
            }
            if (sideMaxReductions) {
                jfloat v;
                env->GetFloatArrayRegion(sideMaxReductions, i, 1, &v);
                b.maxReductionDb = v;
            }
            b.isActive = true;
        }
        engine->setStyleUnmasking(
            mode, staticBands.data(), staticCount > 0 ? static_cast<std::size_t>(staticCount) : 0,
            sideBands.data(), sideCount > 0 ? static_cast<std::size_t>(sideCount) : 0);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetStyleSmartReverb(
    JNIEnv *, jobject, jlong handle, jboolean enabled, jfloat wetHpfFreqHz, jfloat wetLpfFreqHz,
    jfloat preDelayMs, jfloat duckThresholdDb, jfloat duckRatio, jfloat duckAttackMs,
    jfloat duckReleaseMs, jfloat decayTime, jfloat damping, jfloat wetGainDb, jfloat dryGainDb) {
    if (auto *engine = fromHandle(handle)) {
        engine->setStyleSmartReverb(enabled == JNI_TRUE, wetHpfFreqHz, wetLpfFreqHz, preDelayMs,
                                    duckThresholdDb, duckRatio, duckAttackMs, duckReleaseMs,
                                    decayTime, damping, wetGainDb, dryGainDb);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetStyleIntensity(
    JNIEnv *, jobject, jlong handle, jfloat intensity) {
    if (auto *engine = fromHandle(handle)) {
        engine->setStyleIntensity(intensity);
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetStyleBypass(
    JNIEnv *, jobject, jlong handle, jboolean bypass) {
    if (auto *engine = fromHandle(handle)) {
        engine->setStyleBypass(bypass == JNI_TRUE);
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetStyleDynamicReductions(JNIEnv *env, jobject,
                                                                     jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        auto vals = engine->styleDynamicReductions();
        jfloatArray arr = env->NewFloatArray(static_cast<jsize>(vals.size()));
        if (arr) {
            env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(vals.size()), vals.data());
        }
        return arr;
    }
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetStyleUnmaskReductions(JNIEnv *env, jobject,
                                                                    jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        auto vals = engine->styleUnmaskReductions();
        jfloatArray arr = env->NewFloatArray(static_cast<jsize>(vals.size()));
        if (arr) {
            env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(vals.size()), vals.data());
        }
        return arr;
    }
    return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetStyleUnmaskChannelReductions(JNIEnv *env, jobject,
                                                                           jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        const auto vals = engine->styleUnmaskChannelReductions();
        jfloatArray arr = env->NewFloatArray(static_cast<jsize>(vals.size()));
        if (arr)
            env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(vals.size()), vals.data());
        return arr;
    }
    return nullptr;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTrackTelemetryGeneration(JNIEnv *, jobject,
                                                                       jlong handle,
                                                                       jint trackIndex) {
    if (auto *engine = fromHandle(handle)) {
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
    if (auto *engine = fromHandle(handle)) {
        const auto vals =
            engine->trackDynamicReductions(trackIndex, static_cast<std::uint64_t>(trackId));
        jfloatArray arr = env->NewFloatArray(static_cast<jsize>(vals.size()));
        if (arr)
            env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(vals.size()), vals.data());
        return arr;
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
    const auto size = static_cast<jsize>(pairs.size());
    auto result = env->NewFloatArray(size);
    if (result) {
        env->SetFloatArrayRegion(result, 0, size, pairs.data());
    }
    return result;
}
} // namespace

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetTrackStyleDynamicTelemetry(JNIEnv *env, jobject,
                                                                         jlong handle,
                                                                         jint trackIndex,
                                                                         jlong trackId) {
    auto *engine = fromHandle(handle);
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
    auto *engine = fromHandle(handle);
    dsp::ReductionFrame frame{};
    if (engine && engine->readKeysReductionFrame(frame)) {
        return detectorTelemetryArray(env, frame.unmaskDetector, frame.unmask);
    }
    return nullptr;
}

extern "C" JNIEXPORT jint JNICALL Java_com_daw_audio_AudioEngineBridge_nativeReadSpectrumSamples(
    JNIEnv *env, jobject, jlong handle, jfloatArray buffer) {
    if (!buffer)
        return 0;
    if (auto *engine = fromHandle(handle)) {
        const jsize len = env->GetArrayLength(buffer);
        std::vector<float> tmp(len);
        const std::size_t read =
            engine->readSpectrumSamples(tmp.data(), static_cast<std::size_t>(len));
        env->SetFloatArrayRegion(buffer, 0, static_cast<jsize>(read), tmp.data());
        return static_cast<jint>(read);
    }
    return 0;
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetAnalysisCounters(JNIEnv *env, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        const auto counters = engine->analysisCounters();
        jlongArray arr = env->NewLongArray(static_cast<jsize>(counters.size()));
        if (arr) {
            env->SetLongArrayRegion(arr, 0, static_cast<jsize>(counters.size()), counters.data());
        }
        return arr;
    }
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetSpectrumTrackIndex(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (auto *engine = fromHandle(handle)) {
        engine->setSpectrumTrackIndex(static_cast<std::int32_t>(trackIndex));
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetAnalysisTrackIndex(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (auto *engine = fromHandle(handle)) {
        engine->setAnalysisTrackIndex(static_cast<std::int32_t>(trackIndex));
    }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetSpectrumFrameStamp(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->spectrumFrameStamp());
    }
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetSpectrumFrameNumber(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->spectrumFrameStamp());
    }
    return 0;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeGetSpectrumDropCount(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        return static_cast<jlong>(engine->spectrumDropCount());
    }
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_daw_audio_AudioEngineBridge_nativeResetSpectrumBuffer(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle)) {
        engine->requestSpectrumReset();
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL Java_com_daw_audio_AudioEngineBridge_nativeComputeSpectrum(
    JNIEnv *env, jobject, jlong handle, jfloatArray samples, jint sampleRate) {
    if (!samples)
        return nullptr;
    const jsize len = env->GetArrayLength(samples);
    std::vector<float> input(len);
    env->GetFloatArrayRegion(samples, 0, len, input.data());

    // Downmix stereo interleaved to mono.
    const std::size_t frames = static_cast<std::size_t>(len) / 2;
    std::vector<float> mono(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        mono[i] = 0.5f * (input[2 * i] + input[2 * i + 1]);
    }

    dsp::FftAnalyzer::Config cfg;
    cfg.fftSize = 4096;
    cfg.hopSize = 1024;
    cfg.sampleRate = sampleRate > 0 ? sampleRate : 48000;
    dsp::FftAnalyzer analyzer(cfg);
    std::vector<float> spectrum = analyzer.computeLtas(mono.data(), mono.size());

    if (auto *engine = fromHandle(handle)) {
        engine->notifySpectrumComputed();
    }

    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(spectrum.size()));
    if (arr) {
        env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(spectrum.size()), spectrum.data());
    }
    return arr;
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetMasterReverbParams(
    JNIEnv *, jobject, jlong handle, jboolean enabled, jfloat roomSize, jfloat damping,
    jfloat width, jfloat returnGain) {
    if (auto *engine = fromHandle(handle)) {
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
    jdoubleArray freqsHz) {
    if (freqsHz == nullptr) {
        return nullptr;
    }
    const jsize count = env->GetArrayLength(freqsHz);
    if (count <= 0) {
        return env->NewFloatArray(0);
    }
    std::vector<jdouble> freqs(static_cast<std::size_t>(count));
    env->GetDoubleArrayRegion(freqsHz, 0, count, freqs.data());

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

    jfloatArray result = env->NewFloatArray(static_cast<jsize>(curve.size()));
    if (result == nullptr || curve.empty()) {
        return result;
    }
    env->SetFloatArrayRegion(result, 0, static_cast<jsize>(curve.size()), curve.data());
    return result;
}

extern "C" JNIEXPORT jfloatArray JNICALL Java_com_daw_audio_AudioEngineBridge_nativeGetTrackPeaks(
    JNIEnv *env, jobject, jlong handle, jint count) {
    const auto *engine = fromHandle(handle);
    const auto allPeaks =
        engine != nullptr ? engine->trackPeaks() : std::array<float, dsp::kMaxTracks>{};
    const jint requested = std::clamp<jint>(count, 0, static_cast<jint>(dsp::kMaxTracks));
    jfloatArray result = env->NewFloatArray(requested);
    if (result == nullptr)
        return nullptr;
    if (requested > 0)
        env->SetFloatArrayRegion(result, 0, requested, allPeaks.data());
    return result;
}

extern "C" JNIEXPORT jstring JNICALL Java_com_daw_audio_AudioEngineBridge_nativeExportMixToWav(
    JNIEnv *env, jobject, jlong handle, jobjectArray wavPaths, jlongArray startFrames,
    jlongArray trimStartFrames, jlongArray lengthFrames, jfloatArray gains, jfloatArray pans,
    jbooleanArray muted, jbooleanArray solo, jfloat masterGain, jstring outputWavPath,
    jint formatId, jbooleanArray eqEnabled, jbooleanArray eqHpfEnabled, jfloatArray eqHpfFreqHz,
    jfloatArray eqLowGainDb, jfloatArray eqMidGainDb, jfloatArray eqMidFreqHz,
    jfloatArray eqHighGainDb, jboolean limiterEnabled, jfloat limiterCeilingDb,
    jfloat limiterReleaseMs, jfloatArray reverbSends, jintArray trackRoles, jintArray trackIndices,
    jboolean reverbEnabled, jfloat reverbRoomSize, jfloat reverbDamping, jfloat reverbWidth,
    jfloat reverbReturnGain, jlong exportStartFrame, jlong exportEndFrame, jboolean autoRange) {
    const auto jniError = [env](const std::string &message) {
        return env->NewStringUTF(("ERROR|" + message).c_str());
    };

    if (wavPaths == nullptr || startFrames == nullptr || trimStartFrames == nullptr ||
        lengthFrames == nullptr || gains == nullptr || pans == nullptr || muted == nullptr ||
        solo == nullptr || outputWavPath == nullptr || trackRoles == nullptr ||
        trackIndices == nullptr) {
        return jniError("Missing export arguments");
    }
    if (formatId != 0 && formatId != 1) {
        return jniError("Unsupported WAV export format");
    }

    const jsize count = env->GetArrayLength(wavPaths);
    if (count <= 0 || env->GetArrayLength(startFrames) != count ||
        env->GetArrayLength(trimStartFrames) != count ||
        env->GetArrayLength(lengthFrames) != count || env->GetArrayLength(gains) != count ||
        env->GetArrayLength(pans) != count || env->GetArrayLength(muted) != count ||
        env->GetArrayLength(solo) != count || env->GetArrayLength(trackRoles) != count ||
        env->GetArrayLength(trackIndices) != count) {
        return jniError("Export arrays must have the same non-zero length");
    }

    try {
        std::vector<jlong> starts(static_cast<std::size_t>(count));
        std::vector<jlong> trims(static_cast<std::size_t>(count));
        std::vector<jlong> lengths(static_cast<std::size_t>(count));
        std::vector<jfloat> gainValues(static_cast<std::size_t>(count));
        std::vector<jfloat> panValues(static_cast<std::size_t>(count));
        std::vector<jboolean> mutedValues(static_cast<std::size_t>(count));
        std::vector<jboolean> soloValues(static_cast<std::size_t>(count));
        std::vector<jint> roleValues(static_cast<std::size_t>(count));
        std::vector<jint> trackIndexValues(static_cast<std::size_t>(count));
        env->GetIntArrayRegion(trackIndices, 0, count, trackIndexValues.data());
        env->GetIntArrayRegion(trackRoles, 0, count, roleValues.data());
        env->GetLongArrayRegion(startFrames, 0, count, starts.data());
        env->GetLongArrayRegion(trimStartFrames, 0, count, trims.data());
        env->GetLongArrayRegion(lengthFrames, 0, count, lengths.data());
        env->GetFloatArrayRegion(gains, 0, count, gainValues.data());
        env->GetFloatArrayRegion(pans, 0, count, panValues.data());
        env->GetBooleanArrayRegion(muted, 0, count, mutedValues.data());
        env->GetBooleanArrayRegion(solo, 0, count, soloValues.data());

        // Spec 009: optional per-track reverb sends (null -> zeros), read before the
        // spec assembly below uses them.
        std::vector<jfloat> sendValues(static_cast<std::size_t>(count), 0.0F);
        if (reverbSends != nullptr && env->GetArrayLength(reverbSends) == count) {
            env->GetFloatArrayRegion(reverbSends, 0, count, sendValues.data());
        }

        // Spec 008: per-track EQ parameters for the offline mixdown. The arrays are
        // optional (legacy Kotlin callers may pass null), a null degrades to a bypass.
        const bool hasEq = eqEnabled != nullptr && eqHpfEnabled != nullptr &&
                           eqHpfFreqHz != nullptr && eqLowGainDb != nullptr &&
                           eqMidGainDb != nullptr && eqMidFreqHz != nullptr &&
                           eqHighGainDb != nullptr;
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
            env->GetBooleanArrayRegion(eqHpfEnabled, 0, count, eqHpfEnabledValues.data());
            env->GetFloatArrayRegion(eqHpfFreqHz, 0, count, eqHpfFreqValues.data());
            env->GetFloatArrayRegion(eqLowGainDb, 0, count, eqLowGainValues.data());
            env->GetFloatArrayRegion(eqMidGainDb, 0, count, eqMidGainValues.data());
            env->GetFloatArrayRegion(eqMidFreqHz, 0, count, eqMidFreqValues.data());
            env->GetFloatArrayRegion(eqHighGainDb, 0, count, eqHighGainValues.data());
        }

        std::vector<dsp::MixdownTrackSpec> specs;
        specs.reserve(static_cast<std::size_t>(count));
        for (jsize index = 0; index < count; ++index) {
            auto pathString = static_cast<jstring>(env->GetObjectArrayElement(wavPaths, index));
            if (pathString == nullptr) {
                return jniError("An export track has no WAV path");
            }
            std::string path = copyString(env, pathString);
            env->DeleteLocalRef(pathString);
            if (path.empty()) {
                return jniError("An export track has an empty WAV path");
            }

            const auto slot = static_cast<std::size_t>(index);
            if (trackIndexValues[slot] < 0 ||
                trackIndexValues[slot] >= static_cast<jint>(dsp::kMaxTracks)) {
                return jniError("Invalid export track index");
            }
            dsp::MixdownTrackSpec spec;
            spec.trackIndex = static_cast<std::size_t>(trackIndexValues[slot]);
            spec.wavPath = std::move(path);
            spec.params.gain = gainValues[slot];
            spec.params.pan = panValues[slot];
            spec.params.muted = mutedValues[slot] == JNI_TRUE;
            spec.params.solo = soloValues[slot] == JNI_TRUE;
            spec.startFrame = static_cast<std::size_t>(
                std::max<std::int64_t>(0, static_cast<std::int64_t>(starts[slot])));
            spec.trimStartFrames = static_cast<std::size_t>(
                std::max<std::int64_t>(0, static_cast<std::int64_t>(trims[slot])));
            spec.lengthFrames = static_cast<std::size_t>(
                std::max<std::int64_t>(0, static_cast<std::int64_t>(lengths[slot])));
            if (hasEq) {
                spec.eq.enabled = eqEnabledValues[slot] == JNI_TRUE;
                spec.eq.hpfEnabled = eqHpfEnabledValues[slot] == JNI_TRUE;
                spec.eq.hpfFreqHz = eqHpfFreqValues[slot];
                spec.eq.lowGainDb = eqLowGainValues[slot];
                spec.eq.midGainDb = eqMidGainValues[slot];
                spec.eq.midFreqHz = eqMidFreqValues[slot];
                spec.eq.highGainDb = eqHighGainValues[slot];
            }
            spec.reverbSend = sendValues[slot];
            const jint role = roleValues[slot];
            spec.role = role >= static_cast<jint>(dsp::TrackRole::Vocal) &&
                                role <= static_cast<jint>(dsp::TrackRole::Other)
                            ? static_cast<dsp::TrackRole>(role)
                            : dsp::TrackRole::Other;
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

        // Spec 009: master reverb parameters for the offline mixdown; the per-track
        // send values were read above.
        dsp::ReverbParams reverbParams;
        reverbParams.enabled = reverbEnabled == JNI_TRUE;
        reverbParams.roomSize = reverbRoomSize;
        reverbParams.damping = reverbDamping;
        reverbParams.width = reverbWidth;
        reverbParams.returnGain = reverbReturnGain;

        // Spec 013.1: the export range; legacy callers pass autoRange = true and
        // the frame values are ignored on the native side.
        dsp::ExportRange range;
        range.autoRange = autoRange == JNI_TRUE;
        range.startFrame = std::max<std::int64_t>(0, static_cast<std::int64_t>(exportStartFrame));
        range.endFrame = std::max<std::int64_t>(0, static_cast<std::int64_t>(exportEndFrame));

        // Spec 014: the export consumes the same roles, Dynamic EQ / unmasking bands and
        // SmartReverb snapshot as the live callback. A legacy/unavailable handle stays a
        // plain mixdown instead of silently applying a different processing chain.
        dsp::SmartReverbParams smartReverbParams{};
        float styleIntensity = 1.0F;
        bool styleBypass = false;
        if (auto *engine = fromHandle(handle)) {
            engine->applyStyleToMixdown(specs, smartReverbParams);
            styleIntensity = engine->styleIntensity();
            styleBypass = engine->styleBypass();
            reverbParams = smartReverbParams.masterReverb;
        }

        const dsp::MixdownResult result = dsp::exportMixToWav(
            specs, outputPath, format, masterGain, 1024, limiterParams, reverbParams, range,
            smartReverbParams, styleIntensity, styleBypass);
        if (!result.ok) {
            return jniError(result.error.empty() ? "Offline mixdown failed" : result.error);
        }

        const std::string response = "OK|" + std::to_string(result.framesWritten) + "|" +
                                     std::to_string(result.peakLinear) + "|" + outputPath + "|" +
                                     std::to_string(result.sampleRate);
        return env->NewStringUTF(response.c_str());
    } catch (const std::exception &error) {
        return jniError(error.what());
    } catch (...) {
        return jniError("Offline mixdown failed");
    }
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
    JNIEnv *env, jobject, jstring srcPath, jstring dstPath, jint targetSampleRate) {
    const auto failure = [&env](dsp::WavImportError code) {
        const jintArray result = env->NewIntArray(1);
        if (result == nullptr)
            return result;
        const jint value = static_cast<jint>(code);
        env->SetIntArrayRegion(result, 0, 1, &value);
        return result;
    };

    if (srcPath == nullptr || dstPath == nullptr) {
        return failure(dsp::WavImportError::FileNotFound);
    }
    const std::string source = copyString(env, srcPath);
    const std::string destination = copyString(env, dstPath);
    if (source.empty() || destination.empty()) {
        return failure(dsp::WavImportError::FileNotFound);
    }

    const dsp::WavImportResult result =
        dsp::importAndNormalize(std::filesystem::path(source), std::filesystem::path(destination),
                                static_cast<std::uint32_t>(targetSampleRate));
    if (!result.ok) {
        return failure(result.errorCode);
    }

    jintArray response = env->NewIntArray(5);
    if (response == nullptr)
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
    return response;
}
