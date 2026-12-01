#include "AudioEngine.h"

#include <jni.h>

#include <cstdint>
#include <memory>
#include <string>

namespace {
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
    JNIEnv *env, jobject, jlong handle, jstring filePath, jint inputSource) {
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
        return engine->startRecording(path, source) ? JNI_TRUE : JNI_FALSE;
    } catch (...) {
        engine->stopRecording();
        return JNI_FALSE;
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_daw_audio_AudioEngineBridge_nativeSetInputDeviceId(
    JNIEnv *, jobject, jlong handle, jint deviceId) {
    if (auto *engine = fromHandle(handle))
        engine->setInputDeviceId(deviceId);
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
Java_com_daw_audio_AudioEngineBridge_nativeGetInputPeak(JNIEnv *, jobject, jlong handle) {
    if (auto *engine = fromHandle(handle))
        return engine->inputPeak();
    return 0.0F;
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
