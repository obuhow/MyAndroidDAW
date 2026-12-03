#include "AudioEngine.h"

#include "dsp/OfflineMixdown.h"

#include <jni.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <memory>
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
} // namespace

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

// --- Spec 005/006: multitrack clips, realtime mix and offline export -----------------

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeClearTrackClips(
    JNIEnv *, jobject, jlong handle, jint trackIndex) {
    if (auto *engine = fromHandle(handle))
        engine->clearTrackClips(static_cast<std::int32_t>(trackIndex));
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
    JNIEnv *env, jobject, jlong, jobjectArray wavPaths, jlongArray startFrames,
    jlongArray trimStartFrames, jlongArray lengthFrames, jfloatArray gains, jfloatArray pans,
    jbooleanArray muted, jbooleanArray solo, jfloat masterGain, jstring outputWavPath,
    jint formatId) {
    const auto jniError = [env](const std::string &message) {
        return env->NewStringUTF(("ERROR|" + message).c_str());
    };

    if (wavPaths == nullptr || startFrames == nullptr || trimStartFrames == nullptr ||
        lengthFrames == nullptr || gains == nullptr || pans == nullptr || muted == nullptr ||
        solo == nullptr || outputWavPath == nullptr) {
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
        env->GetArrayLength(solo) != count) {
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
        env->GetLongArrayRegion(startFrames, 0, count, starts.data());
        env->GetLongArrayRegion(trimStartFrames, 0, count, trims.data());
        env->GetLongArrayRegion(lengthFrames, 0, count, lengths.data());
        env->GetFloatArrayRegion(gains, 0, count, gainValues.data());
        env->GetFloatArrayRegion(pans, 0, count, panValues.data());
        env->GetBooleanArrayRegion(muted, 0, count, mutedValues.data());
        env->GetBooleanArrayRegion(solo, 0, count, soloValues.data());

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
            dsp::MixdownTrackSpec spec;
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
            specs.push_back(std::move(spec));
        }

        const std::string outputPath = copyString(env, outputWavPath);
        if (outputPath.empty()) {
            return jniError("Empty export output path");
        }
        const dsp::WavFormat format =
            formatId == 0 ? dsp::WavFormat::Pcm24 : dsp::WavFormat::Float32;
        const dsp::MixdownResult result =
            dsp::exportMixToWav(specs, outputPath, format, masterGain, 1024);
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
