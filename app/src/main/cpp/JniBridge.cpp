#include "AudioEngine.h"

#include <jni.h>

#include <cstdint>
#include <memory>
#include <string>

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
    jint captureProfile, jboolean allowDuplicatedCapture) {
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
        return engine->startRecording(path, source, inputDeviceId, captureProfile,
                                      allowDuplicatedCapture == JNI_TRUE)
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
