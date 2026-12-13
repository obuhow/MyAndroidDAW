// Include the production entry points and their handle lookup in this host witness.
#include "JniBridge.cpp"

#include <cstdlib>
#include <iostream>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::cerr << "JNI witness failed at line " << __LINE__ << ": " << #condition << '\n';  \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

template <typename Function>
JNINativeMethod method(const char *name, const char *descriptor, Function function) {
    return {const_cast<char *>(name), const_cast<char *>(descriptor),
            reinterpret_cast<void *>(function)};
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " <Kotlin classpath> <witness work directory>\n";
        return 2;
    }
    std::string classPath = std::string("-Djava.class.path=") + argv[1];
    const std::filesystem::path workDir = argv[2];
    std::string libraryPath = "-Djava.library.path=" + workDir.string();
    JavaVMOption options[]{{classPath.data(), nullptr}, {libraryPath.data(), nullptr}};
    JavaVMInitArgs args{JNI_VERSION_1_8, 2, options, JNI_FALSE};
    JavaVM *vm = nullptr;
    JNIEnv *env = nullptr;
    CHECK(JNI_CreateJavaVM(&vm, reinterpret_cast<void **>(&env), &args) == JNI_OK);

    const auto bridge = env->FindClass("com/daw/audio/AudioEngineBridge");
    CHECK(bridge);
    const auto instanceField =
        env->GetStaticFieldID(bridge, "INSTANCE", "Lcom/daw/audio/AudioEngineBridge;");
    CHECK(instanceField);
    const auto instance = env->GetStaticObjectField(bridge, instanceField);
    const JNINativeMethod natives[]{
        method("nativeCreate", "()J", Java_com_daw_audio_AudioEngineBridge_nativeCreate),
        method("nativeBeginM5ResourceUpdate", "(J)Z",
               Java_com_daw_audio_AudioEngineBridge_nativeBeginM5ResourceUpdate),
        method("nativeFinishM5ResourceUpdate", "(JZZ)V",
               Java_com_daw_audio_AudioEngineBridge_nativeFinishM5ResourceUpdate),
        method("nativePublishM5ProjectContext", "(JLjava/lang/String;J)Z",
               Java_com_daw_audio_AudioEngineBridge_nativePublishM5ProjectContext),
        method("nativeUpdateTrackClip", "(JIJJJJ)Z",
               Java_com_daw_audio_AudioEngineBridge_nativeUpdateTrackClip),
        method("nativeSetTrackReverbSend", "(JIF)V",
               Java_com_daw_audio_AudioEngineBridge_nativeSetTrackReverbSend),
        method("nativeDestroy", "(J)V", Java_com_daw_audio_AudioEngineBridge_nativeDestroy),
        method("nativeClearTrackClips", "(JI)V",
               Java_com_daw_audio_AudioEngineBridge_nativeClearTrackClips),
        method("nativeAddTrackClip", "(JIJLjava/lang/String;JJJ)Z",
               Java_com_daw_audio_AudioEngineBridge_nativeAddTrackClip),
        method("nativeSetTrackMixParams", "(JIFFZZ)V",
               Java_com_daw_audio_AudioEngineBridge_nativeSetTrackMixParams),
    };
    CHECK(env->RegisterNatives(bridge, natives, static_cast<jint>(std::size(natives))) == JNI_OK);
    const auto create = env->GetMethodID(bridge, natives[0].name, natives[0].signature);
    const auto begin = env->GetMethodID(bridge, natives[1].name, natives[1].signature);
    const auto finish = env->GetMethodID(bridge, natives[2].name, natives[2].signature);
    const auto publish = env->GetMethodID(bridge, natives[3].name, natives[3].signature);
    const auto geometry = env->GetMethodID(bridge, natives[4].name, natives[4].signature);
    const auto send = env->GetMethodID(bridge, natives[5].name, natives[5].signature);
    const auto destroy = env->GetMethodID(bridge, natives[6].name, natives[6].signature);
    const auto clearClip = env->GetMethodID(bridge, natives[7].name, natives[7].signature);
    const auto addClip = env->GetMethodID(bridge, natives[8].name, natives[8].signature);
    const auto mix = env->GetMethodID(bridge, natives[9].name, natives[9].signature);
    const auto handle = env->CallLongMethod(instance, create);
    CHECK(handle != 0);
    const auto engine = fromHandle(handle);
    CHECK(engine && !engine->m5ProjectContext());
    const auto payload = std::make_shared<const daw::AudioEngine::ClipPayload>(
        std::vector<float>{0.125F, 0.25F, 0.5F, 0.75F}, 48000, 2, 2);
    const auto load = [&](daw::AudioEngine &target) {
        target.setTrackRole(0, dsp::TrackRole::Bass);
        target.setTrackRole(1, dsp::TrackRole::Vocal);
        CHECK(target.addPreparedClip(0, 1, payload, 10, 0, 2));
        CHECK(target.addPreparedClip(1, 2, payload, 10, 0, 2));
    };
    load(*engine);
    const auto id = env->NewStringUTF("project-witness");
    CHECK(env->CallBooleanMethod(instance, begin, handle) == JNI_TRUE);
    CHECK(env->CallBooleanMethod(instance, publish, handle, id, jlong{-1}) == JNI_FALSE);
    CHECK(env->CallBooleanMethod(instance, publish, handle, nullptr, jlong{1}) == JNI_FALSE);
    CHECK(env->CallBooleanMethod(instance, publish, handle, id, jlong{1}) == JNI_TRUE);
    CHECK(!engine->m5ProjectContext());
    env->CallVoidMethod(instance, finish, handle, JNI_TRUE, JNI_TRUE);
    const auto context = engine->m5ProjectContext().value();
    CHECK(context.projectId == "project-witness" && context.sessionGeneration == 1);

    using namespace dsp::m5;
    const auto captureOn = [&](daw::AudioEngine &target, const auto &state) {
        const M5RenderIdentity identity{.project = state.projectKey,
                                        .sourceRevision = state.sourceRevision,
                                        .settingsRevision = state.settingsRevision,
                                        .request = 1,
                                        .startSample = 10,
                                        .endSample = 12,
                                        .leadVocal = 1};
        return target.captureM5PreparationRequest(identity, state.projectId,
                                                  state.sessionGeneration, state.engineEpoch, 1,
                                                  M5PcmStream, 1);
    };
    const auto capture = [&](const auto &state) { return captureOn(*engine, state); };
    const auto original = capture(context);
    CHECK(original && original->engineEpoch == context.engineEpoch);
    CHECK(env->CallBooleanMethod(instance, geometry, handle, jint{0}, jlong{1}, jlong{11}, jlong{0},
                                 jlong{1}) == JNI_TRUE);
    const auto moved = engine->m5ProjectContext().value();
    CHECK(moved.sourceRevision > context.sourceRevision);
    CHECK(moved.settingsRevision == context.settingsRevision);
    CHECK(!capture(context) && capture(moved));
    env->CallVoidMethod(instance, send, handle, jint{0}, jfloat{0.75F});
    const auto settings = engine->m5ProjectContext().value();
    CHECK(settings.sourceRevision == moved.sourceRevision);
    CHECK(settings.settingsRevision > moved.settingsRevision);
    CHECK(!capture(moved) && capture(settings));

    const auto wavPath = workDir / "history.wav";
    dsp::WavWriter writer;
    const std::array<float, 4> samples{0.125F, 0.25F, 0.5F, 0.75F};
    CHECK(writer.open(wavPath, 48000, 2, dsp::WavFormat::Float32));
    CHECK(writer.writeFrames(samples.data(), 2) && writer.close());
    const auto wav = env->NewStringUTF(wavPath.c_str());
    auto prior = settings;
    for (const auto start : {jlong{10}, jlong{11}}) {
        CHECK(env->CallBooleanMethod(instance, begin, handle) == JNI_TRUE);
        env->CallVoidMethod(instance, clearClip, handle, jint{0});
        CHECK(!capture(prior));
        CHECK(env->CallBooleanMethod(instance, addClip, handle, jint{0}, jlong{1}, wav, start,
                                     jlong{0}, jlong{1}) == JNI_TRUE);
        env->CallVoidMethod(instance, finish, handle, JNI_TRUE, JNI_FALSE);
        const auto restored = engine->m5ProjectContext().value();
        CHECK(restored.sourceRevision > prior.sourceRevision);
        CHECK(restored.settingsRevision == prior.settingsRevision);
        const auto work = capture(restored);
        CHECK(!capture(prior) && work);
        std::array<float, 4> bass{};
        CHECK(work->sourcePcm->read(10, bass));
        CHECK(bass[static_cast<std::size_t>(start - 10) * 2] > 0.0F);
        CHECK(bass[static_cast<std::size_t>(11 - start) * 2] == 0.0F);
        prior = restored;
    }
    for (const auto gain : {jfloat{0.5F}, jfloat{1.0F}, jfloat{0.5F}}) {
        CHECK(env->CallBooleanMethod(instance, begin, handle) == JNI_TRUE);
        env->CallVoidMethod(instance, mix, handle, jint{0}, gain, jfloat{0}, JNI_FALSE, JNI_FALSE);
        env->CallVoidMethod(instance, finish, handle, JNI_TRUE, JNI_FALSE);
        const auto restored = engine->m5ProjectContext().value();
        CHECK(restored.settingsRevision > prior.settingsRevision);
        CHECK(restored.sourceRevision == prior.sourceRevision);
        CHECK(!capture(prior) && capture(restored));
        prior = restored;
    }
    env->CallVoidMethod(instance, destroy, handle);
    CHECK(!engine->m5ProjectContext() && !capture(prior));
    CHECK(env->CallBooleanMethod(instance, begin, handle) == JNI_FALSE);

    const auto reopenedHandle = env->CallLongMethod(instance, create);
    const auto reopened = fromHandle(reopenedHandle);
    CHECK(reopened);
    load(*reopened);
    CHECK(env->CallBooleanMethod(instance, begin, reopenedHandle) == JNI_TRUE);
    CHECK(env->CallBooleanMethod(instance, publish, reopenedHandle, id, jlong{1}) == JNI_TRUE);
    env->CallVoidMethod(instance, finish, reopenedHandle, JNI_TRUE, JNI_TRUE);
    const auto fresh = reopened->m5ProjectContext().value();
    CHECK(fresh.projectId == context.projectId &&
          fresh.sessionGeneration == context.sessionGeneration);
    CHECK(fresh.sourceRevision == context.sourceRevision &&
          fresh.settingsRevision == context.settingsRevision);
    CHECK(fresh.engineEpoch != original->engineEpoch);
    CHECK(!captureOn(*reopened, context) && captureOn(*reopened, fresh));
    env->CallVoidMethod(instance, destroy, reopenedHandle);
    CHECK(std::filesystem::remove(wavPath));
    CHECK(!env->ExceptionCheck());
    CHECK(vm->DestroyJavaVM() == JNI_OK);
    std::cout
        << "Kotlin JVM bridge / production JNI witness passed (history and engine recreation)\n";
}
