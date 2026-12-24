#include "AudioEngine.h"
#include "JniValidation.h"
#include "TemporaryPath.h"
#include "dsp/OfflineMixdown.h"
#include "dsp/WavFile.h"
#include "dsp/m5/Glue.h"
#include "dsp/m5/M5RenderPreparation.h"

#include <oboe/AudioStreamBuilder.h>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <semaphore>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace dsp::test {
extern void (*beforeWavWrite)(std::ostream &);
extern void (*beforeWavFlush)(std::ostream &);
extern thread_local std::function<void()> beforeNextPcmRead;
std::array<std::size_t, 2> measureCppAllocations(const std::function<void()> &);
} // namespace dsp::test
namespace daw::test {
extern void (*beforeOutputTelemetry)();
extern void (*beforeM5PcmRead)();
extern void (*outputWaitingForReaders)();
extern void (*beforeM5ActivationCommit)();
extern void (*afterTransportStartOperation)();
extern void (*beforeM5Render)(const dsp::m5::M5RenderWorkRequest &, const std::atomic_bool &);
extern void (*beforeM5WorkerCompletion)(const dsp::m5::M5StreamCompletion &);
extern void (*afterM5Capture)(const dsp::m5::M5RenderWorkRequest &);
extern thread_local std::function<void()> beforeM5VoiceAnalysis;
extern thread_local std::function<bool(std::int64_t)> beforeM5RenderPcmRead;
extern void (*beforeM5PublicationLock)();
extern void (*beforeM5DeferredCapture)();
extern void (*afterM5WorkerDelivery)();
extern void (*insideM5PublicationLock)();
extern void (*afterM5ShutdownInvalidation)();
extern void (*afterTransportCommandPublication)();
extern void (*afterRunningSeekPublication)();
} // namespace daw::test

namespace {
using Streams = oboe::AudioStreamBuilder;
std::binary_semaphore writeEntered(0);
std::binary_semaphore resumeWrite(0);
std::binary_semaphore telemetryEntered(0);
std::binary_semaphore resumeTelemetry(0);

void failIo(std::ostream &stream) { stream.setstate(std::ios::badbit); }
void pauseTelemetry() {
    telemetryEntered.release();
    resumeTelemetry.acquire();
}

class AudioEngineRecording : public testing::Test {
  protected:
    void SetUp() override {
        Streams::actualInputRate = 0;
        Streams::actualOutputRate = 0;
        Streams::failOutputStart = false;
        Streams::failOutputOpen = false;
        Streams::outputOpenAttempts = 0;
        engine = std::make_unique<daw::AudioEngine>();
    }

    void TearDown() override {
        engine.reset();
        dsp::test::beforeWavWrite = nullptr;
        dsp::test::beforeWavFlush = nullptr;
        daw::test::beforeOutputTelemetry = nullptr;
        daw::test::beforeM5PcmRead = nullptr;
        daw::test::outputWaitingForReaders = nullptr;
        Streams::input.reset();
        Streams::output.reset();
    }

    bool record(std::int64_t requestedFrame) {
        return recordAt(directory.path() / "take.wav", requestedFrame);
    }

    bool recordAt(const std::filesystem::path &path, std::int64_t requestedFrame = 0) {
        return engine->startRecording(path.string(), dsp::InputSource::MonoIn1, 1, 0, false, 1,
                                      requestedFrame);
    }

    void capture(int frames) {
        std::vector<float> input(static_cast<std::size_t>(frames) * 2);
        for (int i = 0; i < frames; ++i) {
            input[2 * i] = 0.25F;
            input[2 * i + 1] = -0.5F;
        }
        Streams::input->process(input.data(), frames);
    }

    void expectFailure(const char *reason, std::int64_t accepted, std::int64_t written,
                       std::int64_t lost = 0) {
        EXPECT_NE(engine->recordingError().find(reason), std::string::npos);
        EXPECT_EQ(engine->acceptedCaptureFrames(), accepted);
        EXPECT_EQ(engine->recordedFrames(), written);
        EXPECT_EQ(engine->lostCaptureFrames(), lost);
        EXPECT_FALSE(std::filesystem::exists(directory.path() / "take.wav"));
    }

    std::string makeClip(std::uint32_t rate) {
        const auto path = (directory.path() / (std::to_string(rate) + ".wav")).string();
        dsp::WavWriter writer;
        // Distinct amplitudes make replay of the preceding 1584 frames observable.
        std::array<float, 3168> samples{};
        std::fill(samples.begin(), samples.begin() + 1584, 0.125F);
        std::fill(samples.begin() + 1584, samples.end(), 0.375F);
        EXPECT_TRUE(writer.open(path, rate, 1, dsp::WavFormat::Pcm24));
        EXPECT_TRUE(writer.writeFrames(samples.data(), samples.size()));
        EXPECT_TRUE(writer.close());
        return path;
    }

    std::unique_ptr<daw::AudioEngine> engine;
    dsp::test::UniqueTempDirectory directory{"android_daw_recording"};
};

TEST_F(AudioEngineRecording, M5VoiceCalibrationMeasuresOnlyTheSelectedTrimmedVocalClip) {
    using dsp::m5::VoiceProfileIdentity;
    constexpr std::int64_t framesPerRegion = 57600;
    constexpr auto rate = 48000U;
    std::vector<float> pcm(3 * framesPerRegion * 2);
    for (std::int64_t frame = 0; frame < 2 * framesPerRegion; ++frame) {
        const auto frequency = frame < framesPerRegion ? 220.0 : 440.0;
        const auto wave = std::sin(2.0 * std::acos(-1.0) * frequency * frame / rate);
        pcm[2 * frame] = static_cast<float>(0.4 * wave);
        pcm[2 * frame + 1] = static_cast<float>(0.2 * wave);
    }
    const auto payload =
        std::make_shared<const daw::AudioEngine::ClipPayload>(pcm, rate, 2, pcm.size() / 2);
    engine->beginM5ResourceUpdate();
    ASSERT_TRUE(engine->publishM5ProjectContext("voice-calibration", 1));
    engine->setTrackRole(0, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(0, 10, payload, 500, 0, framesPerRegion));
    ASSERT_TRUE(engine->addPreparedClip(0, 20, payload, 500, framesPerRegion, framesPerRegion));
    ASSERT_TRUE(engine->addPreparedClip(0, 30, payload, 500, 2 * framesPerRegion, framesPerRegion));
    engine->setTrackRole(1, dsp::TrackRole::Keys);
    ASSERT_TRUE(engine->addPreparedClip(1, 10, payload, 500, 0, framesPerRegion));
    engine->finishM5ResourceUpdate(true, true);
    const auto context = engine->m5ProjectContext();
    ASSERT_TRUE(context);

    std::uint64_t pcmFingerprint = 0;
    const auto chest =
        engine->calibrateM5VoiceClip(*context, 0, 10, VoiceProfileIdentity::Chest, &pcmFingerprint);
    const auto falsetto =
        engine->calibrateM5VoiceClip(*context, 0, 20, VoiceProfileIdentity::Falsetto);
    ASSERT_TRUE(chest.ok) << chest.error;
    ASSERT_TRUE(falsetto.ok) << falsetto.error;
    EXPECT_EQ(chest.profile.identity, VoiceProfileIdentity::Chest);
    EXPECT_EQ(falsetto.profile.identity, VoiceProfileIdentity::Falsetto);
    EXPECT_NEAR(chest.profile.mu[0], 0.0, 0.02);
    EXPECT_NEAR(falsetto.profile.mu[0], 1.0, 0.02);
    EXPECT_EQ(chest.profile.sourceRevision, context->sourceRevision);
    EXPECT_EQ(falsetto.profile.sourceRevision, context->sourceRevision);
    EXPECT_GE(chest.profile.eligibleFrameCount, 100U);
    EXPECT_GE(falsetto.profile.eligibleFrameCount, 100U);
    EXPECT_TRUE(payload->matchesVoicePcm(0, framesPerRegion, pcmFingerprint));
    EXPECT_FALSE(payload->matchesVoicePcm(framesPerRegion, framesPerRegion, pcmFingerprint));
    EXPECT_FALSE(payload->matchesVoicePcm(0, payload->totalFrames + 1, pcmFingerprint));

    // Reopening with different PCM elsewhere in the WAV preserves this calibration.
    pcm[2 * framesPerRegion] = 0.25F;
    const daw::AudioEngine::ClipPayload changedOutside(pcm, rate, 2, pcm.size() / 2);
    EXPECT_TRUE(changedOutside.matchesVoicePcm(0, framesPerRegion, pcmFingerprint));
    // Replacing the same source interval can leave the downmix and geometry unchanged.
    std::swap(pcm[2], pcm[3]);
    const daw::AudioEngine::ClipPayload changedInside(pcm, rate, 2, pcm.size() / 2);
    EXPECT_FALSE(changedInside.matchesVoicePcm(0, framesPerRegion, pcmFingerprint));

    const auto quiet = engine->calibrateM5VoiceClip(*context, 0, 30, VoiceProfileIdentity::Chest);
    EXPECT_FALSE(quiet.ok);
    EXPECT_EQ(quiet.error, "insufficient eligible frames");
    EXPECT_FALSE(engine->calibrateM5VoiceClip(*context, 1, 10, VoiceProfileIdentity::Chest).ok);
    EXPECT_FALSE(engine->calibrateM5VoiceClip(*context, 0, 99, VoiceProfileIdentity::Chest).ok);
    EXPECT_FALSE(engine->calibrateM5VoiceClip(*context, -1, 10, VoiceProfileIdentity::Chest).ok);

    const auto after = engine->captureM5VoiceProfiles(*context);
    ASSERT_TRUE(after);
    EXPECT_FALSE(after->candidate.enabled);
    EXPECT_FALSE(after->candidate.chest.calibrated);
    EXPECT_TRUE(engine->updateTrackClip(0, 20, 500, 0, framesPerRegion));
    EXPECT_FALSE(engine->calibrateM5VoiceClip(*context, 0, 20, VoiceProfileIdentity::Falsetto).ok);
    const auto editedContext = engine->m5ProjectContext();
    ASSERT_TRUE(editedContext);
    const auto edited =
        engine->calibrateM5VoiceClip(*editedContext, 0, 20, VoiceProfileIdentity::Falsetto);
    ASSERT_TRUE(edited.ok) << edited.error;
    EXPECT_EQ(edited.profile.mu, chest.profile.mu);
    EXPECT_EQ(edited.profile.sigma, chest.profile.sigma);
    EXPECT_EQ(edited.profile.sourceRevision, editedContext->sourceRevision);

    using Engine = daw::AudioEngine;
    using Result = Engine::M5ConfigurationResult;
    const auto makeRequest = [](const Engine::M5ProjectContext &owner) {
        return Engine::M5ConfigurationRequest{
            .projectId = owner.projectId,
            .sessionGeneration = owner.sessionGeneration,
            .engineEpoch = owner.engineEpoch,
            .sourceRevision = owner.sourceRevision,
            .expectedSettingsRevision = owner.settingsRevision,
            .wireVersion = Engine::kM5ConfigurationWireVersion,
            .algorithmVersion = Engine::kM5PreparationAlgorithmVersion,
            .cacheVersion = dsp::m5::M5PcmStore::kFormatVersion,
            .enabled = false,
            .keysTailEnabled = false,
            .glue = {},
        };
    };
    auto request = makeRequest(*editedContext);
    const Engine::M5VoiceCalibrationInput input{
        .track = 0,
        .clipId = 10,
        .length = framesPerRegion,
        .fingerprint = pcmFingerprint,
        .eligibleFrames = static_cast<std::int64_t>(chest.diagnostics.eligibleFrames),
        .eligibleSpanSamples = chest.diagnostics.eligibleSpanSamples,
        .medians = chest.profile.mu,
        .scales = chest.profile.sigma,
    };
    request.voiceCalibration.emplace()[0] = input;
    request.requiredVoiceCalibrationMask = 1;
    request.voiceProfiles.mode = 1; // Authored Auto intent only.
    const auto preview = engine->updateM5Configuration(request, true);
    ASSERT_EQ(preview.result, Result::Validated);
    EXPECT_EQ(preview.voiceCalibrationMask, 1U);
    EXPECT_FALSE(engine->captureM5VoiceProfiles(*editedContext)->candidate.chest.calibrated);
    ASSERT_EQ(engine->updateM5Configuration(request).result, Result::Accepted);

    auto owner = engine->m5ProjectContext().value();
    auto capture = engine->captureM5VoiceProfiles(owner);
    ASSERT_TRUE(capture);
    EXPECT_FALSE(capture->candidate.enabled);
    EXPECT_TRUE(capture->candidate.chest.calibrated);
    EXPECT_FALSE(capture->candidate.falsetto.calibrated);
    EXPECT_EQ(capture->candidate.chest.mu, chest.profile.mu);
    EXPECT_EQ(capture->candidate.chest.sourceRevision, owner.sourceRevision);

    // Invalid required evidence cannot publish a partial update or discard an admitted record.
    request = makeRequest(owner);
    request.voiceCalibration.emplace()[0] = input;
    request.voiceCalibration->front()->eligibleSpanSamples = 48000;
    request.requiredVoiceCalibrationMask = 1;
    EXPECT_EQ(engine->updateM5Configuration(request).result, Result::Invalid);
    EXPECT_TRUE(engine->captureM5VoiceProfiles(owner)->candidate.chest.calibrated);

    ASSERT_TRUE(engine->updateTrackClip(0, 10, 1500, 0, framesPerRegion));
    EXPECT_FALSE(engine->captureM5VoiceProfiles(owner));
    owner = engine->m5ProjectContext().value();
    capture = engine->captureM5VoiceProfiles(owner);
    ASSERT_TRUE(capture);
    EXPECT_TRUE(capture->candidate.chest.calibrated);
    EXPECT_EQ(capture->candidate.chest.sourceRevision, owner.sourceRevision);

    auto replaced = std::make_shared<const Engine::ClipPayload>(pcm, rate, 2, pcm.size() / 2);
    ASSERT_TRUE(engine->addPreparedClip(0, 10, replaced, 1500, 0, framesPerRegion));
    owner = engine->m5ProjectContext().value();
    capture = engine->captureM5VoiceProfiles(owner);
    ASSERT_TRUE(capture);
    EXPECT_FALSE(capture->candidate.chest.calibrated);
    request = makeRequest(owner);
    request.voiceCalibration.emplace()[0] = input;
    EXPECT_EQ(engine->updateM5Configuration(request).voiceCalibrationMask, 0U);

    // Admission for a project replacement compares the incoming payload and role,
    // before either has been installed in the engine.
    engine->setTrackRole(0, dsp::TrackRole::Keys);
    owner = engine->m5ProjectContext().value();
    request = makeRequest(owner);
    request.voiceCalibration.emplace()[0] = input;
    const std::array clips{Engine::PreparedLaneClip{0, 10, 1500, 0, framesPerRegion, payload}};
    const std::array strips{Engine::ProjectTrackMix{0, {}, dsp::TrackRole::Vocal, 0, {}}};
    Engine::M5TimelineUpdate timeline{true, 1, clips, "reopened-voice", 2, strips};
    const auto reopened = engine->updateM5Configuration(request, false, &timeline);
    ASSERT_EQ(reopened.result, Result::Accepted);
    ASSERT_EQ(reopened.voiceCalibrationMask, 1U);
    owner = engine->m5ProjectContext().value();
    EXPECT_TRUE(engine->captureM5VoiceProfiles(owner)->candidate.chest.calibrated);
    ASSERT_TRUE(engine->updateTrackClip(0, 10, 1500, 512, framesPerRegion));
    owner = engine->m5ProjectContext().value();
    EXPECT_FALSE(engine->captureM5VoiceProfiles(owner)->candidate.chest.calibrated);
}

TEST_F(AudioEngineRecording, M5VoiceCalibrationDiscardsAClipRemovedDuringAnalysis) {
    using dsp::m5::VoiceProfileIdentity;
    constexpr auto rate = 48000U;
    std::vector<float> pcm(57600);
    for (std::size_t frame = 0; frame < pcm.size(); ++frame)
        pcm[frame] = static_cast<float>(0.4 * std::sin(2.0 * std::acos(-1.0) * 220 * frame / rate));
    engine->beginM5ResourceUpdate();
    ASSERT_TRUE(engine->publishM5ProjectContext("voice-calibration", 1));
    engine->setTrackRole(0, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(
        0, 10, std::make_shared<const daw::AudioEngine::ClipPayload>(pcm, rate, 1, pcm.size()), 0,
        0, 0));
    engine->finishM5ResourceUpdate(true, true);
    const auto context = engine->m5ProjectContext();
    ASSERT_TRUE(context);
    const auto before = engine->m5MemoryUsageForTest();

    std::binary_semaphore captured(0), proceed(0);
    dsp::m5::VoiceProfileCalibrationResult result;
    std::jthread worker([&] {
        daw::test::beforeM5VoiceAnalysis = [&] {
            captured.release();
            proceed.acquire();
        };
        result = engine->calibrateM5VoiceClip(*context, 0, 10, VoiceProfileIdentity::Chest);
        daw::test::beforeM5VoiceAnalysis = {};
    });
    if (captured.try_acquire_for(std::chrono::seconds(5))) {
        EXPECT_TRUE(engine->removeTrackClip(0, 10));
        const auto during = engine->m5MemoryUsageForTest();
        EXPECT_GT(during.worker, before.worker);
        EXPECT_EQ(during.pcm, before.pcm + pcm.size() * sizeof(float));
    } else {
        ADD_FAILURE() << "Calibration did not reach the analysis boundary";
    }
    proceed.release();
    worker.join();
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "stale voice calibration context");
    const auto after = engine->m5MemoryUsageForTest();
    EXPECT_EQ(after.worker, before.worker);
    EXPECT_EQ(after.pcm, before.pcm);
    EXPECT_EQ(after.aggregate, before.aggregate);
}

TEST_F(AudioEngineRecording, RunningRecordDoesNotReplayStale1584Frames) {
    ASSERT_TRUE(engine->addTrackClip(0, 42, makeClip(48000), 0, 0, 3168));
    ASSERT_TRUE(engine->startTransport());
    const auto output = Streams::output;
    std::array<float, 1584 * 2> first{};
    output->process(first.data(), 1584);
    ASSERT_EQ(engine->playheadFrames(), 1584);
    ASSERT_TRUE(record(0));
    EXPECT_EQ(Streams::output, output);
    EXPECT_TRUE(output->started);
    EXPECT_EQ(output->starts, 1);
    EXPECT_EQ(engine->playheadFrames(), 1584);
    std::array<float, 1584 * 2> second{};
    Streams::output->process(second.data(), 1584);
    EXPECT_NEAR(second.front(), first.front() * 3, 1e-5);
    EXPECT_EQ(engine->playheadFrames(), 3168);
    engine->stopRecording();
    EXPECT_TRUE(engine->isTransportActive());
}

TEST_F(AudioEngineRecording, SpectrumPublishesOnlyCompleteCurrentTrackFrames) {
    const auto path = (directory.path() / "spectrum.wav").string();
    std::vector<float> source(24576);
    for (std::size_t i = 0; i < source.size(); ++i)
        source[i] = static_cast<float>(i / 4096 + 1) / 16.0F;
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(path, 48000, 1, dsp::WavFormat::Pcm24));
    ASSERT_TRUE(writer.writeFrames(source.data(), source.size()));
    ASSERT_TRUE(writer.close());
    ASSERT_TRUE(engine->addTrackClip(0, 42, path, 0, 0, 0));
    ASSERT_TRUE(engine->addTrackClip(1, 43, path, 0, 0, 0));
    engine->setSpectrumTrackIndex(0);
    ASSERT_TRUE(engine->startTransport());

    std::array<float, 8192> output{}, samples{};
    auto render = [&](int frames) { Streams::output->process(output.data(), frames); };
    auto read = [&] {
        std::int64_t stamp = -1;
        const auto size = engine->readSpectrumSamples(samples.data(), samples.size(), &stamp);
        return std::pair{size, stamp};
    };
    render(2048);
    EXPECT_EQ(read().first, 0U);
    render(2048);
    EXPECT_EQ(read().second, 4096);
    render(4096);
    render(4096);
    EXPECT_EQ(engine->spectrumDropCount(), 1U);
    EXPECT_EQ(read().second, 12288);
    EXPECT_TRUE(std::all_of(samples.begin(), samples.end(),
                            [](float sample) { return std::abs(sample - 0.1875F) < 2e-6F; }));

    render(2048);
    engine->setSpectrumTrackIndex(1);
    EXPECT_EQ(read().first, 0U);
    render(2048);
    EXPECT_EQ(read().first, 0U);
    render(2048);
    EXPECT_EQ(read().second, 18432);
    engine->retireTrack(1);
    ASSERT_TRUE(engine->addTrackClip(1, 44, path, 18432, 0, 4096));
    EXPECT_EQ(read().first, 0U);
    render(4096);
    EXPECT_EQ(read().second, 22528);
    EXPECT_NEAR(samples.front(), 0.0625F, 2e-6F);
    render(4096);
    render(4096);
    render(4096);
    EXPECT_EQ(read().first, 0U);
    engine->stopTransport();
    EXPECT_EQ(read().first, 0U);
    engine->rewindTransport();
    ASSERT_TRUE(engine->startTransport());
    engine->setSpectrumTrackIndex(0);
    EXPECT_EQ(read().first, 0U);
    render(4096);
    EXPECT_EQ(read().second, 4096);
}

TEST_F(AudioEngineRecording, ClipMoveAndTrimAreOnePublication) {
    const auto path = makeClip(48000);
    ASSERT_TRUE(engine->addTrackClip(0, 42, path, 4, 0, 16));
    ASSERT_TRUE(engine->startTransport());
    auto render = [&] {
        engine->setPlayheadFrames(0);
        std::array<float, 128> pcm{};
        Streams::output->process(pcm.data(), 64);
        return pcm;
    };
    const auto a = render();
    ASSERT_TRUE(engine->updateTrackClip(0, 42, 24, 1584, 32));
    const auto b = render();
    EXPECT_GT(a[8], 0.0F);
    EXPECT_EQ(a[40], 0.0F);
    EXPECT_EQ(b[46], 0.0F);
    EXPECT_NEAR(b[48], 3.0F * a[8], 2e-6F);
    EXPECT_EQ(b[112], 0.0F);

    std::atomic<bool> run{true};
    std::thread editor([&] {
        while (run.load()) {
            EXPECT_TRUE(engine->updateTrackClip(0, 42, 4, 0, 16));
            EXPECT_TRUE(engine->updateTrackClip(0, 42, 24, 1584, 32));
        }
    });
    for (int i = 0; i < 2048; ++i) {
        const auto pcm = render();
        EXPECT_TRUE(pcm == a || pcm == b);
    }
    run.store(false);
    editor.join();
    ASSERT_TRUE(engine->removeTrackClip(0, 42));
    EXPECT_EQ(render(), (std::array<float, 128>{}));
    ASSERT_TRUE(engine->addTrackClip(0, 43, path, 24, 1584, 32));
    EXPECT_EQ(render(), b);
    ASSERT_TRUE(engine->updateTrackClip(0, 43, INT64_MAX - 1, 0, INT64_MAX));
    engine->setPlayheadFrames(INT64_MAX - 2);
    std::array<float, 128> boundary{};
    Streams::output->process(boundary.data(), 64);
    EXPECT_FLOAT_EQ(boundary[0], 0.0F);
    EXPECT_NEAR(boundary[2], a[8], 2e-6F);
    EXPECT_EQ(engine->playheadFrames(), INT64_MAX);
}

TEST_F(AudioEngineRecording, ReorderedTrimmedClipsMatchFloatExport) {
    const auto input = makeClip(48000);
    const auto output = (directory.path() / "export.wav").string();
    std::array<dsp::MixdownTrackSpec, 2> specs{};
    specs[0].wavPath = input;
    specs[0].startFrame = 12;
    specs[0].trimStartFrames = 1584;
    specs[0].lengthFrames = 28;
    specs[1].wavPath = input;
    specs[1].startFrame = 0;
    specs[1].lengthFrames = 24;
    for (std::size_t index = 0; index < specs.size(); ++index) {
        const auto &clip = specs[index];
        ASSERT_TRUE(engine->addTrackClip(0, index + 1, input, clip.startFrame, clip.trimStartFrames,
                                         clip.lengthFrames));
    }
    std::swap(specs[0], specs[1]);
    specs[0].trackIndex = 0;
    specs[1].trackIndex = 0;
    const auto result = dsp::exportMixToWav(specs, output, dsp::WavFormat::Float32, 1.0F, 64);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_TRUE(engine->startTransport());
    std::array<float, 128> live{}, offline{};
    Streams::output->process(live.data(), 64);
    dsp::WavReader wav;
    ASSERT_TRUE(wav.open(output));
    ASSERT_EQ(wav.readFrames(offline.data(), 64), 40U);
    for (std::size_t i = 0; i < live.size(); ++i)
        EXPECT_NEAR(live[i], offline[i], 2e-6F) << i;
}

const dsp::m5::M5RenderIdentity kSnapshotIdentity{.project = 1,
                                                  .sourceRevision = 2,
                                                  .settingsRevision = 3,
                                                  .request = 4,
                                                  .startSample = 10,
                                                  .endSample = 14,
                                                  .leadVocal = 5};
constexpr std::uint64_t kProjectGeneration = 1;

bool commitM5Project(daw::AudioEngine &engine, const std::string &id = "A",
                     std::uint64_t generation = kProjectGeneration) {
    engine.beginM5ResourceUpdate();
    const bool published = engine.publishM5ProjectContext(id, generation);
    engine.finishM5ResourceUpdate(published, published);
    return published;
}

dsp::m5::M5RenderIdentity snapshotIdentity(const daw::AudioEngine &engine) {
    const auto context = engine.m5ProjectContext().value();
    auto identity = kSnapshotIdentity;
    identity.project = context.projectKey;
    identity.sourceRevision = context.sourceRevision;
    identity.settingsRevision = context.settingsRevision;
    return identity;
}

TEST_F(AudioEngineRecording, M5CaptureRejectsMissingProjectContext) {
    using namespace dsp::m5;
    const auto payload = daw::AudioEngine::decodeClip(makeClip(48000));
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, 4));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 10, 0, 4));
    EXPECT_FALSE(engine->m5ProjectContext());
    EXPECT_FALSE(engine->captureM5PreparationRequest(kSnapshotIdentity, "A", kProjectGeneration, 0,
                                                     7, M5PcmStream, 1));
    engine->beginM5ResourceUpdate();
    EXPECT_FALSE(engine->publishM5ProjectContext("", kProjectGeneration));
    EXPECT_FALSE(engine->publishM5ProjectContext("A", 0));
    engine->finishM5ResourceUpdate(false, false);
    EXPECT_FALSE(engine->m5ProjectContext());
}

TEST_F(AudioEngineRecording, M5ProductionRequestBuildsCanonicalIdentityAndRejectsStaleContext) {
    using namespace dsp::m5;
    const auto payload = daw::AudioEngine::decodeClip(makeClip(48000));
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    engine->setTrackRole(2, dsp::TrackRole::Keys);
    constexpr std::int64_t preparedFrames = 3168;
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, preparedFrames));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 10, 0, preparedFrames));
    ASSERT_TRUE(engine->addPreparedClip(2, 3, payload, 10, 0, preparedFrames));
    ASSERT_TRUE(commitM5Project(*engine));
    M5SignalPathConfig config{
        .enabled = true, .requireModulation = false, .requireHarmonic = false};
    ASSERT_TRUE(engine->setM5Configuration(config, daw::AudioEngine::kM5ConfigurationVersion));

    const auto context = engine->m5ProjectContext().value();
    const auto result =
        engine->submitCurrentM5Preparation(context.projectId, context.sessionGeneration,
                                           M5PcmStream, 1, directory.path() / "m5-production-test");
    EXPECT_EQ(result, M5RenderCoordinator::RequestResult::Accepted);
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.requestedIdentity);
    EXPECT_EQ(status.requestedIdentity->project, context.projectKey);
    EXPECT_EQ(status.requestedIdentity->sourceRevision, context.sourceRevision);
    EXPECT_EQ(status.requestedIdentity->settingsRevision, context.settingsRevision);
    EXPECT_EQ(status.requestedIdentity->startSample, 0);
    EXPECT_EQ(status.requestedIdentity->endSample, 10 + preparedFrames);
    EXPECT_EQ(status.requestedIdentity->leadVocal, 2U);
    EXPECT_NE(status.requestedIdentity->clipGeometry, 0U);
    const auto riffIdentity = *status.requestedIdentity;
    EXPECT_TRUE(engine->cancelM5Preparation());

    const auto riffContext = engine->m5ProjectContext().value();
    engine->setTrackM5KeysRole(0, dsp::M5KeysRole::Bass);
    EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, riffContext.sourceRevision);
    engine->setTrackM5KeysRole(2, dsp::M5KeysRole::Bass);
    const auto bassContext = engine->m5ProjectContext().value();
    EXPECT_EQ(bassContext.sourceRevision, riffContext.sourceRevision + 1);
    ASSERT_EQ(engine->submitCurrentM5Preparation(bassContext.projectId,
                                                 bassContext.sessionGeneration, M5PcmStream, 1,
                                                 directory.path() / "m5-production-test"),
              M5RenderCoordinator::RequestResult::Accepted);
    const auto bassStatus = engine->m5PreparationStatus();
    ASSERT_TRUE(bassStatus.requestedIdentity);
    EXPECT_NE(bassStatus.requestedIdentity->roles, riffIdentity.roles);
    EXPECT_NE(bassStatus.requestedIdentity->harmonic, riffIdentity.harmonic);
    EXPECT_NE(bassStatus.requestedIdentity->sourcePcm, riffIdentity.sourcePcm);
    EXPECT_EQ(engine->submitCurrentM5Preparation("stale", context.sessionGeneration, M5PcmStream, 1,
                                                 directory.path() / "stale-cache"),
              M5RenderCoordinator::RequestResult::Invalid);
    EXPECT_TRUE(engine->cancelM5Preparation());
}

TEST_F(AudioEngineRecording, M5CaptureRejectsStaleSourceRevision) {
    using namespace dsp::m5;
    const auto payload = daw::AudioEngine::decodeClip(makeClip(48000));
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, 4));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 10, 0, 4));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto oldIdentity = snapshotIdentity(*engine);
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    ASSERT_TRUE(engine->captureM5PreparationRequest(oldIdentity, "A", kProjectGeneration, epoch, 7,
                                                    M5PcmStream, 1));
    ASSERT_TRUE(engine->updateTrackClip(0, 1, 11, 0, 3));
    EXPECT_FALSE(engine->captureM5PreparationRequest(oldIdentity, "A", kProjectGeneration, epoch, 7,
                                                     M5PcmStream, 1));
    const auto updated = snapshotIdentity(*engine);
    EXPECT_GT(updated.sourceRevision, oldIdentity.sourceRevision);
    EXPECT_EQ(updated.settingsRevision, oldIdentity.settingsRevision);
    EXPECT_TRUE(engine->captureM5PreparationRequest(updated, "A", kProjectGeneration, epoch, 7,
                                                    M5PcmStream, 1));
}

TEST_F(AudioEngineRecording, M5ProductionEligibilityUsesCommittedRolesAndAudibility) {
    using namespace dsp::m5;
    using Result = M5RenderCoordinator::RequestResult;
    const auto payload = daw::AudioEngine::decodeClip(makeClip(48000));
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal); // Empty vocal strip must not win.
    engine->setTrackRole(2, dsp::TrackRole::Other);
    engine->setTrackRole(3, dsp::TrackRole::Other);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 0, 0, 3168));
    ASSERT_TRUE(engine->addPreparedClip(2, 2, payload, 0, 0, 3168));
    ASSERT_TRUE(engine->addPreparedClip(3, 3, payload, 0, 0, 3168));
    ASSERT_TRUE(commitM5Project(*engine));
    ASSERT_TRUE(engine->setM5Configuration(
        {.enabled = true, .requireModulation = false, .requireHarmonic = false},
        daw::AudioEngine::kM5ConfigurationVersion));
    const auto submit = [&](const auto &context) {
        return engine->submitCurrentM5Preparation(context.projectId, context.sessionGeneration,
                                                  M5PcmStream, std::nullopt, directory.path(),
                                                  &context);
    };
    const auto before = engine->m5ProjectContext().value();
    EXPECT_EQ(submit(before), Result::Invalid);
    engine->beginM5ResourceUpdate();
    engine->setTrackRole(2, dsp::TrackRole::Bass);
    engine->finishM5ResourceUpdate(true, false);
    const auto bassEdit = engine->m5ProjectContext().value();
    EXPECT_EQ(bassEdit.sourceRevision, before.sourceRevision + 1);
    EXPECT_EQ(submit(bassEdit), Result::Invalid); // Still no audible Vocal.
    engine->beginM5ResourceUpdate();
    engine->setTrackRole(2, dsp::TrackRole::Vocal);
    engine->setTrackRole(3, dsp::TrackRole::Vocal);
    EXPECT_EQ(submit(before), Result::Stale);
    EXPECT_EQ(engine->m5PreparationStatus().sessionGeneration, 0u);
    engine->finishM5ResourceUpdate(true, false);
    EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, bassEdit.sourceRevision + 2);
    EXPECT_EQ(submit(before), Result::Stale);
    EXPECT_EQ(submit(engine->m5ProjectContext().value()), Result::Invalid); // Two audible Vocals.
    engine->setTrackMixParams(2, 1.0F, 0.0F, true, false);
    ASSERT_EQ(submit(engine->m5ProjectContext().value()), Result::Accepted);
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.requestedIdentity);
    EXPECT_EQ(status.requestedIdentity->leadVocal, 4u);
    engine->setTrackRole(3, dsp::TrackRole::Other);
    EXPECT_FALSE(engine->m5PreparationStatus().ready);
    ASSERT_EQ(submit(engine->m5ProjectContext().value()), Result::Accepted);
    ASSERT_TRUE(engine->m5PreparationStatus().requestedIdentity);
    EXPECT_EQ(engine->m5PreparationStatus().requestedIdentity->leadVocal, 3u);
}

TEST_F(AudioEngineRecording, M5CaptureRejectsStaleIdentityGenerationAndSettings) {
    using namespace dsp::m5;
    const auto payload = daw::AudioEngine::decodeClip(makeClip(48000));
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, 4));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 10, 0, 4));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto first = snapshotIdentity(*engine);
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    const auto capture = [&](const auto &identity, auto session, std::string_view project = "A") {
        return engine->captureM5PreparationRequest(identity, project, session, epoch, 7,
                                                   M5PcmStream, 1);
    };
    EXPECT_TRUE(capture(first, 1));
    auto wrongProject = first;
    ++wrongProject.project;
    EXPECT_FALSE(capture(wrongProject, 1));
    EXPECT_FALSE(capture(first, 1, "B"));
    EXPECT_FALSE(capture(first, 1, ""));
    EXPECT_FALSE(capture(first, 0));
    EXPECT_FALSE(capture(first, 2));

    engine->setMasterGain(0.5F);
    engine->setMetronomeEnabled(true);
    engine->setTrackMixParams(0, 1.0F, 0.0F, false, false);
    EXPECT_TRUE(capture(first, 1));
    engine->setTrackMixParams(0, 0.5F, -1.0F, false, false);
    EXPECT_FALSE(capture(first, 1));
    const auto settings = snapshotIdentity(*engine);
    EXPECT_EQ(settings.sourceRevision, first.sourceRevision);
    EXPECT_GT(settings.settingsRevision, first.settingsRevision);
    EXPECT_TRUE(capture(settings, 1));
    const auto beforeSend = engine->m5ProjectContext().value();
    engine->setTrackReverbSend(0, 0.5F);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, beforeSend.settingsRevision + 1);
    EXPECT_TRUE(capture(settings, 1)); // Bass send is outside prepared Keys wet.
    const auto beforeReverb = engine->m5ProjectContext().value();
    engine->setMasterReverbParams({.enabled = true});
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, beforeReverb.settingsRevision + 1);
    EXPECT_EQ(engine->submitCurrentM5Preparation("A", 1, M5PcmStream, 1, {}, &beforeReverb),
              M5RenderCoordinator::RequestResult::Stale);
    EXPECT_TRUE(capture(settings, 1)); // The prepared inputs are still compatible.
    engine->setMasterReverbParams({.enabled = true});
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, beforeReverb.settingsRevision + 1);
    const auto beforeEq = engine->m5ProjectContext().value();
    engine->setTrackEqParams(0, {.enabled = true});
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, beforeEq.settingsRevision + 1);
    EXPECT_TRUE(capture(settings, 1)); // M5 is disabled; Channel EQ affects no derived inputs.
    EXPECT_EQ(engine->submitCurrentM5Preparation("A", 1, M5PcmStream, 1, {}, &beforeEq),
              M5RenderCoordinator::RequestResult::Stale);
    const auto withEq = snapshotIdentity(*engine);
    engine->setStyleBypass(true);
    EXPECT_FALSE(capture(withEq, 1));
    const auto withBypass = snapshotIdentity(*engine);
    engine->setBpm(125);
    EXPECT_FALSE(capture(withBypass, 1));

    ASSERT_TRUE(commitM5Project(*engine, "A", 2));
    const auto reopened = snapshotIdentity(*engine);
    EXPECT_EQ(engine->m5ProjectContext()->projectId, "A");
    EXPECT_EQ(engine->m5ProjectContext()->sessionGeneration, 2U);
    EXPECT_EQ(reopened.project, first.project);
    EXPECT_FALSE(capture(reopened, 1));
    EXPECT_FALSE(capture(settings, 2));
    engine->beginM5ResourceUpdate();
    EXPECT_FALSE(engine->publishM5ProjectContext("B", 1));
    EXPECT_FALSE(engine->publishM5ProjectContext("B", 2));
    engine->finishM5ResourceUpdate(true, false);
    EXPECT_TRUE(capture(reopened, 2));
    engine->closeM5ProjectContext();
    EXPECT_FALSE(engine->m5ProjectContext());
    EXPECT_FALSE(capture(reopened, 2));
    engine->beginM5ResourceUpdate();
    EXPECT_FALSE(engine->publishM5ProjectContext("A", 3));
    engine->finishM5ResourceUpdate(true, false);
}

TEST_F(AudioEngineRecording, M5CaptureRejectsStaleHistoryGeometryAndSettings) {
    using namespace dsp::m5;
    using Payload = daw::AudioEngine::ClipPayload;
    const auto pcm = std::make_shared<const Payload>(std::vector<float>{0.5F, 0.75F}, 48000, 2, 1);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    engine->setTrackMixParams(0, 1.0F, -1.0F, false, false);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, pcm, 10, 0, 1));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, pcm, 10, 0, 1));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    const auto capture = [&](const auto &identity) {
        return engine->captureM5PreparationRequest(identity, "A", kProjectGeneration, epoch, 7,
                                                   M5PcmStream, 1);
    };
    const auto checkBass = [&](const M5RenderWorkRequest &work, float atTen, float atEleven) {
        std::array<float, 4> frames{};
        ASSERT_TRUE(work.sourcePcm->read(10, frames));
        EXPECT_EQ(frames, (std::array{atTen, 0.0F, atEleven, 0.0F}));
    };
    const auto initial = snapshotIdentity(*engine);
    const auto original = capture(initial);
    ASSERT_TRUE(original);
    checkBass(*original, 0.5F, 0.0F);

    ASSERT_TRUE(engine->updateTrackClip(0, 1, 11, 0, 1));
    auto previous = snapshotIdentity(*engine);
    EXPECT_GT(previous.sourceRevision, initial.sourceRevision);
    EXPECT_EQ(previous.settingsRevision, initial.settingsRevision);
    EXPECT_FALSE(capture(initial));
    const auto edited = capture(previous);
    ASSERT_TRUE(edited);
    checkBass(*edited, 0.0F, 0.5F);

    // History restores clip lanes with clear/add, rather than the live geometry setter.
    for (const auto start : {10, 11}) {
        engine->beginM5ResourceUpdate();
        engine->clearTrackClips(0);
        EXPECT_FALSE(capture(previous));
        const bool restored = engine->addPreparedClip(0, 1, pcm, start, 0, 1);
        engine->finishM5ResourceUpdate(restored, false);
        ASSERT_TRUE(restored);
        const auto current = snapshotIdentity(*engine);
        EXPECT_GT(current.sourceRevision, previous.sourceRevision);
        EXPECT_EQ(current.settingsRevision, previous.settingsRevision);
        EXPECT_FALSE(capture(previous));
        const auto work = capture(current);
        ASSERT_TRUE(work);
        checkBass(*work, start == 10 ? 0.5F : 0.0F, start == 11 ? 0.5F : 0.0F);
        previous = current;
    }

    // Strip-only history applies mix settings without reloading PCM.
    for (float gain : {0.5F, 1.0F, 0.5F}) {
        engine->beginM5ResourceUpdate();
        engine->setTrackMixParams(0, gain, -1.0F, false, false);
        engine->finishM5ResourceUpdate(true, false);
        const auto current = snapshotIdentity(*engine);
        EXPECT_EQ(current.sourceRevision, previous.sourceRevision);
        EXPECT_GT(current.settingsRevision, previous.settingsRevision);
        EXPECT_FALSE(capture(previous));
        const auto work = capture(current);
        ASSERT_TRUE(work);
        checkBass(*work, 0.0F, 0.5F * gain);
        previous = current;
    }
}

TEST_F(AudioEngineRecording, M5CaptureRejectsProvenanceFromClosedEngineAfterReopen) {
    using namespace dsp::m5;
    const auto pcm = daw::AudioEngine::decodeClip(makeClip(48000));
    const auto load = [&](daw::AudioEngine &target) {
        target.setTrackRole(0, dsp::TrackRole::Bass);
        target.setTrackRole(1, dsp::TrackRole::Vocal);
        return target.addPreparedClip(0, 1, pcm, 10, 0, 4) &&
               target.addPreparedClip(1, 2, pcm, 10, 0, 4) && commitM5Project(target);
    };
    ASSERT_TRUE(load(*engine));
    const auto previous = engine->m5ProjectContext().value();
    const auto work = engine->captureM5PreparationRequest(
        snapshotIdentity(*engine), previous.projectId, previous.sessionGeneration,
        previous.engineEpoch, 7, M5PcmStream, 1);
    ASSERT_TRUE(work);
    EXPECT_EQ(work->engineEpoch, previous.engineEpoch);
    engine->closeM5ProjectContext();
    auto reopened = std::make_unique<daw::AudioEngine>();
    ASSERT_TRUE(load(*reopened));
    const auto current = reopened->m5ProjectContext().value();
    EXPECT_EQ(previous.projectId, current.projectId);
    EXPECT_EQ(previous.sessionGeneration, current.sessionGeneration);
    EXPECT_EQ(previous.sourceRevision, current.sourceRevision);
    EXPECT_EQ(previous.settingsRevision, current.settingsRevision);
    EXPECT_NE(previous.engineEpoch, 0U);
    EXPECT_NE(previous.engineEpoch, current.engineEpoch);
    EXPECT_FALSE(reopened->captureM5PreparationRequest(work->identity, previous.projectId,
                                                       previous.sessionGeneration,
                                                       work->engineEpoch, 7, M5PcmStream, 1));
    const auto fresh = reopened->captureM5PreparationRequest(
        snapshotIdentity(*reopened), current.projectId, current.sessionGeneration,
        current.engineEpoch, 7, M5PcmStream, 1);
    ASSERT_TRUE(fresh);
    EXPECT_EQ(fresh->engineEpoch, current.engineEpoch);
    auto relabeled = *work;
    relabeled.engineEpoch = current.engineEpoch;
    EXPECT_FALSE(M5RenderPreparation::validPcmRequest(relabeled));

    ASSERT_TRUE(commitM5Project(*reopened, "A", 2));
    EXPECT_EQ(reopened->m5ProjectContext()->engineEpoch, current.engineEpoch);
    EXPECT_FALSE(reopened->captureM5PreparationRequest(snapshotIdentity(*reopened),
                                                       current.projectId, current.sessionGeneration,
                                                       current.engineEpoch, 7, M5PcmStream, 1));

    auto concurrent = std::make_unique<daw::AudioEngine>();
    ASSERT_TRUE(load(*concurrent));
    EXPECT_NE(concurrent->m5ProjectContext()->engineEpoch, current.engineEpoch);
    EXPECT_NE(concurrent->m5ProjectContext()->engineEpoch, previous.engineEpoch);
}

TEST_F(AudioEngineRecording, CapturedPreparationReplaysAfterPartialCancellationAndReadFailure) {
    using namespace dsp;
    using namespace dsp::m5;
    constexpr std::int64_t frames = 4096;
    constexpr std::array<std::int64_t, 5> edges{0, 23, 811, 1849, frames};
    const auto payload = std::make_shared<const daw::AudioEngine::ClipPayload>(
        std::vector<float>(frames, 0.25F), 48000, 1, frames);
    const ChannelEqParams eq{
        .enabled = true, .hpfEnabled = true, .hpfFreqHz = 65, .midGainDb = -10, .midFreqHz = 440};
    constexpr float gain = 0.72F, pan = -0.4F, send = 0.55F;
    engine->setTrackRole(0, TrackRole::Bass);
    engine->setTrackRole(1, TrackRole::Vocal);
    engine->setTrackRole(2, TrackRole::Keys);
    engine->setTrackMixParams(2, gain, pan, false, false);
    engine->setTrackEqParams(2, eq);
    engine->setTrackReverbSend(2, send);
    const ReverbParams stereo{.enabled = true, .roomSize = 0.61F};
    engine->setMasterReverbParams(stereo);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 0, 0, frames));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 0, 0, frames));
    ASSERT_TRUE(engine->addPreparedClip(2, 3, payload, edges[1], 0, edges[2] - edges[1]));
    ASSERT_TRUE(engine->addPreparedClip(2, 4, payload, edges[3], 0, edges[4] - edges[3]));
    ASSERT_TRUE(commitM5Project(*engine));
    auto identity = snapshotIdentity(*engine);
    identity.startSample = 0;
    identity.endSample = frames;
    const auto snapshot = engine->captureM5PreparationRequest(
        identity, "A", kProjectGeneration, engine->m5ProjectContext()->engineEpoch, 7,
        M5PcmStream | M5KeysWetStream, 1);
    ASSERT_TRUE(snapshot && snapshot->keysSendPcm);
    const auto cache = directory.path() / "retry";
    M5RenderPreparation::Config config{.cacheRoot = cache, .partition = 117};
    config.wet = snapshot->keysWet;
    config.wet.tailEnabled = false; // Isolated ordinary Stereo return, without tail shaping.
    const M5RenderPreparation render(config);
    using Status = M5CompletionStatus;
    using Results = std::vector<M5StreamCompletion>;
    const auto run = [&](const M5RenderPreparation &pass, std::atomic_bool &cancel,
                         const M5RenderWorkRequest &request) {
        Results completions;
        pass.prepare(request, cancel, [&](M5StreamCompletion completion) {
            completions.push_back(std::move(completion));
        });
        return completions;
    };

    for (const auto failInWet : {false, true}) {
        std::atomic_bool cancel{false};
        std::size_t passes = 0;
        bool readAfterFirstBlock = false;
        daw::test::beforeM5RenderPcmRead = [&](std::int64_t sample) {
            if (sample == 0)
                ++passes;
            if (sample == 0 || passes != (failInWet ? 2U : 1U))
                return true;
            readAfterFirstBlock = true;
            if (!failInWet)
                cancel.store(true);
            return false;
        };
        const auto terminal = run(render, cancel, *snapshot);
        daw::test::beforeM5RenderPcmRead = {};
        EXPECT_TRUE(readAfterFirstBlock);
        ASSERT_EQ(terminal.size(), 1U);
        EXPECT_EQ(terminal.front().status, failInWet ? Status::Failed : Status::Cancelled);
        EXPECT_FALSE(terminal.front().resource);
        EXPECT_TRUE(std::filesystem::is_empty(cache));
    }

    std::atomic_bool cancel{false};
    const auto retry = run(render, cancel, *snapshot);
    config.partition = 251;
    const auto repeat = run(M5RenderPreparation(config), cancel, *snapshot);
    ASSERT_EQ(retry.size(), 2U);
    ASSERT_EQ(repeat.size(), 2U);
    std::vector<float> actual(2 * frames), again(actual.size());
    for (std::size_t i = 0; i < retry.size(); ++i) {
        ASSERT_EQ(retry[i].status, Status::Ready);
        ASSERT_EQ(repeat[i].status, Status::Ready);
        const auto *a = dynamic_cast<const M5PcmResource *>(retry[i].resource.get());
        const auto *b = dynamic_cast<const M5PcmResource *>(repeat[i].resource.get());
        ASSERT_TRUE(a && b);
        ASSERT_EQ(a->store().read(0, actual, a->store().config().identity), M5CacheStatus::Ready);
        ASSERT_EQ(b->store().read(0, again, b->store().config().identity), M5CacheStatus::Ready);
        EXPECT_EQ(actual, again);
    }
    ASSERT_EQ(retry.back().stream, M5RenderStream::KeysWet);

    // Independent oracle: subtract the dry mix from the existing Stereo
    // send path fed a continuous track, as in the offline mix. Its block
    // boundaries intentionally straddle clip starts, ends and silent gaps.
    auto wetGraph = std::make_unique<SignalPath>();
    auto dryGraph = std::make_unique<SignalPath>();
    wetGraph->prepare(48000);
    dryGraph->prepare(48000);
    std::vector<float> input(2 * frames), wet(2 * frames), dry(wet.size());
    for (std::size_t i = 2; i < edges.size(); i += 2)
        std::fill(input.begin() + 2 * edges[i - 1], input.begin() + 2 * edges[i], 0.25F);
    SmartReverbParams params;
    params.masterReverb = stereo;
    std::vector<float> vocal(input.size(), 0.25F);
    const auto verifySend = [&](std::span<const float> rendered, const SmartReverbParams &reverb) {
        wetGraph->reset();
        dryGraph->reset();
        for (std::int64_t start = 0; start < frames; start += 173) {
            const auto count =
                static_cast<std::size_t>(std::min<std::int64_t>(173, frames - start));
            const std::array tracks{SignalPathTrack{.data = vocal.data() + 2 * start,
                                                    .numFrames = count,
                                                    .trackIndex = 1,
                                                    .role = TrackRole::Vocal},
                                    SignalPathTrack{.data = input.data() + 2 * start,
                                                    .numFrames = count,
                                                    .trackIndex = 2,
                                                    .mix = {.gain = gain, .pan = pan},
                                                    .eq = eq,
                                                    .eqActive = true,
                                                    .role = TrackRole::Keys,
                                                    .reverbSend = send}};
            wetGraph->process(tracks, wet.data() + 2 * start, count, 1, {}, reverb);
            dryGraph->process(tracks, dry.data() + 2 * start, count, 1, {}, {});
        }
        float peak = 0, error = 0;
        for (std::size_t i = 0; i < rendered.size(); ++i) {
            const auto reference = wet[i] - dry[i];
            peak = std::max(peak, std::abs(reference));
            error = std::max(error, std::abs(rendered[i] - reference));
        }
        EXPECT_GT(peak, 1e-4F);
        EXPECT_LE(error, 2e-7F);
        return peak;
    };
    verifySend(actual, params);

    // The Vocal reaches Smart's detector, but cancels out of the wet-only oracle.
    const SmartReverbParams smart{.enabled = true,
                                  .wetEqEnabled = false,
                                  .preDelayMs = 0.0F,
                                  .duckingEnabled = true,
                                  .duckThresholdDb = -40.0F,
                                  .reverb = stereo};
    config.wet.reverb = smart;
    engine->setTrackMixParams(1, 0.0F, 0.0F, false, false);
    auto quietIdentity = snapshotIdentity(*engine);
    quietIdentity.startSample = 0;
    quietIdentity.endSample = frames;
    const auto quiet = engine->captureM5PreparationRequest(quietIdentity, "A", kProjectGeneration,
                                                           engine->m5ProjectContext()->engineEpoch,
                                                           7, M5PcmStream | M5KeysWetStream, 1);
    ASSERT_TRUE(quiet);
    float duckedPeak = 0.0F;
    for (const auto *request : {&*snapshot, &*quiet}) {
        const auto result = run(M5RenderPreparation(config), cancel, *request);
        ASSERT_EQ(result.size(), 2U);
        ASSERT_EQ(result.back().stream, M5RenderStream::KeysWet);
        ASSERT_EQ(result.back().status, Status::Ready);
        const auto *resource = dynamic_cast<const M5PcmResource *>(result.back().resource.get());
        ASSERT_TRUE(resource);
        ASSERT_EQ(resource->store().read(0, actual, resource->store().config().identity),
                  M5CacheStatus::Ready);
        const float peak = verifySend(actual, smart);
        if (request == &*snapshot) {
            duckedPeak = peak;
            std::ranges::fill(vocal, 0.0F);
        } else {
            EXPECT_LT(duckedPeak, peak * 0.5F);
        }
    }
}

TEST_F(AudioEngineRecording, M5CaptureIsGatedAcrossProjectResourceReplacement) {
    using namespace dsp::m5;
    using Payload = daw::AudioEngine::ClipPayload;
    const auto old =
        std::make_shared<const Payload>(std::vector<float>{0.125F, 0.25F}, 48000, 2, 1);
    const auto next = std::make_shared<const Payload>(std::vector<float>{0.5F, 0.75F}, 48000, 2, 1);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    engine->setTrackMixParams(0, 1.0F, -1.0F, false, false);
    engine->setTrackMixParams(2, 1.0F, 0.0F, false, true);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, old, 10, 0, 1));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, old, 10, 0, 1));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto first = snapshotIdentity(*engine);
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    const auto capture = [&](const auto &identity, auto session, std::string_view project = "A") {
        return engine->captureM5PreparationRequest(identity, project, session, epoch, 7,
                                                   M5PcmStream, 1);
    };
    ASSERT_TRUE(capture(first, 1));
    std::binary_semaphore partial{0};
    std::binary_semaphore resume{0};
    std::binary_semaphore published{0};
    std::binary_semaphore finish{0};
    std::jthread replace([&] {
        engine->beginM5ResourceUpdate();
        EXPECT_TRUE(engine->addPreparedClip(0, 1, next, 10, 0, 1));
        partial.release();
        resume.acquire();
        engine->retireTrack(2); // The old project's empty solo strip must not mute the new Bass.
        EXPECT_TRUE(engine->addPreparedClip(1, 2, next, 10, 0, 1));
        EXPECT_TRUE(engine->publishM5ProjectContext("B", 2));
        published.release();
        finish.acquire();
        engine->finishM5ResourceUpdate(true, true);
    });
    partial.acquire();
    EXPECT_FALSE(engine->m5ProjectContext());
    EXPECT_FALSE(capture(first, 1)); // New Bass, old Vocal.
    resume.release();
    published.acquire();
    EXPECT_FALSE(engine->m5ProjectContext()); // Identity staged, transaction still open.
    EXPECT_FALSE(capture(first, 1));
    finish.release();
    replace.join();
    const auto current = snapshotIdentity(*engine);
    EXPECT_EQ(engine->m5ProjectContext()->projectId, "B");
    EXPECT_NE(current.project, first.project);
    EXPECT_FALSE(capture(first, 2, "B"));
    const auto work = capture(current, 2, "B");
    ASSERT_TRUE(work);
    std::array<float, 2> frame{};
    ASSERT_TRUE(work->sourcePcm->read(10, frame));
    EXPECT_EQ(frame, (std::array{0.5F, 0.0F}));
    ASSERT_TRUE(work->vocalPcm->read(10, frame));
    EXPECT_EQ(frame, (std::array{0.5F, 0.75F}));

    engine->beginM5ResourceUpdate();
    engine->clearTrackClips(0);
    engine->finishM5ResourceUpdate(false, false);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, old, 10, 0, 1));
    engine->beginM5ResourceUpdate();
    EXPECT_TRUE(engine->publishM5ProjectContext("Copy", 3));
    engine->finishM5ResourceUpdate(true, false); // Save As cannot repair a failed update.
    EXPECT_FALSE(engine->m5ProjectContext());
    ASSERT_TRUE(commitM5Project(*engine, "B", 4));
    EXPECT_TRUE(capture(snapshotIdentity(*engine), 4, "B"));
}

TEST_F(AudioEngineRecording, PublishedPcmIsolatedFromRetainedWritableAlias) {
    using namespace dsp::m5;
    using Payload = daw::AudioEngine::ClipPayload;
    static_assert(std::is_constructible_v<Payload, const std::vector<float> &, std::uint32_t,
                                          std::uint16_t, std::size_t>);
    static_assert(
        std::is_same_v<decltype(std::declval<Payload &>().samples.data()), const float *>);

    const std::array expected{0.25F, -0.5F};
    std::vector<float> source(expected.begin(), expected.end());
    float *const writable = source.data();
    const auto payload = std::make_shared<const Payload>(std::move(source), 48000, 2, 1);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, 1));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 10, 0, 1));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto work = engine->captureM5PreparationRequest(
        snapshotIdentity(*engine), "A", kProjectGeneration, engine->m5ProjectContext()->engineEpoch,
        7, M5PcmStream, 1);
    ASSERT_TRUE(work);
    std::array<float, 2> block{};
    ASSERT_TRUE(work->vocalPcm->read(10, block));
    ASSERT_EQ(block, expected);

    // On the old move-in API the payload, rather than source, keeps writable alive.
    ASSERT_TRUE(source.data() == writable || payload->samples.data() == writable);
    writable[0] = 0.75F;
    EXPECT_NE(payload->samples.data(), writable);
    EXPECT_FLOAT_EQ(payload->samples[0], expected[0]);
    ASSERT_TRUE(work->vocalPcm->read(10, block));
    EXPECT_EQ(block, expected);

    engine->setTrackMixParams(0, 1.0F, 0.0F, true, false);
    ASSERT_TRUE(engine->startTransport());
    std::array<float, 24> output{};
    Streams::output->process(output.data(), 12);
    EXPECT_NEAR(output[20], expected[0] * std::sqrt(0.5F), 2e-6F);
    EXPECT_NEAR(output[21], expected[1] * std::sqrt(0.5F), 2e-6F);
}

TEST_F(AudioEngineRecording, M5CapturePinsDecodedPcmAcrossReplacement) {
    using namespace dsp::m5;
    auto payload = daw::AudioEngine::decodeClip(makeClip(48000));
    ASSERT_TRUE(payload);
    const auto *samples = payload->samples.data();
    const std::weak_ptr original(payload);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    engine->setTrackMixParams(0, 1.0F, -1.0F, false, false);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, 4));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, payload, 11, 1584, 3));
    M5RenderBudget budget;
    budget.residentPcm = payload->byteSize(); // One pin, despite two independent clip slots.
    ASSERT_TRUE(commitM5Project(*engine));
    const auto identity = snapshotIdentity(*engine);
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    auto work = engine->captureM5PreparationRequest(identity, "A", kProjectGeneration, epoch, 7,
                                                    M5PcmStream, 1, budget);
    ASSERT_TRUE(work);
    auto second = engine->captureM5PreparationRequest(identity, "A", kProjectGeneration, epoch, 8,
                                                      M5PcmStream, 1, budget);
    ASSERT_TRUE(second);
    ASSERT_TRUE(engine->updateTrackClip(0, 1, 10, 1584, 4));
    const auto replacement = daw::AudioEngine::decodeClip(makeClip(48000));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, replacement, 10, 0, 4));
    engine->clearTrackClips(0);
    payload.reset();
    engine.reset();
    ASSERT_FALSE(original.expired());
    EXPECT_EQ(original.lock()->samples.data(), samples);
    std::array<float, 8> block{};
    ASSERT_TRUE(work->sourcePcm->read(10, block));
    EXPECT_EQ(block, (std::array{0.125F, 0.0F, 0.125F, 0.0F, 0.125F, 0.0F, 0.125F, 0.0F}));
    ASSERT_TRUE(work->vocalPcm->read(10, block));
    EXPECT_EQ(block, (std::array{0.0F, 0.0F, 0.375F, 0.375F, 0.375F, 0.375F, 0.375F, 0.375F}));
    std::array<float, 8> secondBlock{};
    ASSERT_TRUE(second->vocalPcm->read(10, secondBlock));
    EXPECT_EQ(secondBlock, block);
    EXPECT_FALSE(work->vocalPcm->read(9, block));
    EXPECT_FALSE(work->vocalPcm->read(11, block));
    EXPECT_FALSE(work->vocalPcm->read(10, std::span(block).first(3)));
    work.reset();
    ASSERT_FALSE(original.expired());
    EXPECT_EQ(original.lock()->samples.data(), samples);
    second.reset();
    EXPECT_TRUE(original.expired());
}

TEST_F(AudioEngineRecording, M5CaptureRejectsMissingAndAmbiguousVocalMapping) {
    using namespace dsp::m5;
    const auto pcm = daw::AudioEngine::decodeClip(makeClip(48000));
    ASSERT_TRUE(pcm);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    engine->setTrackRole(2, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(1, 2, pcm, 10, 0, 4));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    auto capture = [&](std::optional<std::size_t> track, std::uint32_t streams = M5PcmStream) {
        return engine->captureM5PreparationRequest(snapshotIdentity(*engine), "A",
                                                   kProjectGeneration, epoch, 7, streams, track);
    };
    EXPECT_FALSE(capture(1)); // No Bass source.
    ASSERT_TRUE(engine->addPreparedClip(0, 1, pcm, 10, 0, 4));
    EXPECT_FALSE(capture(std::nullopt));
    EXPECT_FALSE(capture(0));                     // Bass cannot be selected as Vocal.
    EXPECT_FALSE(capture(2));                     // Vocal role alone does not supply PCM.
    EXPECT_TRUE(capture(1, M5KeysWetStream));     // Off produces an aligned silent wet stream.
    EXPECT_FALSE(capture(1, M5ModulationStream)); // Missing analysis revision and range.
    ASSERT_TRUE(engine->addPreparedClip(2, 3, pcm, 10, 0, 4));
    EXPECT_FALSE(capture(1)); // Two contributing Vocal tracks.
    engine->setTrackMixParams(2, 1.0F, 0.0F, true, false);
    EXPECT_TRUE(capture(1));
    const auto preparedIdentity = snapshotIdentity(*engine);
    engine->setMasterReverbParams({.enabled = true});
    EXPECT_TRUE(engine->captureM5PreparationRequest(preparedIdentity, "A", kProjectGeneration,
                                                    epoch, 7, M5PcmStream, 1));
    EXPECT_FALSE(engine->captureM5PreparationRequest(preparedIdentity, "A", kProjectGeneration,
                                                     epoch, 7, M5KeysWetStream, 1));
}

TEST_F(AudioEngineRecording, M5CaptureRejectsInvalidPcmDimensionsAndBounds) {
    using namespace dsp::m5;
    using Payload = daw::AudioEngine::ClipPayload;
    const auto vocal =
        std::make_shared<const Payload>(std::vector<float>{0.25F, -0.5F}, 48000, 2, 1);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(1, 2, vocal, 10, 0, 1));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    const auto capture = [&](const auto &identity) {
        return engine->captureM5PreparationRequest(identity, "A", kProjectGeneration, epoch, 7,
                                                   M5PcmStream, 1);
    };
    for (const auto &badPcm :
         {std::make_shared<const Payload>(std::vector<float>{0.25F}, 44100, 1, 1),
          std::make_shared<const Payload>(std::vector<float>(3), 48000, 3, 1),
          std::make_shared<const Payload>(std::vector<float>(3), 48000, 2, 1),
          std::make_shared<const Payload>(std::vector<float>(2), 48000, 1, 3)}) {
        ASSERT_TRUE(engine->addPreparedClip(0, 1, badPcm, 10, 0, 1));
        EXPECT_FALSE(capture(snapshotIdentity(*engine)));
    }
    ASSERT_TRUE(engine->addPreparedClip(0, 1, vocal, 10, 0, 1));
    const auto identity = snapshotIdentity(*engine);
    auto badId = identity;
    badId.sampleRate = 44100;
    EXPECT_FALSE(capture(badId));
    badId = identity;
    badId.endSample = badId.startSample;
    EXPECT_FALSE(capture(badId));
    badId.endSample = std::numeric_limits<std::int64_t>::max();
    EXPECT_FALSE(capture(badId));
    auto work = capture(identity);
    ASSERT_TRUE(work);
    std::array<float, 2> block{};
    ASSERT_TRUE(work->vocalPcm->read(10, block));
    EXPECT_EQ(block, (std::array{0.25F, -0.5F}));
}

TEST_F(AudioEngineRecording, M5PreparationRejectsMixedSnapshotAndPublishesValidRequest) {
    using namespace dsp::m5;
    const auto pcm = daw::AudioEngine::decodeClip(makeClip(48000));
    ASSERT_TRUE(pcm);
    engine->setTrackRole(0, dsp::TrackRole::Bass);
    engine->setTrackRole(1, dsp::TrackRole::Vocal);
    ASSERT_TRUE(engine->addPreparedClip(0, 1, pcm, 10, 0, 4));
    ASSERT_TRUE(engine->addPreparedClip(1, 2, pcm, 10, 0, 4));
    ASSERT_TRUE(commitM5Project(*engine));
    const auto identity = snapshotIdentity(*engine);
    const auto epoch = engine->m5ProjectContext()->engineEpoch;
    const auto work = engine->captureM5PreparationRequest(identity, "A", kProjectGeneration, epoch,
                                                          7, M5PcmStream, 1);
    ASSERT_TRUE(work);
    const auto another = engine->captureM5PreparationRequest(identity, "A", kProjectGeneration,
                                                             epoch, 7, M5PcmStream, 1);
    ASSERT_TRUE(another);
    auto wrongProject = *work;
    ++wrongProject.identity.project;
    auto wrongSettings = *work;
    ++wrongSettings.identity.settingsRevision;
    auto wrongGeneration = *work;
    ++wrongGeneration.requestGeneration;
    auto mixedSources = *work;
    mixedSources.vocalPcm = another->vocalPcm;
    auto noVocal = *work;
    noVocal.vocalPcm.reset();
    auto noBass = *work;
    noBass.sourcePcm.reset();
    const M5RenderPreparation preparation({.cacheRoot = directory.path() / "cache"});
    const auto reject = [](const auto &renderer, const auto &request) {
        int completions = 0;
        renderer.prepare(request, std::atomic_bool{false}, [&](M5StreamCompletion result) {
            ++completions;
            EXPECT_EQ(result.status, M5CompletionStatus::Failed);
            EXPECT_FALSE(result.resource);
        });
        EXPECT_EQ(completions, 1);
    };
    for (const auto &invalid :
         {wrongProject, wrongSettings, wrongGeneration, mixedSources, noVocal, noBass}) {
        reject(preparation, invalid);
    }
    reject(M5RenderPreparation({.cacheRoot = directory.path() / "cache", .residentGeneration = 8}),
           *work);
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "cache"));

    M5RenderBundle bundle(identity, M5PcmStream, 10, 14);
    preparation.prepare(*work, std::atomic_bool{false}, [&](M5StreamCompletion result) {
        ASSERT_EQ(result.status, M5CompletionStatus::Ready);
        EXPECT_TRUE(bundle.accept(std::move(result)));
    });
    EXPECT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Ready);
    EXPECT_NE(bundle.pcmResource(), nullptr);
}

class AudioEngineM5Lifecycle : public AudioEngineRecording {
  protected:
    using State = dsp::m5::M5RenderCoordinator::State;
    using Result = dsp::m5::M5RenderCoordinator::RequestResult;
    using Payload = daw::AudioEngine::ClipPayload;
    using Work = dsp::m5::M5RenderWorkRequest;

    struct Gate {
        std::counting_semaphore<> entered{0};
        std::counting_semaphore<> resume{0};
        void pause() {
            entered.release();
            resume.acquire();
        }
    };

    struct Capture {
        dsp::m5::M5RenderIdentity identity;
        std::uint64_t generation;
        std::weak_ptr<const dsp::m5::M5PreparationPcmSource> pcm;
        std::weak_ptr<const dsp::m5::VoiceProfileProjectionConfig> voicePolicy;
    };

    static void pausePublication() { current->publication.pause(); }
    static void pauseAfterDelivery() { current->delivery.pause(); }
    static void signalDelivery() { current->delivery.entered.release(); }
    static void signalShutdownInvalidated() { current->shutdownInvalidated.release(); }

    void SetUp() override {
        AudioEngineRecording::SetUp();
        current = this;
        daw::test::afterM5Capture = [](const Work &work) {
            current->captures.push_back(
                {work.identity, work.requestGeneration, work.sourcePcm, work.voicePolicy});
            const auto pinned = std::count_if(current->captures.begin(), current->captures.end(),
                                              [](const auto &item) { return !item.pcm.expired(); });
            current->maxPinnedGenerations =
                std::max(current->maxPinnedGenerations, static_cast<std::size_t>(pinned));
        };
        daw::test::beforeM5Render = [](const Work &work, const std::atomic_bool &cancel) {
            current->cancellation = &cancel;
            const auto &project = *work.projectProvenance;
            EXPECT_FALSE(project.projectId.empty());
            EXPECT_NE(project.sessionGeneration, 0u);
            EXPECT_NE(work.engineEpoch, 0u);
            EXPECT_TRUE(dsp::m5::M5RenderPreparation::validPcmRequest(work));
            if (!current->tearingDown.load())
                current->before.pause();
        };
        daw::test::beforeM5WorkerCompletion = [](const dsp::m5::M5StreamCompletion &completion) {
            if (completion.stream == current->heldStream &&
                current->holdCompletion.exchange(false)) {
                EXPECT_EQ(completion.status, dsp::m5::M5CompletionStatus::Ready);
                current->delivery.pause();
            }
        };
        auto payload =
            std::make_shared<const Payload>(std::vector<float>(128, 0.25F), 48000, 2, 64);
        source = payload;
        engine->setTrackRole(0, dsp::TrackRole::Bass);
        engine->setTrackRole(1, dsp::TrackRole::Vocal);
        ASSERT_TRUE(engine->addPreparedClip(0, 1, payload, 10, 0, 64));
        ASSERT_TRUE(engine->addPreparedClip(1, 2, std::move(payload), 10, 0, 64));
        ASSERT_TRUE(commitM5Project(*engine));
    }

    void TearDown() override {
        tearingDown.store(true);
        before.resume.release();
        delivery.resume.release();
        publication.resume.release();
        AudioEngineRecording::TearDown();
        daw::test::beforeM5Render = nullptr;
        daw::test::beforeM5WorkerCompletion = nullptr;
        daw::test::afterM5Capture = nullptr;
        daw::test::beforeM5PublicationLock = nullptr;
        daw::test::beforeM5DeferredCapture = nullptr;
        daw::test::afterM5WorkerDelivery = nullptr;
        daw::test::insideM5PublicationLock = nullptr;
        daw::test::afterM5ShutdownInvalidation = nullptr;
        current = nullptr;
    }

    Result submit(dsp::m5::M5RenderBudget budget = {}, std::filesystem::path root = {}) {
        const auto context = engine->m5ProjectContext().value();
        return submitWithIdentity(snapshotIdentity(*engine), context, budget, std::move(root));
    }

    Result submitWithIdentity(dsp::m5::M5RenderIdentity identity,
                              const daw::AudioEngine::M5ProjectContext &context,
                              dsp::m5::M5RenderBudget budget, std::filesystem::path root,
                              std::uint32_t streams = dsp::m5::M5PcmStream) {
        if (root.empty())
            root = directory.path() / "m5";
        return engine->submitM5Preparation(identity, context.projectId, context.sessionGeneration,
                                           context.engineEpoch, streams, 1, std::move(root),
                                           budget);
    }

    bool stopped(const Capture &capture) {
        return engine->waitForM5WorkerStoppedForTest(capture.identity, capture.generation);
    }

    void blockAdmittedCacheRoot(const std::filesystem::path &root) {
        // Admission has reconciled the directory; fail the later worker I/O.
        ASSERT_TRUE(std::filesystem::remove(root));
        ASSERT_TRUE(std::ofstream(root).put('x'));
    }

    std::array<float, 128> m4Block() {
        engine->setPlayheadFrames(0);
        std::array<float, 128> pcm{};
        Streams::output->process(pcm.data(), 64);
        EXPECT_TRUE(engine->isTransportActive());
        EXPECT_GT(pcm[20], 0.0F);
        return pcm;
    }

    static inline AudioEngineM5Lifecycle *current = nullptr;
    std::weak_ptr<const Payload> source;
    std::vector<Capture> captures;
    std::size_t maxPinnedGenerations = 0;
    const std::atomic_bool *cancellation = nullptr;
    std::atomic_bool holdCompletion = false;
    dsp::m5::M5RenderStream heldStream = dsp::m5::M5RenderStream::Pcm;
    std::atomic_bool tearingDown = false;
    Gate before;
    Gate delivery;
    Gate publication;
    std::binary_semaphore shutdownInvalidated{0};
};

class AudioEngineM5StoppedBoundary : public AudioEngineM5Lifecycle {
  protected:
    using PathStatus = dsp::m5::M5PathStatus;
    static constexpr auto version = daw::AudioEngine::kM5ConfigurationVersion;
    static constexpr std::int64_t firstSample = 10;
    using Block = std::array<float, 128>;

    static dsp::m5::M5SignalPathConfig configuration(bool glue = false) {
        dsp::m5::M5SignalPathConfig config{
            .enabled = true, .requireModulation = false, .requireHarmonic = false};
        config.glue.enabled = glue;
        return config;
    }

    bool prepare(std::uint32_t streams = dsp::m5::M5PcmStream, dsp::m5::M5RenderBudget budget = {},
                 std::uint32_t algorithm = 1, std::uint32_t format = 1) {
        auto id = snapshotIdentity(*engine);
        id.algorithm = algorithm;
        id.cacheFormat = format;
        const auto frames =
            streams == dsp::m5::M5PcmStream ? 64 : dsp::m5::HarmonicContextTimeline::kWindow + 512;
        id.endSample = id.startSample + frames;
        id.modulation = (streams & dsp::m5::M5ModulationStream) != 0 ? 3 : 0;
        id.harmonic = (streams & dsp::m5::M5HarmonicStream) != 0 ? 4 : 0;
        const auto result =
            submitWithIdentity(id, engine->m5ProjectContext().value(), budget, {}, streams);
        EXPECT_EQ(result, Result::Accepted);
        if (result != Result::Accepted)
            return false;
        before.entered.acquire();
        before.resume.release();
        if (!stopped(captures.back()))
            return false;
        engine->advanceM5Preparation();
        return true;
    }

    bool startAt(std::int64_t sample = firstSample) {
        engine->setPlayheadFrames(sample);
        return engine->startTransport();
    }

    Block block(std::int32_t frames = 64) {
        Block pcm{};
        Streams::output->process(pcm.data(), frames);
        return pcm;
    }

    void startActive(bool glue = false) {
        ASSERT_TRUE(engine->setM5Configuration(configuration(glue), version));
        ASSERT_TRUE(prepare());
        ASSERT_TRUE(startAt());
        ASSERT_TRUE(engine->m5PreparationStatus().active);
    }
};

class AudioEngineM5Transition : public AudioEngineM5StoppedBoundary {
  protected:
    using TransitionResult = daw::AudioEngine::M5TransitionResult;

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(AudioEngineM5StoppedBoundary::SetUp());
        transitionTest = this;
        std::vector<float> pcm(128);
        for (std::size_t i = 0; i < pcm.size(); ++i)
            pcm[i] = 0.125F + static_cast<float>(i) / 1024.0F;
        const auto ramp = std::make_shared<const Payload>(std::move(pcm), 48000, 2, 64);
        source = ramp;
        for (int track = 0; track < 2; ++track)
            ASSERT_TRUE(engine->addPreparedClip(track, track + 1, ramp, firstSample, 0, 64));
    }

    void TearDown() override {
        daw::test::afterTransportCommandPublication = nullptr;
        oboe::AudioStream::beforeOutputStartCompletion = nullptr;
        transitionTest = nullptr;
        AudioEngineM5StoppedBoundary::TearDown();
    }

    void changeGain() { engine->setTrackMixParams(0, 0.5F, 0, false, false); }

    void expectTransition(TransitionResult result, std::int64_t position) {
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.lastTransition);
        EXPECT_EQ(status.lastTransition->result, result);
        EXPECT_EQ(status.lastTransition->projectSample, position);
        EXPECT_FALSE(status.active);
        EXPECT_FALSE(status.blockResult);
        EXPECT_EQ(status.effectiveLatencySamples, 0);
    }

    void compareM4(std::int64_t position, int frames) {
        const auto actual = block(frames);
        EXPECT_EQ(engine->playheadFrames(), position + frames);
        // Start a separate M4 engine directly, with no M5 configuration or transition.
        auto reference = std::make_unique<daw::AudioEngine>();
        const auto pcm = source.lock();
        ASSERT_TRUE(reference->addPreparedClip(0, 1, pcm, firstSample, 0, 64));
        ASSERT_TRUE(reference->addPreparedClip(1, 2, pcm, firstSample, 0, 64));
        reference->setTrackRole(0, dsp::TrackRole::Bass);
        reference->setTrackRole(1, dsp::TrackRole::Vocal);
        reference->setTrackMixParams(0, 0.5F, 0, false, false);
        reference->setPlayheadFrames(position);
        const auto restarted = Streams::output;
        ASSERT_TRUE(reference->startTransport());
        const auto expected = block(frames);
        reference.reset();
        Streams::output = restarted;
        float peak = 0;
        float referencePeak = 0;
        float maxAbs = 0;
        for (int i = 0; i < 2 * frames; ++i) {
            EXPECT_TRUE(std::isfinite(actual[i]));
            EXPECT_TRUE(std::isfinite(expected[i]));
            peak = std::max(peak, std::abs(actual[i]));
            referencePeak = std::max(referencePeak, std::abs(expected[i]));
            maxAbs = std::max(maxAbs, std::abs(actual[i] - expected[i]));
        }
        std::cout << "M4 restart witness: position=" << position << " samples=" << 2 * frames
                  << " peak=" << peak << " referencePeak=" << referencePeak << " maxAbs=" << maxAbs
                  << '\n';
        EXPECT_GT(referencePeak, 0.0F);
        EXPECT_LE(maxAbs, 2e-6F);
    }

    void whileDraining(const std::function<void()> &duringDrain,
                       std::optional<std::int64_t> seek = std::nullopt) {
        const auto oldOutput = Streams::output;
        oldOutput->serializeOutputStop = false;
        daw::test::beforeM5PcmRead = pauseTelemetry;
        daw::test::outputWaitingForReaders = signalDrain;
        Block oldBlock{};
        std::thread callback([&] { oldOutput->process(oldBlock.data(), 16); });
        telemetryEntered.acquire();
        EXPECT_EQ(engine->playheadFrames(), firstSample);
        if (seek)
            engine->setPlayheadFrames(*seek);
        std::thread editor([&] { changeGain(); });
        draining.acquire();
        duringDrain();
        resumeTelemetry.release();
        callback.join();
        editor.join();
        daw::test::beforeM5PcmRead = nullptr;
        daw::test::outputWaitingForReaders = nullptr;
    }

    void observeCompetingCommand() {
        daw::test::afterTransportCommandPublication = [] { transitionTest->command.release(); };
    }

    static void signalDrain() { transitionTest->draining.release(); }

    static void pauseOverlappingCommands() {
        auto &test = *transitionTest;
        if (test.commandPublications++ == 0)
            test.publication.pause();
        else
            test.delivery.pause();
    }

    static inline AudioEngineM5Transition *transitionTest = nullptr;
    std::binary_semaphore draining{0};
    std::binary_semaphore command{0};
    unsigned commandPublications = 0;
};

TEST_F(AudioEngineM5Transition, SplitSourceIsChargedOnceAfterLastSlotRetires) {
    using namespace dsp::m5;
    const auto initial = daw::AudioEngine::m5MemoryUsageForTest();
    auto pcm = source.lock();
    ASSERT_TRUE(pcm);
    const auto bytes = pcm->byteSize();
    ASSERT_TRUE(engine->addPreparedClip(0, 3, pcm, firstSample + 16, 16, 48));
    pcm.reset();
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    const auto gainedPcm = [&] { return daw::AudioEngine::m5MemoryUsageForTest().pcm; };
    const auto whileBorrowed = gainedPcm();
    EXPECT_TRUE(engine->removeTrackClip(0, 1));
    EXPECT_TRUE(engine->removeTrackClip(0, 3));
    EXPECT_EQ(gainedPcm(), whileBorrowed);
    EXPECT_TRUE(engine->removeTrackClip(1, 2));
    EXPECT_EQ(gainedPcm(), whileBorrowed + bytes);
    EXPECT_FALSE(source.expired());
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    engine->advanceM5Preparation();
    EXPECT_TRUE(source.expired());
    EXPECT_EQ(gainedPcm(), initial.pcm);
}

TEST_F(AudioEngineM5Transition, GainRestartsWithCompleteM4AndLaterEditsKeepStream) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto oldOutput = Streams::output;
    changeGain();
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_FALSE(oldOutput->started);
    ASSERT_NE(Streams::output, oldOutput);
    const auto restarted = Streams::output;
    EXPECT_EQ(Streams::outputOpenAttempts, 2u);
    EXPECT_EQ(restarted->starts, 1);
    expectTransition(TransitionResult::RestartedM4, firstSample);
    compareM4(firstSample, 64);
    const auto attempts = Streams::outputOpenAttempts;
    engine->setTrackMixParams(0, 0.75F, 0, false, false);
    EXPECT_TRUE(restarted->started);
    EXPECT_EQ(Streams::outputOpenAttempts, attempts);
    EXPECT_EQ(Streams::output, restarted);
    EXPECT_EQ(restarted->starts, 1);
}

TEST_F(AudioEngineM5Transition, EquivalentRefreshKeepsActiveDuringPreparation) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto active = engine->m5PreparationStatus().active;
    const auto stream = Streams::output;
    block(16);
    ASSERT_EQ(submitWithIdentity(active->identity, engine->m5ProjectContext().value(), {}, {}),
              Result::Accepted);
    before.entered.acquire();
    EXPECT_TRUE(stream->started);
    const auto preparing = engine->m5PreparationStatus();
    EXPECT_EQ(preparing.state, State::Rendering);
    EXPECT_EQ(preparing.requestedIdentity, captures.back().identity);
    EXPECT_FALSE(preparing.ready);
    EXPECT_EQ(preparing.blockResult, PathStatus::Ready);
    EXPECT_TRUE(preparing.active);
    if (preparing.active) {
        EXPECT_EQ(preparing.active->generation, active->generation);
    }
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    EXPECT_TRUE(engine->advanceM5Preparation().ready);
}

TEST_F(AudioEngineM5Transition, EquivalentReadyPreservesPcmUntilNextStoppedStart) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    auto reference = std::make_unique<daw::AudioEngine>();
    const auto pcm = source.lock();
    for (int track = 0; track < 2; ++track) {
        reference->setTrackRole(track, track == 0 ? dsp::TrackRole::Bass : dsp::TrackRole::Vocal);
        ASSERT_TRUE(reference->addPreparedClip(track, track + 1, pcm, firstSample, 0, 64));
    }
    ASSERT_TRUE(commitM5Project(*reference));
    ASSERT_TRUE(reference->setM5Configuration(configuration(true), version));
    const auto context = reference->m5ProjectContext().value();
    auto id = snapshotIdentity(*reference);
    id.endSample = firstSample + 64;
    ASSERT_EQ(reference->submitM5Preparation(id, context.projectId, context.sessionGeneration,
                                             context.engineEpoch, dsp::m5::M5PcmStream, 1,
                                             directory.path() / "reference"),
              Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(reference->waitForM5WorkerStoppedForTest(captures.back().identity,
                                                         captures.back().generation));
    ASSERT_TRUE(reference->advanceM5Preparation().ready);
    reference->setPlayheadFrames(firstSample);
    ASSERT_TRUE(reference->startTransport());
    ASSERT_TRUE(reference->m5PreparationStatus().active);
    const std::array expected{block(16), block(16), block(16)};
    const auto referenceLatency = reference->m5PreparationStatus().effectiveLatencySamples;
    reference.reset();

    ASSERT_TRUE(prepare());
    ASSERT_TRUE(startAt());
    const auto active = engine->m5PreparationStatus().active.value();
    const auto stream = Streams::output;
    const auto attempts = Streams::outputOpenAttempts;
    const auto first = block(16);
    ASSERT_EQ(submitWithIdentity(active.identity, engine->m5ProjectContext().value(), {}, {}),
              Result::Accepted);
    before.entered.acquire();
    const auto during = block(16);
    const auto sample = engine->playheadFrames();
    EXPECT_EQ(sample, firstSample + 32);
    EXPECT_EQ(engine->m5PreparationStatus().effectiveLatencySamples, referenceLatency);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto published = engine->advanceM5Preparation();
    ASSERT_TRUE(published.ready);
    ASSERT_TRUE(published.active);
    EXPECT_EQ(published.state, State::Ready);
    EXPECT_EQ(published.requestedIdentity, published.ready->identity);
    EXPECT_EQ(published.blockResult, PathStatus::Ready);
    EXPECT_NE(published.ready->generation, active.generation);
    EXPECT_EQ(published.active->generation, active.generation);
    EXPECT_EQ(published.effectiveLatencySamples, referenceLatency);
    EXPECT_EQ(engine->playheadFrames(), sample);
    EXPECT_EQ(Streams::outputOpenAttempts, attempts);
    EXPECT_EQ(Streams::output, stream);
    EXPECT_TRUE(stream->started);
    EXPECT_EQ(stream->starts, 1);
    EXPECT_EQ(stream->closes, 0);
    const std::array actual{first, during, block(16)};
    float peak = 0;
    float maxAbs = 0;
    for (std::size_t chunk = 0; chunk < actual.size(); ++chunk) {
        for (std::size_t i = 0; i < 32; ++i) {
            EXPECT_TRUE(std::isfinite(actual[chunk][i]));
            EXPECT_TRUE(std::isfinite(expected[chunk][i]));
            peak = std::max(peak, std::abs(expected[chunk][i]));
            maxAbs = std::max(maxAbs, std::abs(actual[chunk][i] - expected[chunk][i]));
        }
    }
    std::cout << "M5 refresh witness: samples=96 referencePeak=" << peak << " maxAbs=" << maxAbs
              << " latency=" << referenceLatency << '\n';
    EXPECT_GT(peak, 0.0F);
    EXPECT_LE(maxAbs, 2e-6F);
    EXPECT_EQ(engine->playheadFrames(), firstSample + 48);
    engine->stopTransport();
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(stream->started);
    ASSERT_TRUE(startAt());
    const auto activated = engine->m5PreparationStatus();
    ASSERT_TRUE(activated.active);
    EXPECT_EQ(activated.active->generation, published.ready->generation);
    EXPECT_EQ(activated.state, State::Active);
    EXPECT_EQ(activated.requestedIdentity, published.ready->identity);
    EXPECT_FALSE(activated.ready);
    EXPECT_FALSE(activated.blockResult);
    EXPECT_EQ(activated.effectiveLatencySamples, 0);
}

TEST_F(AudioEngineM5Transition, ExportSnapshotPinsReadyResourcesAcrossInvalidation) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_TRUE(prepare());
    const auto before = engine->m5PreparationStatus();
    ASSERT_TRUE(before.ready);

    auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot);
    ASSERT_TRUE(snapshot->valid);
    EXPECT_EQ(snapshot->identity, before.ready->identity);
    EXPECT_EQ(snapshot->generation, before.ready->generation);
    EXPECT_EQ(snapshot->startSample, before.ready->startSample);
    EXPECT_EQ(snapshot->endSample, before.ready->endSample);
    EXPECT_NE(snapshot->bass, nullptr);

    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    EXPECT_TRUE(snapshot->bass);
}

TEST_F(AudioEngineM5Transition, CapturedM5SnapshotExportsFloatPcmWithLiveParity) {
    using namespace dsp;
    using namespace dsp::m5;
    // The process-wide root lease outlives both the engine and any export pin.
    ASSERT_TRUE(daw::AudioEngine::reconcileM5CacheRootForTest(directory.path() / "m5"));
    const auto diskBefore = daw::AudioEngine::m5DiskCacheBytesForTest();
    const auto memoryBefore = daw::AudioEngine::m5MemoryUsageForTest();
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_TRUE(prepare());
    auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot);
    ASSERT_TRUE(startAt());
    const auto live = block();
    ASSERT_EQ(engine->m5PreparationStatus().blockResult, M5PathStatus::Ready);
    auto secondPin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(secondPin);
    EXPECT_EQ(secondPin->generation, snapshot->generation);
    const auto memoryLive = daw::AudioEngine::m5MemoryUsageForTest();
    EXPECT_EQ(memoryLive.worker, memoryBefore.worker);
    EXPECT_GT(memoryLive.pcm, memoryBefore.pcm);
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    engine->advanceM5Preparation();
    const auto memoryAfterLive = daw::AudioEngine::m5MemoryUsageForTest();
    EXPECT_GT(memoryAfterLive.aggregate, memoryBefore.aggregate);
    EXPECT_LT(memoryAfterLive.aggregate, memoryLive.aggregate);
    EXPECT_EQ(memoryAfterLive.pcm, memoryBefore.pcm);
    EXPECT_EQ(memoryAfterLive.timeline, memoryBefore.timeline);
    EXPECT_EQ(memoryAfterLive.worker, memoryBefore.worker);

    const auto path = (directory.path() / "export-input.wav").string();
    const auto output = (directory.path() / "export-output.wav").string();
    WavWriter writer;
    const auto pcm = source.lock();
    ASSERT_TRUE(pcm);
    ASSERT_TRUE(writer.open(path, 48000, 2, WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(pcm->samples.data(), 64));
    ASSERT_TRUE(writer.close());
    std::array<MixdownTrackSpec, 2> tracks{};
    tracks[0].role = TrackRole::Bass;
    tracks[1].role = TrackRole::Vocal;
    tracks[0].trackIndex = 0;
    tracks[1].trackIndex = 1;
    for (auto &track : tracks) {
        track.wavPath = path;
        track.startFrame = firstSample;
    }
    const auto result =
        exportMixToWav(tracks, output, WavFormat::Float32, 1.0F, 64, {}, {},
                       {false, firstSample, firstSample + 64}, {}, 1.0F, false, 48000, &*snapshot);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.requested, ExportProcessing::M5);
    EXPECT_EQ(result.effective, ExportProcessing::M5);
    EXPECT_EQ(result.bundleIdentity, snapshot->identity);
    EXPECT_EQ(result.bundleGeneration, snapshot->generation);
    WavReader reader;
    ASSERT_TRUE(reader.open(output));
    ASSERT_EQ(reader.totalFrames(), 64u);
    Block offline{};
    ASSERT_EQ(reader.readFrames(offline.data(), 64), 64u);
    float maxAbs = 0.0F;
    for (std::size_t i = 0; i < live.size(); ++i) {
        ASSERT_TRUE(std::isfinite(live[i]) && std::isfinite(offline[i]));
        maxAbs = std::max(maxAbs, std::abs(live[i] - offline[i]));
    }
    RecordProperty("samples", live.size());
    RecordProperty("max_abs", std::to_string(maxAbs));
    EXPECT_LE(maxAbs, 1e-6F);

    constexpr std::size_t offset = 12;
    constexpr std::size_t subrangeFrames = 17;
    const auto subrangeOutput = (directory.path() / "export-subrange.wav").string();
    constexpr auto subrangeStart = firstSample + static_cast<std::int64_t>(offset);
    const dsp::ExportRange subrange{false, subrangeStart,
                                    subrangeStart + static_cast<std::int64_t>(subrangeFrames)};
    ASSERT_GT(subrange.startFrame, snapshot->startSample);
    ASSERT_LT(subrange.endFrame, snapshot->endSample);
    const auto subrangeResult =
        exportMixToWav(tracks, subrangeOutput, WavFormat::Float32, 1.0F, 8, {}, {}, subrange, {},
                       1.0F, false, 48000, &*snapshot);
    ASSERT_TRUE(subrangeResult.ok) << subrangeResult.error;
    EXPECT_EQ(subrangeResult.effective, ExportProcessing::M5);
    EXPECT_EQ(subrangeResult.bundleIdentity, snapshot->identity);
    EXPECT_EQ(subrangeResult.framesWritten, subrangeFrames);
    WavReader subrangeReader;
    ASSERT_TRUE(subrangeReader.open(subrangeOutput));
    ASSERT_EQ(subrangeReader.totalFrames(), subrangeFrames);
    std::array<float, subrangeFrames * 2> subrangeSamples{};
    ASSERT_EQ(subrangeReader.readFrames(subrangeSamples.data(), subrangeFrames), subrangeFrames);
    for (std::size_t i = 0; i < subrangeSamples.size(); ++i)
        EXPECT_NEAR(subrangeSamples[i], offline[offset * 2 + i], 1e-6F);

    std::filesystem::path cachePcm;
    for (const auto &file : std::filesystem::recursive_directory_iterator(directory.path())) {
        if (file.path().filename() == "bass.pcm")
            cachePcm = file.path();
    }
    ASSERT_FALSE(cachePcm.empty());
    const auto charged = daw::AudioEngine::m5DiskCacheBytesForTest();
    EXPECT_GT(charged, diskBefore);
    // Export retains the backing files while engine replacement releases Live memory.
    engine.reset();
    engine = std::make_unique<daw::AudioEngine>();
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), charged);
    const auto memoryPinned = daw::AudioEngine::m5MemoryUsageForTest();
    EXPECT_EQ(memoryPinned.aggregate, memoryAfterLive.aggregate);
    EXPECT_EQ(memoryPinned.pcm, memoryBefore.pcm);
    EXPECT_EQ(memoryPinned.timeline, memoryBefore.timeline);
    EXPECT_EQ(memoryPinned.worker, memoryBefore.worker);
    RecordProperty("live_pcm_reserved_bytes", std::to_string(memoryLive.pcm - memoryBefore.pcm));
    RecordProperty("export_memory_reserved_bytes",
                   std::to_string(memoryPinned.aggregate - memoryBefore.aggregate));
    RecordProperty("export_disk_reserved_bytes", std::to_string(charged - diskBefore));
    const auto afterReplacement =
        exportMixToWav(tracks, subrangeOutput, WavFormat::Float32, 1.0F, 8, {}, {}, subrange, {},
                       1.0F, false, 48000, &*secondPin);
    ASSERT_TRUE(afterReplacement.ok) << afterReplacement.error;
    EXPECT_EQ(afterReplacement.bundleGeneration, secondPin->generation);
    const std::atomic_bool cancelled{true};
    const auto cancelledExport =
        exportMixToWav(tracks, subrangeOutput, WavFormat::Float32, 1.0F, 8, {}, {}, subrange, {},
                       1.0F, false, 48000, &*snapshot, &cancelled);
    EXPECT_FALSE(cancelledExport.ok);
    EXPECT_EQ(cancelledExport.fallbackReason, M5PathStatus::Unavailable);
    EXPECT_FALSE(cancelledExport.canSelectM4);
    EXPECT_TRUE(std::filesystem::exists(cachePcm));
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), charged);
    ASSERT_TRUE(std::filesystem::remove(cachePcm));
    const auto failedSubrange =
        exportMixToWav(tracks, subrangeOutput, WavFormat::Float32, 1.0F, 8, {}, {}, subrange, {},
                       1.0F, false, 48000, &*snapshot);
    EXPECT_FALSE(failedSubrange.ok);
    EXPECT_EQ(failedSubrange.effective, ExportProcessing::None);
    EXPECT_EQ(failedSubrange.fallbackReason, M5PathStatus::Invalid);
    const auto failed =
        exportMixToWav(tracks, output, WavFormat::Float32, 1.0F, 64, {}, {},
                       {false, firstSample, firstSample + 64}, {}, 1.0F, false, 48000, &*snapshot);
    EXPECT_FALSE(failed.ok);
    EXPECT_EQ(failed.requested, ExportProcessing::M5);
    EXPECT_EQ(failed.effective, ExportProcessing::None);
    EXPECT_EQ(failed.fallbackReason, M5PathStatus::Invalid);
    EXPECT_TRUE(failed.canSelectM4);
    WavReader preserved;
    ASSERT_TRUE(preserved.open(output));
    Block unchanged{};
    ASSERT_EQ(preserved.readFrames(unchanged.data(), 64), 64u);
    EXPECT_EQ(unchanged, offline);
    WavReader preservedSubrange;
    ASSERT_TRUE(preservedSubrange.open(subrangeOutput));
    decltype(subrangeSamples) unchangedSubrange{};
    ASSERT_EQ(preservedSubrange.readFrames(unchangedSubrange.data(), subrangeFrames),
              subrangeFrames);
    EXPECT_EQ(unchangedSubrange, subrangeSamples);
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), charged);
    snapshot.reset();
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), charged);
    secondPin.reset();
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), diskBefore);
    for (const auto &capture : captures)
        EXPECT_TRUE(capture.pcm.expired());
    // Fixture-only weak observers keep the charged control blocks allocated.
    captures.clear();
    EXPECT_EQ(daw::AudioEngine::m5MemoryUsageForTest().aggregate, memoryBefore.aggregate);
    EXPECT_FALSE(std::filesystem::exists(cachePcm.parent_path()));
}

TEST_F(AudioEngineM5Transition, FailedRefreshKeepsActiveAndItsLatency) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    block(16);
    const auto previous = engine->m5PreparationStatus();
    const auto stream = Streams::output;
    const auto badRoot = directory.path() / "file";
    ASSERT_EQ(submitWithIdentity(previous.active->identity, engine->m5ProjectContext().value(), {},
                                 badRoot),
              Result::Accepted);
    before.entered.acquire();
    ASSERT_NO_FATAL_FAILURE(blockAdmittedCacheRoot(badRoot));
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto failed = engine->advanceM5Preparation();
    ASSERT_TRUE(failed.active);
    EXPECT_EQ(failed.active->generation, previous.active->generation);
    EXPECT_EQ(failed.state, State::Failed);
    EXPECT_EQ(failed.requestedIdentity, captures.back().identity);
    EXPECT_FALSE(failed.ready);
    EXPECT_EQ(failed.blockResult, PathStatus::Ready);
    EXPECT_EQ(failed.effectiveLatencySamples, previous.effectiveLatencySamples);
    EXPECT_EQ(engine->playheadFrames(), firstSample + 16);
    EXPECT_EQ(Streams::output, stream);
    EXPECT_TRUE(stream->started);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
}

TEST_F(AudioEngineM5Transition, GlueConfigurationChangeCannotKeepOldActive) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    block(16);
    const auto active = engine->m5PreparationStatus();
    ASSERT_TRUE(active.active);
    ASSERT_GT(active.effectiveLatencySamples, 0);
    const auto stream = Streams::output;
    const auto context = engine->m5ProjectContext().value();
    ASSERT_TRUE(engine->setM5Configuration(configuration(false), version));
    const auto updatedContext = engine->m5ProjectContext().value();
    EXPECT_GT(updatedContext.settingsRevision, context.settingsRevision);
    EXPECT_FALSE(stream->started);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_EQ(submitWithIdentity(active.active->identity, context, {}, {}), Result::Invalid);
    auto replacementIdentity = snapshotIdentity(*engine);
    replacementIdentity.endSample = firstSample + 64;
    ASSERT_EQ(submitWithIdentity(replacementIdentity, updatedContext, {}, {}), Result::Accepted);
    before.entered.acquire();
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_TRUE(engine->advanceM5Preparation().ready);
    ASSERT_TRUE(startAt());
    block(16);
    const auto replacement = engine->m5PreparationStatus();
    ASSERT_TRUE(replacement.active);
    EXPECT_NE(replacement.active->generation, active.active->generation);
    EXPECT_EQ(replacement.blockResult, PathStatus::Ready);
    EXPECT_LT(replacement.effectiveLatencySamples, active.effectiveLatencySamples);
}

TEST_F(AudioEngineM5Transition, ContinuousEditsRenderOnlyLatestAndRestartM4Once) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto old = Streams::output;
    changeGain();
    const auto restarted = Streams::output;
    ASSERT_NE(old, restarted);
    EXPECT_FALSE(old->started);
    EXPECT_EQ(old->closes, 1);
    auto request = [&] {
        auto id = snapshotIdentity(*engine);
        id.endSample = firstSample + 64;
        return submitWithIdentity(id, engine->m5ProjectContext().value(), {}, {});
    };
    ASSERT_EQ(request(), Result::Accepted);
    before.entered.acquire();
    engine->setTrackMixParams(0, 0.75F, 0, false, false);
    ASSERT_EQ(request(), Result::Accepted);
    ASSERT_TRUE(engine->updateTrackClip(0, 1, firstSample, 0, 63));
    ASSERT_EQ(request(), Result::Accepted);
    ASSERT_TRUE(engine->updateTrackClip(0, 1, firstSample, 0, 64));
    changeGain();
    ASSERT_EQ(request(), Result::Accepted);
    EXPECT_TRUE(cancellation->load());
    EXPECT_TRUE(captures[captures.size() - 2].pcm.expired());
    before.resume.release();
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto latest = engine->advanceM5Preparation();
    ASSERT_TRUE(latest.ready);
    EXPECT_EQ(latest.ready->identity, captures.back().identity);
    EXPECT_EQ(latest.ready->identity.sourceRevision, engine->m5ProjectContext()->sourceRevision);
    EXPECT_EQ(latest.ready->identity.settingsRevision,
              engine->m5ProjectContext()->settingsRevision);
    expectTransition(TransitionResult::RestartedM4, firstSample);
    EXPECT_EQ(Streams::output, restarted);
    EXPECT_EQ(Streams::outputOpenAttempts, 2u);
    EXPECT_TRUE(restarted->started);
    EXPECT_EQ(restarted->starts, 1);
    EXPECT_EQ(restarted->closes, 0);
    compareM4(firstSample, 64);
    engine->stopTransport();
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->m5PreparationStatus().active->generation, latest.ready->generation);
}

class AudioEngineM5Deferred : public AudioEngineM5StoppedBoundary {
  protected:
    void occupyBothEntries() {
        ASSERT_NO_FATAL_FAILURE(startActive(true));
        original = engine->m5PreparationStatus().active->identity;
        ASSERT_EQ(refresh(), Result::Accepted);
        before.entered.acquire();
    }

    Result refresh() {
        return submitWithIdentity(original, engine->m5ProjectContext().value(), {}, {});
    }

    dsp::m5::M5RenderIdentity original;
};

TEST_F(AudioEngineM5Deferred, BackpressureRetainsOnlyLatestMetadataUntilPump) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    const auto stream = Streams::output;
    ASSERT_EQ(refresh(), Result::Backpressured);
    const auto deferred = engine->m5PreparationStatus().requestedIdentity;
    ASSERT_TRUE(deferred);
    ASSERT_EQ(refresh(), Result::Backpressured);
    const auto latest = engine->m5PreparationStatus().requestedIdentity;
    ASSERT_TRUE(latest);
    EXPECT_GT(latest->request, deferred->request);
    const auto context = engine->m5ProjectContext().value();
    auto stale = original;
    --stale.sourceRevision;
    EXPECT_EQ(submitWithIdentity(stale, context, {}, {}), Result::Invalid);
    EXPECT_EQ(submitWithIdentity(original, context, {}, std::string(4096, 'x')), Result::Invalid);
    EXPECT_EQ(submitWithIdentity(original, context, {}, std::string("a\0b", 3)), Result::Invalid);
    EXPECT_EQ(engine->m5PreparationStatus().requestedIdentity, latest);
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Deferred);
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Deferred);
    EXPECT_EQ(captures.size(), 2u);
    EXPECT_FALSE(captures[1].pcm.expired());
    EXPECT_TRUE(cancellation->load());
    before.resume.release();
    ASSERT_TRUE(stopped(captures[1]));
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Rendering);
    before.entered.acquire();
    EXPECT_EQ(captures.size(), 3u);
    EXPECT_EQ(captures.back().identity, latest);
    EXPECT_TRUE(captures[1].pcm.expired());
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto status = engine->advanceM5Preparation();
    ASSERT_TRUE(status.ready);
    ASSERT_TRUE(status.active);
    EXPECT_EQ(status.ready->identity, latest);
    EXPECT_EQ(status.active->identity, original);
    EXPECT_EQ(Streams::output, stream);
    EXPECT_TRUE(stream->started);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
}

TEST_F(AudioEngineM5Deferred, SupersededReadyCannotActivateBeforeDeferredReplacementCompletes) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    daw::test::afterM5WorkerDelivery = pauseAfterDelivery;
    before.resume.release();
    delivery.entered.acquire();
    const auto published = engine->advanceM5Preparation();
    ASSERT_TRUE(published.ready);
    ASSERT_TRUE(published.active);
    ASSERT_EQ(refresh(), Result::Backpressured);
    const auto deferred = engine->m5PreparationStatus();
    ASSERT_TRUE(deferred.requestedIdentity);
    EXPECT_NE(deferred.requestedIdentity, published.ready->identity);
    EXPECT_FALSE(deferred.ready);
    engine->stopTransport();
    EXPECT_FALSE(engine->isTransportActive());
    delivery.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    daw::test::afterM5WorkerDelivery = nullptr;
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Rendering);
    before.entered.acquire();
    ASSERT_TRUE(startAt());
    const auto fallback = engine->m5PreparationStatus();
    EXPECT_EQ(fallback.requestedIdentity, deferred.requestedIdentity);
    EXPECT_EQ(fallback.state, State::Rendering);
    EXPECT_FALSE(fallback.ready);
    EXPECT_FALSE(fallback.active);
    EXPECT_FALSE(fallback.blockResult);
    EXPECT_EQ(fallback.effectiveLatencySamples, 0);
    EXPECT_NEAR(block().front(), 0.35355339F, 2e-6F);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto ready = engine->advanceM5Preparation();
    ASSERT_TRUE(ready.ready);
    EXPECT_EQ(ready.ready->identity, deferred.requestedIdentity);
    EXPECT_FALSE(ready.active);
    EXPECT_TRUE(engine->isTransportActive());
    engine->stopTransport();
    ASSERT_TRUE(startAt());
    const auto activated = engine->m5PreparationStatus();
    ASSERT_TRUE(activated.active);
    EXPECT_EQ(activated.active->identity, deferred.requestedIdentity);
}

TEST_F(AudioEngineM5Deferred, PermanentBudgetRejectionEndsDeferralWithoutInterruptingActive) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    block(16);
    const auto running = engine->m5PreparationStatus();
    ASSERT_TRUE(running.active);
    ASSERT_GT(running.effectiveLatencySamples, 0);
    const auto stream = Streams::output;
    dsp::m5::M5RenderBudget tight;
    tight.workerTemp = 1;
    ASSERT_EQ(submitWithIdentity(original, engine->m5ProjectContext().value(), tight, {}),
              Result::Backpressured);
    const auto deferred = engine->m5PreparationStatus();
    ASSERT_TRUE(deferred.requestedIdentity);
    EXPECT_EQ(deferred.state, State::Deferred);
    EXPECT_FALSE(deferred.ready);
    EXPECT_EQ(deferred.blockResult, PathStatus::Ready);
    EXPECT_EQ(deferred.effectiveLatencySamples, running.effectiveLatencySamples);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Rendering);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    for (int i = 0; i < 2; ++i) {
        const auto status = engine->advanceM5Preparation();
        ASSERT_TRUE(status.active);
        EXPECT_EQ(status.active->identity, original);
        EXPECT_EQ(status.requestedIdentity, deferred.requestedIdentity);
        EXPECT_EQ(status.state, State::ResourceLimited);
        EXPECT_FALSE(status.ready);
        EXPECT_EQ(status.blockResult, PathStatus::Ready);
        EXPECT_EQ(status.effectiveLatencySamples, running.effectiveLatencySamples);
    }
    EXPECT_EQ(captures.size(), 3u);
    EXPECT_TRUE(captures.back().pcm.expired());
    EXPECT_EQ(Streams::output, stream);
    EXPECT_TRUE(stream->started);
    EXPECT_EQ(stream->closes, 0);
}

TEST_F(AudioEngineM5Deferred, CancellationClearsIntentWithoutStoppingCompatibleActive) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    ASSERT_EQ(refresh(), Result::Backpressured);
    EXPECT_TRUE(engine->cancelM5Preparation());
    EXPECT_FALSE(engine->m5PreparationStatus().requestedIdentity);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto status = engine->advanceM5Preparation();
    EXPECT_EQ(status.state, State::Cancelled);
    ASSERT_TRUE(status.active);
    EXPECT_EQ(status.active->identity, original);
    EXPECT_EQ(captures.size(), 2u);
    EXPECT_TRUE(Streams::output->started);
}

TEST_F(AudioEngineM5Deferred, ProjectReplacementWinsBetweenReclamationAndDeferredCapture) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    ASSERT_EQ(refresh(), Result::Backpressured);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    daw::test::beforeM5DeferredCapture = pausePublication;
    daw::AudioEngine::M5PreparationStatus result;
    std::thread pump([&] { result = engine->advanceM5Preparation(); });
    publication.entered.acquire();
    EXPECT_TRUE(captures.back().pcm.expired());
    EXPECT_TRUE(commitM5Project(*engine, "B", kProjectGeneration + 1));
    publication.resume.release();
    pump.join();
    EXPECT_EQ(result.state, State::Stale);
    EXPECT_FALSE(result.requestedIdentity);
    EXPECT_FALSE(result.ready);
    EXPECT_EQ(captures.size(), 2u);
}

TEST_F(AudioEngineM5Deferred, IncompatibleRequestWaitsForStopInsteadOfRestarting) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    auto shorter = original;
    --shorter.endSample;
    ASSERT_EQ(submitWithIdentity(shorter, engine->m5ProjectContext().value(), {}, {}),
              Result::Backpressured);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Deferred);
    EXPECT_EQ(captures.size(), 2u);
    EXPECT_TRUE(Streams::output->started);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    engine->stopTransport();
    ASSERT_TRUE(startAt());
    const auto fallback = engine->m5PreparationStatus();
    EXPECT_EQ(fallback.state, State::Deferred);
    EXPECT_TRUE(fallback.requestedIdentity);
    EXPECT_FALSE(fallback.ready);
    EXPECT_FALSE(fallback.active);
    EXPECT_FALSE(fallback.blockResult);
    EXPECT_EQ(fallback.effectiveLatencySamples, 0);
    EXPECT_NEAR(block().front(), 0.35355339F, 2e-6F);
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Rendering);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_TRUE(engine->advanceM5Preparation().ready);
    engine->stopTransport();
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->m5PreparationStatus().active->identity, captures.back().identity);
}

enum class DeferredRevocation { Source, Settings, Replace, Close, Shutdown };
class AudioEngineM5DeferredRevocation : public AudioEngineM5Deferred,
                                        public testing::WithParamInterface<DeferredRevocation> {};

TEST_P(AudioEngineM5DeferredRevocation, ObsoleteIntentIsNeverCaptured) {
    ASSERT_NO_FATAL_FAILURE(occupyBothEntries());
    ASSERT_EQ(refresh(), Result::Backpressured);
    auto expected = State::Stale;
    switch (GetParam()) {
    case DeferredRevocation::Source:
        ASSERT_TRUE(engine->updateTrackClip(0, 1, firstSample, 0, 63));
        break;
    case DeferredRevocation::Settings:
        engine->setTrackMixParams(0, 0.5F, 0, false, false);
        break;
    case DeferredRevocation::Replace:
        ASSERT_TRUE(commitM5Project(*engine, "B", kProjectGeneration + 1));
        break;
    case DeferredRevocation::Close:
        engine->closeM5ProjectContext();
        break;
    case DeferredRevocation::Shutdown: {
        expected = State::Shutdown;
        daw::test::afterM5ShutdownInvalidation = signalShutdownInvalidated;
        std::thread shutdown([&] { engine->shutdownM5Preparation(); });
        shutdownInvalidated.acquire();
        before.resume.release();
        shutdown.join();
        EXPECT_EQ(refresh(), Result::Shutdown);
        break;
    }
    }
    if (expected != State::Shutdown) {
        before.resume.release();
        ASSERT_TRUE(stopped(captures.back()));
    }
    const auto status = engine->advanceM5Preparation();
    EXPECT_EQ(status.state, expected);
    EXPECT_FALSE(status.requestedIdentity);
    EXPECT_FALSE(status.ready);
    EXPECT_FALSE(status.active);
    EXPECT_EQ(captures.size(), 2u);
}

std::string deferredRevocationName(const testing::TestParamInfo<DeferredRevocation> &info) {
    constexpr std::array names{"Source", "Settings", "Replace", "Close", "Shutdown"};
    return names[static_cast<std::size_t>(info.param)];
}

INSTANTIATE_TEST_SUITE_P(Deferred, AudioEngineM5DeferredRevocation,
                         testing::Values(DeferredRevocation::Source, DeferredRevocation::Settings,
                                         DeferredRevocation::Replace, DeferredRevocation::Close,
                                         DeferredRevocation::Shutdown),
                         deferredRevocationName);

TEST_F(AudioEngineM5Transition, GainWaitsForReaderAndResumesAtDrainedSample) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto oldOutput = Streams::output;
    const auto revision = engine->m5ProjectContext()->settingsRevision;
    whileDraining([&] {
        EXPECT_FALSE(oldOutput->started);
        EXPECT_TRUE(engine->m5PreparationStatus().active);
        EXPECT_FALSE(std::filesystem::is_empty(directory.path() / "m5"));
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
    });

    constexpr auto next = firstSample + 16;
    EXPECT_EQ(engine->playheadFrames(), next);
    ASSERT_NE(Streams::output, oldOutput);
    ASSERT_TRUE(engine->isTransportActive());
    expectTransition(TransitionResult::RestartedM4, next);
    compareM4(next, 32);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision + 1);
}

TEST_F(AudioEngineM5Transition, PendingSeekWinsOverDrainedSampleAndIsNotReplayed) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    constexpr std::int64_t target = 42;
    whileDraining([&] { EXPECT_EQ(engine->playheadFrames(), target); }, target);
    ASSERT_TRUE(engine->isTransportActive());
    expectTransition(TransitionResult::RestartedM4, target);
    EXPECT_EQ(engine->playheadFrames(), target);
    compareM4(target, 8);
    compareM4(target + 8, 8);
}

TEST_F(AudioEngineM5Transition, StopPublishedDuringDrainPreventsRestart) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    std::thread stopper;
    whileDraining([&] {
        stopper = std::thread([&] { engine->stopTransport(); });
        command.acquire();
    });
    stopper.join();
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::Superseded, firstSample + 16);
}

TEST_F(AudioEngineM5Transition, StopDuringDeviceStartRollsBackProvisionalStream) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    oboe::AudioStream::beforeOutputStartCompletion = pausePublication;
    std::thread editor([&] { changeGain(); });
    publication.entered.acquire();
    const auto provisional = Streams::output;
    EXPECT_TRUE(provisional->started);
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_FALSE(engine->isPlaybackActive());
    EXPECT_FALSE(engine->m5PreparationStatus().lastTransition);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(engine->m5PreparationStatus().blockResult);
    EXPECT_EQ(engine->m5PreparationStatus().effectiveLatencySamples, 0);
    EXPECT_GT(block(8).front(), 0.0F);
    EXPECT_EQ(engine->playheadFrames(), firstSample + 8);

    provisional->serializeOutputStop = false;
    daw::test::beforeOutputTelemetry = pauseTelemetry;
    daw::test::outputWaitingForReaders = signalDrain;
    Block inFlight{};
    std::thread reader([&] { provisional->process(inFlight.data(), 8); });
    telemetryEntered.acquire();
    std::thread stopper([&] { engine->stopTransport(); });
    command.acquire();
    publication.resume.release();
    draining.acquire();
    EXPECT_FALSE(provisional->started);
    EXPECT_FALSE(engine->isPlaybackActive());
    EXPECT_FALSE(engine->m5PreparationStatus().lastTransition);
    resumeTelemetry.release();
    reader.join();
    editor.join();
    stopper.join();
    daw::test::beforeOutputTelemetry = nullptr;
    daw::test::outputWaitingForReaders = nullptr;
    EXPECT_EQ(Streams::outputOpenAttempts, 2u);
    EXPECT_EQ(provisional->starts, 1);
    EXPECT_FALSE(provisional->started);
    EXPECT_FALSE(engine->isTransportActive());
    EXPECT_FALSE(engine->isPlaybackActive());
    EXPECT_EQ(engine->playheadFrames(), firstSample + 16);
    expectTransition(TransitionResult::Superseded, firstSample);
    Block late;
    late.fill(1.0F);
    EXPECT_EQ(provisional->callback->onAudioReady(provisional.get(), late.data(), 64),
              oboe::DataCallbackResult::Stop);
    EXPECT_EQ(late, Block{});
}

TEST_F(AudioEngineM5Transition, CancellationPublishedDuringDrainPreventsRestart) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    std::thread cancel;
    whileDraining([&] {
        cancel = std::thread([&] { engine->cancelM5Preparation(); });
        command.acquire();
    });
    cancel.join();
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::Superseded, firstSample + 16);
}

TEST_F(AudioEngineM5Transition, CompletingEarlierSeekDoesNotClearPendingCancellation) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    daw::test::afterTransportCommandPublication = pauseOverlappingCommands;
    constexpr auto target = firstSample + 8;
    std::thread seek([&] { engine->setPlayheadFrames(target); });
    publication.entered.acquire();
    std::thread cancel([&] { engine->cancelM5Preparation(); });
    delivery.entered.acquire();
    publication.resume.release();
    seek.join();

    EXPECT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->playheadFrames(), target);
    changeGain();
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::Superseded, target);
    delivery.resume.release();
    cancel.join();
    daw::test::afterTransportCommandPublication = nullptr;
}

TEST_F(AudioEngineM5Transition, ProjectCloseDuringDrainPreventsRestart) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    std::thread closer;
    whileDraining([&] {
        closer = std::thread([&] { engine->closeM5ProjectContext(); });
        command.acquire();
    });
    closer.join();
    EXPECT_FALSE(engine->m5ProjectContext());
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::Superseded, firstSample + 16);
}

TEST_F(AudioEngineM5Transition, ProjectReplacementDuringDrainPreventsRestart) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    bool replaced = false;
    std::thread replacement;
    whileDraining([&] {
        replacement = std::thread(
            [&] { replaced = commitM5Project(*engine, "replacement", kProjectGeneration + 1); });
        command.acquire();
    });
    replacement.join();
    ASSERT_TRUE(replaced);
    EXPECT_EQ(engine->m5ProjectContext()->projectId, "replacement");
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::Superseded, firstSample + 16);
}

TEST_F(AudioEngineM5Transition, ShutdownDuringDrainPreventsRestartAndReclaims) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    std::thread shutdown;
    whileDraining([&] {
        shutdown = std::thread([&] { engine->shutdownM5Preparation(); });
        command.acquire();
        EXPECT_FALSE(std::filesystem::is_empty(directory.path() / "m5"));
    });
    shutdown.join();
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Shutdown);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::Superseded, firstSample + 16);
}

TEST_F(AudioEngineM5Transition, PendingRecordingTakesPriorityAndGainDoesNotInterruptCapture) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    observeCompetingCommand();
    bool recordingStarted = false;
    std::thread recorder;
    whileDraining([&] {
        recorder = std::thread([&] { recordingStarted = record(firstSample + 16); });
        command.acquire();
        EXPECT_FALSE(Streams::input);
    });
    recorder.join();
    ASSERT_TRUE(recordingStarted);
    ASSERT_TRUE(engine->isRecordingActive());
    expectTransition(TransitionResult::Superseded, firstSample + 16);
    // The only new stream is recording's own monitor; Gain did not open a playback stream.
    EXPECT_EQ(Streams::outputOpenAttempts, 2u);
    const auto input = Streams::input;
    const auto monitor = Streams::output;
    capture(8);
    engine->setTrackMixParams(0, 0.75F, 0, false, false);
    EXPECT_TRUE(engine->isRecordingActive());
    EXPECT_EQ(Streams::input, input);
    EXPECT_EQ(Streams::output, monitor);
    EXPECT_EQ(input->starts, 1);
    EXPECT_EQ(monitor->starts, 1);
    capture(8);
    engine->stopRecording();
    EXPECT_EQ(engine->recordedFrames(), 16);
}

TEST_F(AudioEngineM5Transition, GainLeavesAnActiveM4OverdubOnTheSameStreams) {
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(record(firstSample));
    const auto input = Streams::input;
    const auto output = Streams::output;
    capture(8);
    changeGain();
    EXPECT_TRUE(engine->isRecordingActive());
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_EQ(Streams::input, input);
    EXPECT_EQ(Streams::output, output);
    EXPECT_EQ(input->starts, 1);
    EXPECT_EQ(output->starts, 1);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->m5PreparationStatus().lastTransition);
    capture(8);
    engine->stopRecording();
    EXPECT_EQ(engine->recordedFrames(), 16);
}

TEST_F(AudioEngineM5Transition, OutputOpenFailureLeavesStoppedWithoutRetry) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto previous = Streams::output;
    Streams::failOutputOpen = true;
    changeGain();
    EXPECT_EQ(Streams::outputOpenAttempts, 2u);
    EXPECT_EQ(Streams::output, previous);
    EXPECT_FALSE(previous->started);
    EXPECT_TRUE(engine->hasOutputStreamError());
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::OutputPreparationFailed, firstSample);
}

TEST_F(AudioEngineM5Transition, OutputStartFailureLeavesStoppedWithoutRetry) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto previous = Streams::output;
    Streams::failOutputStart = true;
    changeGain();
    EXPECT_EQ(Streams::outputOpenAttempts, 2u);
    ASSERT_NE(Streams::output, previous);
    EXPECT_EQ(Streams::output->starts, 0);
    EXPECT_FALSE(Streams::output->started);
    EXPECT_FALSE(previous->started);
    EXPECT_TRUE(engine->hasOutputStreamError());
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::OutputStartFailed, firstSample);
}

TEST_F(AudioEngineM5StoppedBoundary, DefaultDisabledEvenWithReadyResources) {
    ASSERT_TRUE(startAt());
    const auto expected = block();
    engine->stopTransport();
    ASSERT_TRUE(prepare());
    ASSERT_TRUE(startAt());
    EXPECT_EQ(block(), expected);
    const auto status = engine->m5PreparationStatus();
    EXPECT_TRUE(status.ready);
    EXPECT_FALSE(status.requested);
    EXPECT_FALSE(status.active);
    EXPECT_FALSE(status.blockResult);
    EXPECT_EQ(status.selection, PathStatus::Disabled);
}

TEST_F(AudioEngineM5StoppedBoundary, ReadyPublicationDoesNotInterceptRunningM4) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(startAt());
    const auto stream = Streams::output;
    const auto expected = block();
    ASSERT_TRUE(prepare());
    EXPECT_TRUE(stream->started);
    EXPECT_EQ(Streams::output, stream);
    EXPECT_EQ(stream->starts, 1);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    ASSERT_TRUE(startAt());
    EXPECT_EQ(block(), expected);
    const auto status = engine->m5PreparationStatus();
    EXPECT_TRUE(status.requested);
    EXPECT_TRUE(status.ready);
    EXPECT_FALSE(status.active);
}

TEST_F(AudioEngineM5StoppedBoundary, StoppedStartPublishesActiveBeforeFirstBlock) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.state, State::Active);
    EXPECT_FALSE(status.ready);
    EXPECT_EQ(status.active->identity, captures.back().identity);
    EXPECT_EQ(status.active->generation, captures.back().generation);
    EXPECT_EQ(status.selection, PathStatus::Ready);
    EXPECT_FALSE(status.blockResult);
}

TEST_F(AudioEngineM5StoppedBoundary, NonzeroPcmDiffersFromM4AndReportsEffectiveLatency) {
    ASSERT_TRUE(startAt());
    const auto m4 = block();
    engine->stopTransport();
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto selected = engine->m5PreparationStatus();
    EXPECT_EQ(selected.effectiveLatencySamples, 0);

    // This fixture has no wet send, Keys, or pitch correction: without a modulation
    // timeline the prepared Bass is neutral. The two centered tracks each contribute
    // 0.25 / sqrt(2). Feed that analytical sum into standalone Glue, without using
    // AudioEngine, SignalPath, the render worker, or captured M4 PCM as reference inputs.
    dsp::m5::Glue referenceGlue;
    ASSERT_TRUE(referenceGlue.prepare({.enabled = true}));
    EXPECT_EQ(selected.declaredLatencySamples, referenceGlue.latencySamples());
    std::array<float, 64> referenceInput{}, expectedLeft{}, expectedRight{};
    const float drySample = 2.0F * 0.25F / std::sqrt(2.0F);
    referenceInput.fill(drySample);
    referenceGlue.process(referenceInput.data(), referenceInput.data(), expectedLeft.data(),
                          expectedRight.data(), referenceInput.size());

    const auto m5 = block();
    float m4Peak = 0, m5Peak = 0, difference = 0, referenceError = 0;
    for (std::size_t i = 0; i < m5.size(); ++i) {
        const auto expected = i % 2 == 0 ? expectedLeft[i / 2] : expectedRight[i / 2];
        ASSERT_TRUE(std::isfinite(m5[i]) && std::isfinite(m4[i]) && std::isfinite(expected));
        EXPECT_NEAR(m4[i], drySample, 2e-6F) << i;
        EXPECT_NEAR(m5[i], expected, 2e-6F) << i;
        referenceError = std::max(referenceError, std::abs(m5[i] - expected));
        m4Peak = std::max(m4Peak, std::abs(m4[i]));
        m5Peak = std::max(m5Peak, std::abs(m5[i]));
        difference = std::max(difference, std::abs(m5[i] - m4[i]));
    }
    EXPECT_GT(m4Peak, 0.01F);
    EXPECT_GT(m5Peak, 0.01F);
    EXPECT_GT(difference, 0.01F);
    const auto effective = engine->m5PreparationStatus();
    EXPECT_EQ(effective.blockResult, PathStatus::Ready);
    EXPECT_EQ(effective.effectiveLatencySamples, selected.declaredLatencySamples);
    RecordProperty("samples", m5.size());
    RecordProperty("m4_peak", std::to_string(m4Peak));
    RecordProperty("m5_peak", std::to_string(m5Peak));
    RecordProperty("max_abs_difference", std::to_string(difference));
    RecordProperty("reference_max_abs_error", testing::PrintToString(referenceError));
}

TEST_F(AudioEngineM5StoppedBoundary, CompatibleRestartRebindsSameGenerationAfterPrepare) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto pcm = block();
    for (int restart = 0; restart < 3; ++restart) {
        engine->stopTransport();
        EXPECT_EQ(engine->m5PreparationStatus().state, State::Ready);
        ASSERT_TRUE(startAt());
        ASSERT_TRUE(engine->m5PreparationStatus().active);
        EXPECT_EQ(engine->m5PreparationStatus().active->generation, captures.back().generation);
        EXPECT_EQ(block(), pcm);
    }
}

TEST_F(AudioEngineM5StoppedBoundary, MissingStreamKeepsCompleteM4) {
    ASSERT_TRUE(startAt());
    const auto expected = block();
    engine->stopTransport();
    auto config = configuration(true);
    config.keysTailEnabled = true;
    ASSERT_TRUE(engine->setM5Configuration(config, version));
    ASSERT_TRUE(prepare());
    ASSERT_TRUE(startAt());
    EXPECT_EQ(block(), expected);
    EXPECT_EQ(engine->m5PreparationStatus().selection, PathStatus::Missing);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
}

TEST_F(AudioEngineM5StoppedBoundary, CompleteTypedStreamsBindToOneGeneration) {
    using namespace dsp::m5;
    engine->setTrackRole(2, dsp::TrackRole::Keys);
    engine->setTrackReverbSend(2, 0.5F);
    ASSERT_TRUE(engine->addPreparedClip(2, 3, source.lock(), firstSample, 0, 64));
    auto config = configuration();
    config.requireModulation = config.requireHarmonic = config.keysTailEnabled = true;
    ASSERT_TRUE(engine->setM5Configuration(config, version));
    constexpr auto streams = M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;
    ASSERT_TRUE(prepare(streams));
    ASSERT_TRUE(startAt());
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.active);
    EXPECT_EQ(status.active->generation, captures.back().generation);
    EXPECT_EQ(status.active->requiredStreams, streams);
    EXPECT_EQ(status.active->completedStreams, 4U);
    EXPECT_NE(block(), Block{});
    EXPECT_EQ(engine->m5PreparationStatus().blockResult, PathStatus::Ready);
}

class AudioEngineM5ProductionParity : public AudioEngineM5StoppedBoundary {
  protected:
    using Engine = daw::AudioEngine;
    using ConfigurationResult = Engine::M5ConfigurationResult;
    static constexpr std::int64_t frames = 16384;
    static constexpr std::int64_t sendEnd = 8192;
    static constexpr std::int64_t end = firstSample + frames;
    static constexpr auto streams = dsp::m5::M5PcmStream | dsp::m5::M5ModulationStream |
                                    dsp::m5::M5HarmonicStream | dsp::m5::M5KeysWetStream;
    using Snapshot = dsp::M5ExportSnapshot;

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(AudioEngineM5StoppedBoundary::SetUp());
        ASSERT_TRUE(engine->removeTrackClip(0, 1));
        ASSERT_TRUE(engine->removeTrackClip(1, 2));
        constexpr std::array roles{dsp::TrackRole::Bass, dsp::TrackRole::Vocal,
                                   dsp::TrackRole::Keys, dsp::TrackRole::Guitar};
        constexpr std::array periods{432, 216, 109, 131};
        for (std::size_t track = 0; track < tracks.size(); ++track) {
            auto &spec = tracks[track];
            spec.trackIndex = track;
            spec.role = roles[track];
            spec.startFrame = firstSample;
            spec.params.gain = 0.75F;
            spec.params.pan = track % 2 == 0 ? -0.25F : 0.25F;
            spec.reverbSend = track == 2 ? 0.65F : 0.0F;
            engine->setTrackRole(track, spec.role);
            engine->setTrackMixParams(track, spec.params.gain, spec.params.pan, false, false);
            engine->setTrackReverbSend(track, spec.reverbSend);
            spec.wavPath = (directory.path() / (std::to_string(track) + ".wav")).string();
            ASSERT_NO_FATAL_FAILURE(loadTone(track, periods[track], sendEnd));
        }
        engine->setMasterLimiterParams(limiter);
    }

    void loadTone(std::size_t track, int period, std::int64_t toneEnd,
                  std::int64_t totalFrames = frames) {
        std::vector<float> pcm(2 * totalFrames);
        for (std::int64_t frame = 0; frame < toneEnd; ++frame) {
            const auto phase = 6.283185307179586 * (frame % period) / period;
            pcm[2 * frame] = static_cast<float>(0.32 * std::sin(phase));
            pcm[2 * frame + 1] = static_cast<float>(0.29 * std::sin(phase + 0.17));
        }
        dsp::WavWriter writer;
        ASSERT_TRUE(writer.open(tracks[track].wavPath, 48000, 2, dsp::WavFormat::Float32));
        ASSERT_TRUE(writer.writeFrames(pcm.data(), totalFrames));
        ASSERT_TRUE(writer.close());
        auto payload = std::make_shared<const Payload>(std::move(pcm), 48000, 2, totalFrames);
        ASSERT_TRUE(
            engine->addPreparedClip(track, track + 11, payload, firstSample, 0, totalFrames));
    }

    void loadPitchStep(std::size_t track, int firstPeriod, int secondPeriod, std::int64_t stepFrame,
                       std::int64_t totalFrames = frames) {
        std::vector<float> pcm(2 * totalFrames);
        for (std::int64_t frame = 0; frame < totalFrames; ++frame) {
            const auto period = frame < stepFrame ? firstPeriod : secondPeriod;
            const auto phase = 6.283185307179586 * (frame % period) / period;
            pcm[2 * frame] = static_cast<float>(0.32 * std::sin(phase));
            pcm[2 * frame + 1] = static_cast<float>(0.29 * std::sin(phase + 0.17));
        }
        dsp::WavWriter writer;
        ASSERT_TRUE(writer.open(tracks[track].wavPath, 48000, 2, dsp::WavFormat::Float32));
        ASSERT_TRUE(writer.writeFrames(pcm.data(), totalFrames));
        ASSERT_TRUE(writer.close());
        auto payload = std::make_shared<const Payload>(std::move(pcm), 48000, 2, totalFrames);
        ASSERT_TRUE(
            engine->addPreparedClip(track, track + 11, payload, firstSample, 0, totalFrames));
    }

    void loadGappedVocal(std::int64_t clipFrames, std::int64_t resumeSample,
                         std::vector<dsp::MixdownTrackSpec> &clips) {
        constexpr std::size_t vocal = 1;
        ASSERT_NO_FATAL_FAILURE(loadTone(vocal, 216, clipFrames, clipFrames));
        auto resumed = tracks[vocal];
        resumed.startFrame = resumeSample;
        dsp::WavReader reader;
        ASSERT_TRUE(reader.open(resumed.wavPath));
        std::vector<float> resumedPcm(2 * clipFrames);
        ASSERT_EQ(reader.readFrames(resumedPcm.data(), clipFrames), clipFrames);
        const auto payload =
            std::make_shared<const Payload>(std::move(resumedPcm), 48000, 2, clipFrames);
        ASSERT_TRUE(engine->addPreparedClip(vocal, 42, payload, resumeSample, 0, clipFrames));
        clips.assign(tracks.begin(), tracks.end());
        clips.push_back(resumed);
    }

    void prepareFull(bool enabled = true, bool harmonicReturns = true, bool ghost = true) {
        auto config = configuration(true);
        config.enabled = enabled;
        config.keysTailEnabled = config.requireModulation = config.requireHarmonic = true;
        config.breath.enabled = config.tremolo.enabled = config.microDetune.enabled = true;
        config.resonator.enabled = harmonicReturns;
        config.ghost.enabled = harmonicReturns && ghost;
        ASSERT_TRUE(engine->setM5Configuration(config, version));
        auto id = snapshotIdentity(*engine);
        id.request += captures.size();
        id.startSample = firstSample;
        id.endSample = end;
        id.modulation = 11;
        id.harmonic = 12;
        ASSERT_EQ(submitWithIdentity(id, engine->m5ProjectContext().value(), {}, {}, streams),
                  Result::Accepted);
        before.entered.acquire();
        before.resume.release();
        ASSERT_TRUE(stopped(captures.back()));
        ASSERT_EQ(engine->advanceM5Preparation().state, State::Ready);
    }

    static Engine::M5ConfigurationRequest authoredRequest(const Engine::M5ProjectContext &context,
                                                          float mix) {
        return {.projectId = context.projectId,
                .sessionGeneration = context.sessionGeneration,
                .engineEpoch = context.engineEpoch,
                .sourceRevision = context.sourceRevision,
                .expectedSettingsRevision = context.settingsRevision,
                .wireVersion = Engine::kM5ConfigurationWireVersion,
                .algorithmVersion = Engine::kM5PreparationAlgorithmVersion,
                .cacheVersion = dsp::m5::M5PcmStore::kFormatVersion,
                .enabled = true,
                .keysTailEnabled = true,
                .glue = {.enabled = true, .driveDb = 9, .bias = 0.12, .mix = mix}};
    }

    // The request borrows the context's project ID.
    static Engine::M5ConfigurationRequest authoredRequest(const Engine::M5ProjectContext &&,
                                                          float) = delete;

    void prepareAuthored(const Engine::M5ProjectContext &context,
                         const std::filesystem::path &cache) {
        const auto result = engine->submitCurrentM5Preparation(
            context.projectId, context.sessionGeneration, streams, std::nullopt, cache, &context);
        ASSERT_TRUE(result == Result::Accepted || result == Result::Coalesced);
        if (result == Result::Accepted) {
            before.entered.acquire();
            before.resume.release();
            ASSERT_TRUE(stopped(captures.back()));
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto status = engine->advanceM5Preparation();
            if (status.state != State::Ready || !status.ready || !status.requestedIdentity ||
                *status.requestedIdentity != status.ready->identity ||
                status.ready->identity.project != context.projectKey ||
                status.ready->identity.sourceRevision != context.sourceRevision ||
                status.preparationGeneration != status.ready->generation)
                continue;
            const auto snapshot = engine->captureM5ExportSnapshot();
            if (snapshot && snapshot->identity == status.ready->identity &&
                snapshot->generation == status.ready->generation &&
                snapshot->configurationIdentity == context.settingsRevision &&
                snapshot->configurationIdentity == status.settingsRevision)
                return;
            std::this_thread::yield();
        }
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.ready) << "authored preparation did not publish Ready";
        ASSERT_TRUE(status.requestedIdentity);
        ASSERT_EQ(*status.requestedIdentity, status.ready->identity);
        ASSERT_EQ(status.ready->identity.project, context.projectKey);
        ASSERT_EQ(status.ready->identity.sourceRevision, context.sourceRevision);
        ASSERT_NE(status.ready->identity.settingsRevision, 0u);
        ASSERT_EQ(status.preparationGeneration, status.ready->generation);
        const auto snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->identity, status.ready->identity);
        EXPECT_EQ(snapshot->generation, status.ready->generation);
        EXPECT_EQ(snapshot->configurationIdentity, context.settingsRevision);
        EXPECT_EQ(snapshot->configurationIdentity, status.settingsRevision);
    }

    void renderAuthored(const Engine::M5ConfigurationRequest &request, const std::string &label,
                        std::optional<Snapshot> &snapshot, std::vector<float> &live,
                        std::vector<float> &offline, std::size_t renderFrames = frames,
                        std::int64_t renderEnd = end,
                        std::span<const dsp::MixdownTrackSpec> exportClips = {}) {
        const auto ack = engine->updateM5Configuration(request);
        ASSERT_EQ(ack.result, ConfigurationResult::Accepted) << label;
        const auto committed = engine->m5ProjectContext().value();
        ASSERT_NO_FATAL_FAILURE(prepareAuthored(committed, directory.path() / "m5"));
        snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->configurationIdentity, ack.configurationIdentity);
        if (request.glue.enabled) {
            EXPECT_EQ(snapshot->config.glue, request.glue);
        }
        if (request.breath.enabled) {
            EXPECT_EQ(snapshot->config.breath, request.breath);
        }
        if (request.ghost.enabled) {
            EXPECT_EQ(snapshot->config.ghost, request.ghost);
            EXPECT_EQ(snapshot->config.ghostSelector, request.ghostSelector);
        }
        if (request.mirror.enabled) {
            EXPECT_EQ(snapshot->config.mirror.enabled, request.mirror.enabled);
            EXPECT_EQ(snapshot->config.mirror.deepLowMaxDb, request.mirror.deepLowMaxDb);
            EXPECT_EQ(snapshot->config.mirror.airMaxDb, request.mirror.airMaxDb);
            EXPECT_EQ(snapshot->config.mirror.lowerMidMaxCutDb, request.mirror.lowerMidMaxCutDb);
            EXPECT_EQ(snapshot->config.mirror.articulationMaxDb, request.mirror.articulationMaxDb);
            EXPECT_EQ(snapshot->config.mirror.smoothingMs, request.mirror.smoothingMs);
        }
        if (request.resonator.enabled) {
            EXPECT_EQ(snapshot->config.resonator.enabled, request.resonator.enabled);
            EXPECT_EQ(snapshot->config.resonator.maxVoices, request.resonator.maxVoices);
            EXPECT_EQ(snapshot->config.resonator.q, request.resonator.q);
            EXPECT_EQ(snapshot->config.resonator.wetGainDb, request.resonator.wetGainDb);
        }
        ASSERT_TRUE(startAt());
        live = liveAudio(renderFrames, 128, PathStatus::Ready);
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.effective);
        ASSERT_NO_FATAL_FAILURE(
            exportAudio(firstSample, 257, &*snapshot, offline, renderEnd, exportClips));
        ASSERT_GE(offline.size(), live.size());
        offline.resize(live.size());
        compare(label, live, offline, firstSample, 128, 257, status.effectiveLatencySamples, false);
        engine->stopTransport();
    }

    void expectAuthoredPair(
        const std::string &label,
        const std::function<void(Engine::M5ConfigurationRequest &)> &configureBase,
        const std::function<void(Engine::M5ConfigurationRequest &)> &configureVariant,
        std::size_t renderFrames = frames, std::int64_t renderEnd = end,
        std::span<const dsp::MixdownTrackSpec> exportClips = {}) {
        auto context = engine->m5ProjectContext().value();
        auto base = authoredRequest(context, 0);
        configureBase(base);
        std::optional<Snapshot> baseSnapshot;
        std::vector<float> baseLive, baseExport;
        ASSERT_NO_FATAL_FAILURE(renderAuthored(base, label + "_base", baseSnapshot, baseLive,
                                               baseExport, renderFrames, renderEnd, exportClips));

        context = engine->m5ProjectContext().value();
        auto variant = authoredRequest(context, 0);
        configureBase(variant);
        configureVariant(variant);
        std::optional<Snapshot> variantSnapshot;
        std::vector<float> variantLive, variantExport;
        ASSERT_NO_FATAL_FAILURE(renderAuthored(variant, label + "_variant", variantSnapshot,
                                               variantLive, variantExport, renderFrames, renderEnd,
                                               exportClips));
        ASSERT_TRUE(baseSnapshot && variantSnapshot);
        EXPECT_NE(baseSnapshot->configurationIdentity, variantSnapshot->configurationIdentity);
        ASSERT_EQ(baseLive.size(), variantLive.size());
        ASSERT_EQ(baseExport.size(), variantExport.size());
        float liveDelta = 0.0F, exportDelta = 0.0F;
        for (std::size_t i = 0; i < baseLive.size(); ++i) {
            liveDelta = std::max(liveDelta, std::abs(baseLive[i] - variantLive[i]));
            exportDelta = std::max(exportDelta, std::abs(baseExport[i] - variantExport[i]));
        }
        RecordProperty(label + "_live_ab_peak_delta", testing::PrintToString(liveDelta));
        RecordProperty(label + "_export_ab_peak_delta", testing::PrintToString(exportDelta));
        EXPECT_GT(liveDelta, 1e-6F) << label;
        EXPECT_GT(exportDelta, 1e-6F) << label;
    }

    void exportAudio(std::int64_t start, std::size_t partition, const Snapshot *snapshot,
                     std::vector<float> &pcm, std::int64_t endSample = end,
                     std::span<const dsp::MixdownTrackSpec> clips = {}) {
        const auto output = (directory.path() / "production-export.wav").string();
        const auto result = dsp::exportMixToWav(
            clips.empty() ? std::span<const dsp::MixdownTrackSpec>(tracks) : clips, output,
            dsp::WavFormat::Float32, 1.0F, partition, limiter, reverb, {false, start, endSample},
            {}, 1.0F, false, 48000, snapshot);
        ASSERT_TRUE(result.ok) << result.error;
        EXPECT_EQ(result.effective,
                  snapshot ? dsp::ExportProcessing::M5 : dsp::ExportProcessing::M4);
        if (snapshot) {
            EXPECT_EQ(result.bundleIdentity, snapshot->identity);
            EXPECT_EQ(result.bundleGeneration, snapshot->generation);
            EXPECT_EQ(result.effectiveConfigurationIdentity, snapshot->configurationIdentity);
        }
        pcm.resize(2 * result.framesWritten);
        dsp::WavReader reader;
        ASSERT_TRUE(reader.open(output));
        EXPECT_EQ(reader.totalFrames(), result.framesWritten);
        ASSERT_EQ(reader.readFrames(pcm.data(), result.framesWritten), result.framesWritten);
    }

    std::vector<float> liveAudio(std::size_t count, std::size_t partition,
                                 std::optional<PathStatus> expected) {
        std::vector<float> pcm(2 * count);
        for (std::size_t offset = 0; offset < count; offset += partition) {
            Streams::output->process(pcm.data() + 2 * offset, std::min(partition, count - offset));
            EXPECT_EQ(engine->m5PreparationStatus().blockResult, expected) << offset;
        }
        return pcm;
    }

    void compare(const std::string &label, std::span<const float> live,
                 std::span<const float> offline, std::int64_t start, std::size_t livePartition,
                 std::size_t exportPartition, std::int64_t latency, bool identicalOrder,
                 bool projectAligned = true) {
        ASSERT_EQ(live.size(), offline.size());
        const auto skip = projectAligned ? static_cast<std::size_t>(2 * latency) : 0;
        ASSERT_GT(live.size(), skip);
        // Live presents raw output latency; Export writes project-aligned PCM.
        // The range-end flush itself has an independent impulse oracle.
        live = live.subspan(skip);
        offline = offline.first(live.size());
        double maxAbs = 0, sumSquares = 0, peak = 0;
        std::size_t nonFinite = 0, bitDifferences = 0;
        for (std::size_t i = 0; i < live.size(); ++i) {
            if (!std::isfinite(live[i]) || !std::isfinite(offline[i])) {
                ++nonFinite;
                continue;
            }
            const auto error = static_cast<double>(live[i]) - offline[i];
            maxAbs = std::max(maxAbs, std::abs(error));
            sumSquares += error * error;
            peak = std::max(peak, std::abs(static_cast<double>(offline[i])));
            bitDifferences +=
                std::bit_cast<std::uint32_t>(live[i]) != std::bit_cast<std::uint32_t>(offline[i]);
        }
        const double threshold = identicalOrder ? 0.0 : 2e-6;
        const auto fixture = label.starts_with("resonator_") ? "keys-a4-vocal-e5-16384-v1"
                             : label.starts_with("ghost_")   ? "bass-a2-vocal-a3-24576-v1"
                                                             : "four-tone-stereo-16384-v1";
        RecordProperty(label + "_fixture", fixture);
        RecordProperty(label + "_sample_rate_hz", 48000);
        RecordProperty(label + "_start_frame", std::to_string(start));
        RecordProperty(label + "_live_partition_frames", std::to_string(livePartition));
        RecordProperty(label + "_export_partition_frames", std::to_string(exportPartition));
        RecordProperty(label + "_latency_frames", std::to_string(latency));
        RecordProperty(label + "_compared_samples", std::to_string(live.size()));
        RecordProperty(label + "_max_abs_error", testing::PrintToString(maxAbs));
        RecordProperty(label + "_rms_error",
                       testing::PrintToString(std::sqrt(sumSquares / live.size())));
        RecordProperty(label + "_peak", testing::PrintToString(peak));
        RecordProperty(label + "_non_finite", std::to_string(nonFinite));
        RecordProperty(label + "_bit_differences", std::to_string(bitDifferences));
        RecordProperty(label + "_threshold", testing::PrintToString(threshold));
        EXPECT_EQ(nonFinite, 0u) << label;
        EXPECT_GT(peak, 1e-6) << label;
        EXPECT_LE(maxAbs, threshold) << label;
        if (identicalOrder) {
            EXPECT_EQ(bitDifferences, 0u) << label;
        }
    }

    std::vector<dsp::MixdownTrackSpec> tracks{4};
    const dsp::MasterLimiterParams limiter{.enabled = true, .ceilingDb = -6.0F};
    dsp::ReverbParams reverb{};
};

TEST_F(AudioEngineM5ProductionParity, AuthoredTunerFieldsHaveIndependentProductionAB) {
    constexpr std::int64_t tunerFrames = 24576;
    constexpr auto tunerEnd = firstSample + tunerFrames;
    ASSERT_TRUE(engine->removeTrackClip(0, 11));
    ASSERT_TRUE(engine->removeTrackClip(1, 12));
    ASSERT_NO_FATAL_FAILURE(loadTone(0, 432, tunerFrames, tunerFrames));
    ASSERT_NO_FATAL_FAILURE(loadPitchStep(1, 216, 192, tunerFrames / 2, tunerFrames));

    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.tuner.followAmount01 = .5F;
        request.tuner.fusionFrictionCents = 6;
        request.tuner.maxShiftCents = 30;
        request.tuner.slewCentsPerSec = 20;
        request.tuner.applyAuthoredCommand = true;
    };
    expectAuthoredPair(
        "tuner_fusion", configure, [](auto &request) { request.tuner.fusionFrictionCents = 10; },
        tunerFrames, tunerEnd);
    expectAuthoredPair(
        "tuner_max_shift", configure, [](auto &request) { request.tuner.maxShiftCents = 12; },
        tunerFrames, tunerEnd);
    expectAuthoredPair(
        "tuner_slew", configure, [](auto &request) { request.tuner.slewCentsPerSec = 400; },
        tunerFrames, tunerEnd);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredBreathFieldsHaveIndependentProductionAB) {
    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.breath = {.enabled = true, .maxDuckDb = 1.0, .bellowsPolarity = true};
        request.tremolo = {.enabled = true, .depth = .5, .division = 2, .stereoPhaseDeg = 90};
        request.microDetune = {.enabled = true, .amplitudeMs = .15, .stereoPhaseDeg = 90};
    };
    expectAuthoredPair("breath_max_duck", configure,
                       [](auto &request) { request.breath.maxDuckDb = 2.0; });
    expectAuthoredPair("breath_polarity", configure,
                       [](auto &request) { request.breath.bellowsPolarity = false; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredTremoloFieldsHaveIndependentProductionAB) {
    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.breath = {.enabled = true, .maxDuckDb = 1.0, .bellowsPolarity = true};
        request.tremolo = {
            .enabled = true, .depth = .25, .rateHz = 0.0, .division = 2, .stereoPhaseDeg = 90};
        request.microDetune = {.enabled = true, .amplitudeMs = .15, .stereoPhaseDeg = 90};
    };
    expectAuthoredPair("tremolo_depth", configure,
                       [](auto &request) { request.tremolo.depth = .75; });
    expectAuthoredPair("tremolo_division", configure,
                       [](auto &request) { request.tremolo.division = 4; });
    expectAuthoredPair("tremolo_phase", configure,
                       [](auto &request) { request.tremolo.stereoPhaseDeg = 180; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredDetuneFieldsHaveIndependentProductionAB) {
    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.breath = {.enabled = true, .maxDuckDb = 1.0, .bellowsPolarity = true};
        request.tremolo = {.enabled = true, .depth = .5, .division = 2, .stereoPhaseDeg = 90};
        request.microDetune = {
            .enabled = true, .amplitudeMs = .08, .rateHz = 1.0, .stereoPhaseDeg = 90};
    };
    expectAuthoredPair("detune_amplitude", configure,
                       [](auto &request) { request.microDetune.amplitudeMs = .18; });
    expectAuthoredPair("detune_rate", configure,
                       [](auto &request) { request.microDetune.rateHz = 4.0; });
    expectAuthoredPair("detune_phase", configure,
                       [](auto &request) { request.microDetune.stereoPhaseDeg = 180; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredGlueFieldsHaveIndependentProductionAB) {
    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.glue = {.enabled = true, .driveDb = 6, .bias = .08, .mix = .625};
    };
    expectAuthoredPair("glue_drive", configure, [](auto &request) { request.glue.driveDb = 11; });
    expectAuthoredPair("glue_bias", configure, [](auto &request) { request.glue.bias = .24; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredGhostFieldsHaveIndependentProductionAB) {
    constexpr std::int64_t ghostFrames = 24576;
    constexpr auto ghostEnd = firstSample + ghostFrames;
    ASSERT_TRUE(engine->removeTrackClip(0, 11));
    ASSERT_TRUE(engine->removeTrackClip(1, 12));
    ASSERT_NO_FATAL_FAILURE(loadTone(0, 432, ghostFrames, ghostFrames));
    ASSERT_NO_FATAL_FAILURE(loadTone(1, 216, ghostFrames, ghostFrames));

    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.ghost = {.levelDb = -27, .releaseMs = 600, .enabled = true, .lpfHz = 2500};
        request.ghostSelector = {.allowSixths = false,
                                 .justIntonation = true,
                                 .minSustainMs = 151,
                                 .intervalMask = 1 << 3};
    };
    expectAuthoredPair(
        "ghost_level", configure, [](auto &request) { request.ghost.levelDb = -24; }, ghostFrames,
        ghostEnd);
    expectAuthoredPair(
        "ghost_cutoff", configure, [](auto &request) { request.ghost.lpfHz = 3800; }, ghostFrames,
        ghostEnd);
    expectAuthoredPair(
        "ghost_ji", configure, [](auto &request) { request.ghostSelector.justIntonation = false; },
        ghostFrames, ghostEnd);
    const auto configureSixths = [&configure](Engine::M5ConfigurationRequest &request) {
        configure(request);
        request.ghostSelector.allowSixths = true;
        // Restrict the base to a sixth so the A/B actually exercises the
        // allowSixths branch. With the A3/A2 fixture, interval 3 otherwise
        // wins the selector score in both configurations.
        request.ghostSelector.intervalMask = 1 << 8;
    };
    expectAuthoredPair(
        "ghost_sixths", configureSixths,
        [](auto &request) { request.ghostSelector.allowSixths = false; }, ghostFrames, ghostEnd);
    expectAuthoredPair(
        "ghost_intervals", configure,
        [](auto &request) { request.ghostSelector.intervalMask = 1 << 4; }, ghostFrames, ghostEnd);
    constexpr std::int64_t ghostClipFrames = 16384;
    constexpr auto ghostResume = firstSample + 20000;
    std::vector<dsp::MixdownTrackSpec> ghostClips;
    ASSERT_TRUE(engine->removeTrackClip(0, 11));
    ASSERT_TRUE(engine->removeTrackClip(1, 12));
    ASSERT_NO_FATAL_FAILURE(loadTone(0, 432, ghostFrames, ghostFrames));
    ASSERT_NO_FATAL_FAILURE(loadGappedVocal(ghostClipFrames, ghostResume, ghostClips));
    expectAuthoredPair(
        "ghost_gate", configure, [](auto &request) { request.ghost.releaseMs = 400; }, ghostFrames,
        ghostEnd, ghostClips);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredMirrorAndResonatorFieldsHaveIndependentProductionAB) {
    {
        const auto context = engine->m5ProjectContext().value();
        auto invalid = authoredRequest(context, 0);
        invalid.mirror.deepLowMaxDb = std::numeric_limits<double>::quiet_NaN();
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        invalid = authoredRequest(context, 0);
        invalid.resonator.q = 300.1;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        invalid = authoredRequest(context, 0);
        invalid.resonator.maxVoices = 9;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
    }
    const auto configureMirror = [](Engine::M5ConfigurationRequest &request) {
        request.mirror = {.enabled = true,
                          .deepLowMaxDb = 3,
                          .airMaxDb = 2.5,
                          .lowerMidMaxCutDb = 3.5,
                          .articulationMaxDb = 2,
                          .smoothingMs = 15};
    };
    expectAuthoredPair("mirror_enabled", configureMirror,
                       [](auto &request) { request.mirror.enabled = false; });
    expectAuthoredPair("mirror_deep_low", configureMirror,
                       [](auto &request) { request.mirror.deepLowMaxDb = 1; });
    expectAuthoredPair("mirror_air", configureMirror,
                       [](auto &request) { request.mirror.airMaxDb = 1; });
    expectAuthoredPair("mirror_lower_mid", configureMirror,
                       [](auto &request) { request.mirror.lowerMidMaxCutDb = 1; });
    expectAuthoredPair("mirror_articulation", configureMirror,
                       [](auto &request) { request.mirror.articulationMaxDb = 1; });
    expectAuthoredPair("mirror_smoothing", configureMirror,
                       [](auto &request) { request.mirror.smoothingMs = 30; });

    ASSERT_TRUE(engine->removeTrackClip(1, 12));
    ASSERT_TRUE(engine->removeTrackClip(2, 13));
    ASSERT_TRUE(engine->removeTrackClip(3, 14));
    tracks[3].role = dsp::TrackRole::Keys;
    tracks[3].m5KeysRole = dsp::M5KeysRole::Riff;
    engine->setTrackRole(3, tracks[3].role);
    ASSERT_NO_FATAL_FAILURE(loadTone(1, 216, frames, frames));
    ASSERT_NO_FATAL_FAILURE(loadTone(2, 109, frames, frames));
    ASSERT_NO_FATAL_FAILURE(loadTone(3, 131, frames, frames));
    const auto configureResonator = [](Engine::M5ConfigurationRequest &request) {
        request.resonator = {.maxVoices = 8, .q = 160, .wetGainDb = -18, .enabled = true};
    };
    expectAuthoredPair("resonator_enabled", configureResonator,
                       [](auto &request) { request.resonator.enabled = false; });
    expectAuthoredPair("resonator_voices", configureResonator,
                       [](auto &request) { request.resonator.maxVoices = 4; });
    expectAuthoredPair("resonator_q", configureResonator,
                       [](auto &request) { request.resonator.q = 280; });
    expectAuthoredPair("resonator_wet_gain", configureResonator,
                       [](auto &request) { request.resonator.wetGainDb = -13; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredKeysRoleFieldsHaveIndependentProductionAB) {
    using namespace dsp;
    engine->setTrackRole(2, TrackRole::Keys);
    engine->setTrackM5KeysRole(2, M5KeysRole::Bass);
    engine->setTrackRole(3, TrackRole::Keys);
    engine->setTrackM5KeysRole(3, M5KeysRole::Riff);
    tracks[2].role = tracks[3].role = TrackRole::Keys;
    tracks[2].m5KeysRole = M5KeysRole::Bass;
    tracks[3].m5KeysRole = M5KeysRole::Riff;
    constexpr std::array<float, 8> unmaskBand{432, 2, -60, 4, 5, 50, -12, 1};
    constexpr std::array<float, 11> noReverb{500, 6000, 25, -20, 3, 5, 150, 1.8F, .3F, -12, 0};
    const auto style = Engine::M4StyleRequest{{}, unmaskBand, noReverb, false, true, 2, false};
    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.keysRolesEnabled = true;
        request.bassProtection01 = .5F;
        request.riffMaxCutDb = 1;
        request.riffDuckDb = 2;
    };
    const auto configureWithStyle = [&configure, &style](Engine::M5ConfigurationRequest &request) {
        configure(request);
        request.style = style;
    };
    expectAuthoredPair("keys_bass_protection", configureWithStyle,
                       [](auto &request) { request.bassProtection01 = 0.0F; });
    expectAuthoredPair("keys_riff_cut", configureWithStyle,
                       [](auto &request) { request.riffMaxCutDb = 12; });
    expectAuthoredPair("keys_riff_duck", configureWithStyle,
                       [](auto &request) { request.riffDuckDb = 6; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredKeysTailFieldsHaveIndependentProductionAB) {
    reverb.enabled = true;
    engine->setMasterReverbParams(reverb);
    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.keysTail = {.followAmount01 = .4F,
                            .maxShiftCents = 30,
                            .returnLevelDb = -6,
                            .tailHpfHz = 400,
                            .tailLpfHz = 5000,
                            .holdMs = 800,
                            .releaseMs = 200};
    };
    expectAuthoredPair("keys_tail_follow", configure,
                       [](auto &request) { request.keysTail.followAmount01 = .6F; });
    const auto configureCap = [&configure](Engine::M5ConfigurationRequest &request) {
        configure(request);
        request.keysTail.maxShiftCents = 5;
    };
    expectAuthoredPair("keys_tail_cap", configureCap,
                       [](auto &request) { request.keysTail.maxShiftCents = 30; });
    const auto configureHpf = [&configure](Engine::M5ConfigurationRequest &request) {
        configure(request);
        request.keysTail.maxShiftCents = 29;
    };
    expectAuthoredPair("keys_tail_hpf", configureHpf,
                       [](auto &request) { request.keysTail.tailHpfHz = 480; });
    expectAuthoredPair("keys_tail_lpf", configure,
                       [](auto &request) { request.keysTail.tailLpfHz = 3500; });
}

TEST_F(AudioEngineM5ProductionParity, AuthoredKeysTailHoldAndReleaseHaveIndependentProductionAB) {
    constexpr std::int64_t clipFrames = 3072;
    constexpr auto gapStart = firstSample + clipFrames;
    constexpr auto resumeSample = gapStart + 15360;
    constexpr std::size_t renderFrames = 24576;
    constexpr auto renderEnd = firstSample + renderFrames;
    std::vector<dsp::MixdownTrackSpec> clips;
    reverb = {.enabled = true, .roomSize = 0.65F};
    engine->setMasterReverbParams(reverb);
    ASSERT_TRUE(engine->removeTrackClip(2, 13));
    ASSERT_NO_FATAL_FAILURE(loadTone(2, 109, renderFrames, renderFrames));
    ASSERT_NO_FATAL_FAILURE(loadGappedVocal(clipFrames, resumeSample, clips));

    const auto configure = [](Engine::M5ConfigurationRequest &request) {
        request.keysTail = {.followAmount01 = .4F,
                            .maxShiftCents = 20,
                            .returnLevelDb = -6,
                            .tailHpfHz = 400,
                            .tailLpfHz = 5000,
                            .holdMs = 100,
                            .releaseMs = 60};
    };
    expectAuthoredPair(
        "keys_tail_hold", configure, [](auto &request) { request.keysTail.holdMs = 1500; },
        renderFrames, renderEnd, clips);
    expectAuthoredPair(
        "keys_tail_release", configure, [](auto &request) { request.keysTail.releaseMs = 400; },
        renderFrames, renderEnd, clips);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredGlueMixChangesLiveAndExport) {
    std::vector<float> zeroMix, zeroMixExport;
    std::optional<Snapshot> zeroPin;
    for (const float mix : {0.0F, 0.625F}) {
        const auto context = engine->m5ProjectContext().value();
        auto request = authoredRequest(context, mix);
        const auto ack = engine->updateM5Configuration(request);
        ASSERT_EQ(ack.result, ConfigurationResult::Accepted);
        EXPECT_EQ(ack.sourceRevision, context.sourceRevision);
        EXPECT_EQ(ack.acceptedSettingsRevision, context.settingsRevision + 1);
        const auto committed = engine->m5ProjectContext().value();
        if (!zeroPin) {
            ASSERT_NO_FATAL_FAILURE(prepareAuthored(committed, directory.path() / "m5"));
        } else {
            ASSERT_EQ(engine->submitCurrentM5Preparation(
                          committed.projectId, committed.sessionGeneration, streams, std::nullopt,
                          directory.path() / "m5", &committed),
                      Result::Coalesced);
            EXPECT_EQ(captures.size(), 1u);
        }
        const auto snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->configurationIdentity, ack.configurationIdentity);
        EXPECT_EQ(snapshot->identity.leadVocal, 2u);
        EXPECT_EQ(snapshot->config.glue.mix, mix);
        ASSERT_TRUE(startAt());
        const auto live = liveAudio(frames, 128, PathStatus::Ready);
        const auto effective = engine->m5PreparationStatus();
        ASSERT_TRUE(effective.active && effective.effective);
        EXPECT_EQ(effective.active->identity, snapshot->identity);
        EXPECT_EQ(effective.effectiveConfigurationIdentity, ack.configurationIdentity);
        EXPECT_EQ(effective.effective->glue.mix, mix);
        ASSERT_GT(effective.effectiveLatencySamples, 0);
        std::vector<float> offline;
        ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*snapshot, offline));
        compare(mix == 0 ? "glue_zero_mix" : "glue_nonzero_mix", live, offline, firstSample, 128,
                257, effective.effectiveLatencySamples, false);
        engine->stopTransport();
        if (mix == 0) {
            zeroPin = snapshot;
            zeroMix = live;
            zeroMixExport = offline;
        } else {
            EXPECT_EQ(snapshot->identity, zeroPin->identity);
            EXPECT_EQ(snapshot->generation, zeroPin->generation);
            EXPECT_EQ(snapshot->bass, zeroPin->bass);
            EXPECT_NE(snapshot->configurationIdentity, zeroPin->configurationIdentity);
            EXPECT_EQ(zeroPin->config.glue.mix, 0);
            std::vector<float> pinnedAgain;
            ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*zeroPin, pinnedAgain));
            EXPECT_EQ(pinnedAgain, zeroMixExport);
            RecordProperty("glue_pcm_reused_generation", std::to_string(snapshot->generation));
            ASSERT_EQ(zeroMix.size(), live.size());
            ASSERT_EQ(zeroMixExport.size(), offline.size());
            double peakDelta = 0;
            double exportPeakDelta = 0;
            double sumSquares = 0;
            for (std::size_t i = 0; i < live.size(); ++i) {
                const double delta = static_cast<double>(live[i]) - zeroMix[i];
                peakDelta = std::max(peakDelta, std::abs(delta));
                exportPeakDelta = std::max(
                    exportPeakDelta, std::abs(static_cast<double>(offline[i]) - zeroMixExport[i]));
                sumSquares += delta * delta;
            }
            RecordProperty("glue_live_ab_peak_delta", testing::PrintToString(peakDelta));
            RecordProperty("glue_export_ab_peak_delta", testing::PrintToString(exportPeakDelta));
            RecordProperty("glue_live_ab_rms_delta",
                           testing::PrintToString(std::sqrt(sumSquares / live.size())));
            EXPECT_GT(peakDelta, 1e-4);
            EXPECT_GT(exportPeakDelta, 1e-4);
        }
    }
}

TEST_F(AudioEngineM5ProductionParity, RepeatedAuthoredPreparationWaitsForCoalescedReady) {
    const auto context = engine->m5ProjectContext().value();
    const auto request = authoredRequest(context, 0.0F);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto committed = engine->m5ProjectContext().value();

    heldStream = dsp::m5::M5RenderStream::Pcm;
    holdCompletion.store(true);
    ASSERT_EQ(engine->submitCurrentM5Preparation(committed.projectId, committed.sessionGeneration,
                                                 streams, std::nullopt, directory.path() / "m5",
                                                 &committed),
              Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    delivery.entered.acquire();

    ASSERT_EQ(engine->submitCurrentM5Preparation(committed.projectId, committed.sessionGeneration,
                                                 streams, std::nullopt, directory.path() / "m5",
                                                 &committed),
              Result::Coalesced);
    delivery.resume.release();

    ASSERT_NO_FATAL_FAILURE(prepareAuthored(committed, directory.path() / "m5"));
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.ready);
    EXPECT_EQ(status.ready->identity.sourceRevision, committed.sourceRevision);
    EXPECT_EQ(status.ready->identity.settingsRevision, committed.settingsRevision);
    EXPECT_EQ(status.preparationGeneration, status.ready->generation);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredBreathChangesLiveAndExportWithoutReprepare) {
    std::optional<Snapshot> bypassedPin;
    std::vector<float> bypassedExport;
    for (const double maxDuck : {0.0, 2.0}) {
        const auto context = engine->m5ProjectContext().value();
        auto request = authoredRequest(context, 0);
        request.breath = {.enabled = maxDuck != 0.0, .maxDuckDb = maxDuck, .bellowsPolarity = true};
        request.tremolo = {
            .enabled = maxDuck != 0.0, .depth = .5, .division = 2, .stereoPhaseDeg = 90};
        request.microDetune = {.enabled = maxDuck != 0.0, .amplitudeMs = .15, .stereoPhaseDeg = 90};
        auto invalid = request;
        invalid.breath.maxDuckDb = 2.5001;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        const auto ack = engine->updateM5Configuration(request);
        ASSERT_EQ(ack.result, ConfigurationResult::Accepted);
        const auto committed = engine->m5ProjectContext().value();
        if (!bypassedPin) {
            ASSERT_NO_FATAL_FAILURE(prepareAuthored(committed, directory.path() / "m5"));
        } else {
            ASSERT_EQ(engine->submitCurrentM5Preparation(
                          committed.projectId, committed.sessionGeneration, streams, std::nullopt,
                          directory.path() / "m5", &committed),
                      Result::Coalesced);
            EXPECT_EQ(captures.size(), 1u);
        }
        const auto snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->config.breath.enabled, maxDuck != 0.0);
        EXPECT_EQ(snapshot->config.breath.maxDuckDb, maxDuck == 0 ? 2.5 : maxDuck);
        ASSERT_TRUE(startAt());
        const auto live = liveAudio(frames, 128, PathStatus::Ready);
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.effective);
        EXPECT_EQ(status.effective->breath.maxDuckDb, maxDuck == 0 ? 2.5 : maxDuck);
        std::vector<float> offline;
        ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*snapshot, offline));
        compare(maxDuck == 0 ? "breath_off" : "breath_authored", live, offline, firstSample, 128,
                257, status.effectiveLatencySamples, false);
        engine->stopTransport();

        if (maxDuck == 0) {
            bypassedPin = snapshot;
            bypassedExport = std::move(offline);
            continue;
        }
        EXPECT_EQ(snapshot->generation, bypassedPin->generation);
        EXPECT_EQ(snapshot->bass, bypassedPin->bass);
        EXPECT_EQ(snapshot->identity, bypassedPin->identity);
        EXPECT_NE(snapshot->configurationIdentity, bypassedPin->configurationIdentity);
        ASSERT_EQ(offline.size(), bypassedExport.size());
        double peakDelta = 0;
        for (std::size_t i = 0; i < offline.size(); ++i)
            peakDelta =
                std::max(peakDelta, std::abs(static_cast<double>(offline[i]) - bypassedExport[i]));
        EXPECT_GT(peakDelta, 1e-4);
        std::vector<float> pinnedAgain;
        ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*bypassedPin, pinnedAgain));
        EXPECT_EQ(pinnedAgain, bypassedExport);
    }
}

TEST_F(AudioEngineM5ProductionParity, AuthoredGhostChangesLiveAndPinnedExport) {
    // Give both analyzers enough valid material after their causal windows.
    constexpr std::int64_t ghostFrames = 24576;
    constexpr auto ghostEnd = firstSample + ghostFrames;
    ASSERT_TRUE(engine->removeTrackClip(0, 11));
    ASSERT_TRUE(engine->removeTrackClip(1, 12));
    ASSERT_NO_FATAL_FAILURE(loadTone(0, 432, ghostFrames, ghostFrames));
    ASSERT_NO_FATAL_FAILURE(loadTone(1, 216, ghostFrames, ghostFrames));

    std::optional<Snapshot> bypassedPin;
    std::vector<float> bypassedExport;
    for (const bool enabled : {false, true}) {
        const auto context = engine->m5ProjectContext().value();
        auto request = authoredRequest(context, 0);
        request.ghost = {.levelDb = -24, .enabled = enabled, .lpfHz = 2500};
        request.ghostSelector = {.allowSixths = false,
                                 .justIntonation = true,
                                 .minSustainMs = 151,
                                 .intervalMask = 1 << 3};
        auto invalid = request;
        invalid.ghostSelector.minSustainMs = 149;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        invalid = request;
        invalid.ghost.lpfHz = 4001;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        invalid = request;
        invalid.ghostSelector.intervalMask = 1 << 7;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        const auto ack = engine->updateM5Configuration(request);
        ASSERT_EQ(ack.result, ConfigurationResult::Accepted);
        EXPECT_EQ(ack.acceptedSettingsRevision, context.settingsRevision + 1);
        if (!bypassedPin) {
            ASSERT_NO_FATAL_FAILURE(
                prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
        }
        const auto snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->config.ghost.enabled, enabled);
        EXPECT_EQ(snapshot->configurationIdentity, ack.configurationIdentity);
        ASSERT_TRUE(startAt());
        const auto live = liveAudio(ghostFrames, 128, PathStatus::Ready);
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.effective);
        EXPECT_EQ(status.effective->ghost.enabled, enabled);
        std::vector<float> offline;
        ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*snapshot, offline, ghostEnd));
        compare(enabled ? "ghost_ji" : "ghost_off", live, offline, firstSample, 128, 257,
                status.effectiveLatencySamples, false);
        engine->stopTransport();

        if (!enabled) {
            bypassedPin = snapshot;
            bypassedExport = std::move(offline);
            continue;
        }
        EXPECT_EQ(snapshot->config.ghost, request.ghost);
        EXPECT_EQ(snapshot->config.ghostSelector, request.ghostSelector);
        EXPECT_EQ(snapshot->generation, bypassedPin->generation);
        EXPECT_EQ(snapshot->bass, bypassedPin->bass);
        ASSERT_EQ(offline.size(), bypassedExport.size());
        double peakDelta = 0;
        for (std::size_t i = 0; i < offline.size(); ++i) {
            peakDelta =
                std::max(peakDelta, std::abs(static_cast<double>(offline[i]) - bypassedExport[i]));
        }
        EXPECT_GT(peakDelta, 1e-4);
        std::vector<float> pinnedAgain;
        ASSERT_NO_FATAL_FAILURE(
            exportAudio(firstSample, 257, &*bypassedPin, pinnedAgain, ghostEnd));
        EXPECT_EQ(pinnedAgain, bypassedExport);
    }
}

TEST_F(AudioEngineM5ProductionParity, AuthoredTunerRepreparesBassForLiveAndPinnedExport) {
    constexpr std::int64_t frames = 24576;
    constexpr auto end = firstSample + frames;
    ASSERT_TRUE(engine->removeTrackClip(0, 11));
    ASSERT_TRUE(engine->removeTrackClip(1, 12));
    ASSERT_NO_FATAL_FAILURE(loadTone(0, 432, frames, frames));
    ASSERT_NO_FATAL_FAILURE(loadTone(1, 171, frames, frames)); // C# Lead, A Bass.

    std::optional<Snapshot> previousPin;
    std::vector<float> previousExport;
    for (const auto &[label, follow, ji] :
         {std::tuple{"tuner_dry", 0.0F, false}, std::tuple{"tuner_et", 0.5F, false},
          std::tuple{"tuner_ji", 0.5F, true}}) {
        const auto context = engine->m5ProjectContext().value();
        auto request = authoredRequest(context, 0);
        request.tuner = {.followAmount01 = follow,
                         .fusionFrictionCents = 6,
                         .maxShiftCents = 30,
                         .justIntonation = ji,
                         .applyAuthoredCommand = true};
        if (ji) {
            auto invalid = request;
            invalid.tuner.justIntonation = true;
            invalid.tuner.jiScope = dsp::m5::MicroTunerConfig::JiScope::NoteEvent;
            EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
            invalid = request;
            invalid.tuner.slewCentsPerSec = 0;
            EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
            EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, context.settingsRevision);
        }
        ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
        ASSERT_NO_FATAL_FAILURE(
            prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
        const auto snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot);
        ASSERT_TRUE(startAt());
        const auto live = liveAudio(frames, 128, PathStatus::Ready);
        std::vector<float> offline;
        ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*snapshot, offline, end));
        compare(label, live, offline, firstSample, 128, 257,
                engine->m5PreparationStatus().effectiveLatencySamples, false);
        engine->stopTransport();

        if (previousPin) {
            EXPECT_NE(snapshot->generation, previousPin->generation);
            EXPECT_NE(snapshot->bass, previousPin->bass);
            EXPECT_NE(snapshot->identity.microTuner, previousPin->identity.microTuner);
            EXPECT_EQ(snapshot->modulation, previousPin->modulation);
            EXPECT_EQ(snapshot->harmonic, previousPin->harmonic);
            EXPECT_EQ(snapshot->keysWet, previousPin->keysWet);
            ASSERT_EQ(offline.size(), previousExport.size());
            double peakDelta = 0;
            for (std::size_t i = 0; i < offline.size(); ++i)
                peakDelta = std::max(peakDelta,
                                     std::abs(static_cast<double>(offline[i]) - previousExport[i]));
            EXPECT_GT(peakDelta, 1e-4);
            std::vector<float> pinnedAgain;
            ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*previousPin, pinnedAgain, end));
            EXPECT_EQ(pinnedAgain, previousExport);
        }
        previousPin = snapshot;
        previousExport = std::move(offline);
    }
}

TEST_F(AudioEngineM5ProductionParity, AuthoredKeysTailRepreparesOnlyWetForLiveAndPinnedExport) {
    using namespace dsp::m5;
    reverb.enabled = true;
    engine->setMasterReverbParams(reverb);
    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0);
    request.keysTail = {.followAmount01 = 0.4F, .maxShiftCents = 17, .holdMs = 1500};
    const auto cache = directory.path() / "m5";
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto original = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(original && original->keysWet);
    std::vector<float> originalAudio;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*original, originalAudio));

    const auto prepared = engine->m5ProjectContext().value();
    request.expectedSettingsRevision = prepared.settingsRevision;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    auto invalid = request;
    invalid.keysTail.holdMs = 99;
    EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, prepared.settingsRevision);
    ASSERT_TRUE(startAt());
    const auto active = engine->m5PreparationStatus().active;
    ASSERT_TRUE(active);
    EXPECT_EQ(active->generation, original->generation);
    request.keysTail.returnLevelDb = -24;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Busy);
    engine->stopTransport();

    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto quieter = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(quieter && quieter->keysWet);
    EXPECT_NE(quieter->generation, original->generation);
    EXPECT_NE(quieter->identity.tail, original->identity.tail);
    EXPECT_NE(quieter->keysWet, original->keysWet);
    EXPECT_EQ(quieter->bass, original->bass);
    EXPECT_EQ(quieter->modulation, original->modulation);
    EXPECT_EQ(quieter->harmonic, original->harmonic);

    std::vector<float> originalWet(2 * frames), quieterWet(2 * frames);
    ASSERT_EQ(original->keysWet->read(firstSample, originalWet, original->identity),
              M5CacheStatus::Ready);
    ASSERT_EQ(quieter->keysWet->read(firstSample, quieterWet, quieter->identity),
              M5CacheStatus::Ready);
    const auto gain = std::pow(10.0F, (-24.0F + 6.0F) / 20.0F);
    float peak = 0, peakError = 0;
    for (std::size_t i = 0; i < originalWet.size(); ++i) {
        peak = std::max(peak, std::abs(originalWet[i]));
        peakError = std::max(peakError, std::abs(quieterWet[i] - gain * originalWet[i]));
    }
    EXPECT_GT(peak, 1e-4F);
    EXPECT_LT(peakError, 1e-6F);

    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 128, PathStatus::Ready);
    std::vector<float> offline, pinnedAgain;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*quieter, offline));
    ASSERT_GE(offline.size(), live.size());
    compare("authored_keys_tail_level", live, std::span(offline).first(live.size()), firstSample,
            128, 257, engine->m5PreparationStatus().effectiveLatencySamples, false);
    EXPECT_NE(offline, originalAudio);
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*original, pinnedAgain));
    EXPECT_EQ(pinnedAgain, originalAudio);
}

TEST_F(AudioEngineM5ProductionParity, KeysBassAndRiffRolesMatchLiveAndExportRouting) {
    using namespace dsp;
    using namespace dsp::m5;
    engine->setTrackRole(2, TrackRole::Keys);
    engine->setTrackM5KeysRole(2, M5KeysRole::Bass);
    engine->setTrackRole(3, TrackRole::Keys);
    engine->setTrackM5KeysRole(3, M5KeysRole::Riff);
    tracks[2].role = TrackRole::Keys;
    tracks[2].m5KeysRole = M5KeysRole::Bass;
    tracks[3].role = TrackRole::Keys;
    tracks[3].m5KeysRole = M5KeysRole::Riff;
    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto committed = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(committed, directory.path() / "m5"));
    const auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot);
    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 128, PathStatus::Ready);
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*snapshot, offline));
    compare("keys_bass_riff_role_routing", live, offline, firstSample, 128, 257,
            engine->m5PreparationStatus().effectiveLatencySamples, false);
    EXPECT_NE(snapshot->identity.roles, 0U);
}

TEST_F(AudioEngineM5ProductionParity, KeysRoleEditRepreparesAndKeepsExportPin) {
    using namespace dsp;
    using namespace dsp::m5;
    engine->setTrackRole(2, TrackRole::Keys);
    engine->setTrackM5KeysRole(2, M5KeysRole::Bass);
    engine->setTrackRole(3, TrackRole::Keys);
    engine->setTrackM5KeysRole(3, M5KeysRole::Riff);
    tracks[2].role = TrackRole::Keys;
    tracks[2].m5KeysRole = M5KeysRole::Bass;
    tracks[3].role = TrackRole::Keys;
    tracks[3].m5KeysRole = M5KeysRole::Riff;
    const auto originalTracks = tracks;

    const auto initial = engine->m5ProjectContext().value();
    auto request = authoredRequest(initial, 0);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(
        prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
    const auto original = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(original);
    std::vector<float> originalAudio;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*original, originalAudio));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    engine->stopTransport();

    const auto before = engine->m5ProjectContext().value();
    engine->setTrackM5KeysRole(2, M5KeysRole::Riff);
    tracks[2].m5KeysRole = M5KeysRole::Riff;
    const auto edited = engine->m5ProjectContext().value();
    EXPECT_EQ(edited.sourceRevision, before.sourceRevision + 1);
    EXPECT_FALSE(engine->m5PreparationStatus().ready);

    ASSERT_NO_FATAL_FAILURE(prepareAuthored(edited, directory.path() / "m5"));
    const auto replacement = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(replacement);
    EXPECT_NE(replacement->generation, original->generation);
    EXPECT_NE(replacement->identity.roles, original->identity.roles);
    EXPECT_NE(replacement->identity.harmonic, original->identity.harmonic);
    EXPECT_NE(replacement->identity.sourcePcm, original->identity.sourcePcm);

    std::vector<float> replacementAudio;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*replacement, replacementAudio));
    EXPECT_NE(replacementAudio, originalAudio);
    std::vector<float> pinnedAgain;
    const auto editedTracks = tracks;
    tracks = originalTracks;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*original, pinnedAgain));
    tracks = editedTracks;
    EXPECT_EQ(pinnedAgain, originalAudio);

    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 128, PathStatus::Ready);
    compare("keys_role_edit_reprepare", live, replacementAudio, firstSample, 128, 257,
            engine->m5PreparationStatus().effectiveLatencySamples, false);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredReplacementAcknowledgesCommittedContext) {
    const auto original = engine->m5ProjectContext().value();
    auto open = [&](float mix, bool keysTail, const char *project) {
        const auto input = engine->m5ProjectContext().value();
        auto request = authoredRequest(input, mix);
        request.keysTailEnabled = keysTail;
        Engine::M5TimelineUpdate lanes{true, 1, {}, project, input.sessionGeneration + 1};
        const auto ack = engine->updateM5Configuration(request, false, &lanes);
        EXPECT_EQ(ack.result, ConfigurationResult::Accepted);
        const auto output = engine->m5ProjectContext().value();
        EXPECT_EQ(output.projectId, project);
        EXPECT_EQ(ack.projectKey, output.projectKey);
        EXPECT_EQ(ack.sessionGeneration, output.sessionGeneration);
        EXPECT_EQ(ack.sourceRevision, output.sourceRevision);
        EXPECT_EQ(ack.expectedSettingsRevision, input.settingsRevision);
        EXPECT_EQ(ack.acceptedSettingsRevision, output.settingsRevision);
    };
    open(0.625F, true, "cold-open");
    open(0.25F, false, "different-request");
    open(0.25F, false, "same-request");
    EXPECT_GT(engine->m5ProjectContext()->sourceRevision, original.sourceRevision);

    const auto input = engine->m5ProjectContext().value();
    auto request = authoredRequest(input, 0.25F);
    request.keysTailEnabled = false;
    Engine::M5TimelineUpdate geometry{true, 1, {}, {}, 0};
    const auto ack = engine->updateM5Configuration(request, false, &geometry);
    ASSERT_EQ(ack.result, ConfigurationResult::Accepted);
    const auto output = engine->m5ProjectContext().value();
    EXPECT_EQ(ack.sessionGeneration, input.sessionGeneration);
    EXPECT_EQ(ack.sourceRevision, output.sourceRevision);
    EXPECT_GT(ack.sourceRevision, input.sourceRevision);
    EXPECT_EQ(ack.acceptedSettingsRevision, input.settingsRevision);
    request.sourceRevision = output.sourceRevision;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);

    const auto audio = std::make_shared<const Payload>(std::vector<float>(128, 0.1F), 48000, 2, 64);
    for (const float mix : {0.625F, 0.25F}) {
        const auto before = engine->m5ProjectContext().value();
        auto restore = authoredRequest(before, mix);
        restore.keysTailEnabled = mix == 0.625F;
        const Engine::PreparedLaneClip clip{0, 11, restore.keysTailEnabled ? 10 : 20, 0, 64, audio};
        Engine::M5TimelineUpdate edit{true, 1, std::span(&clip, 1), {}, 0};
        const auto result = engine->updateM5Configuration(restore, false, &edit);
        ASSERT_EQ(result.result, ConfigurationResult::Accepted);
        EXPECT_EQ(result.sourceRevision, before.sourceRevision + 1);
        EXPECT_EQ(result.acceptedSettingsRevision, before.settingsRevision + 1);
        const auto committed = engine->m5ProjectContext().value();
        EXPECT_EQ(result.sourceRevision, committed.sourceRevision);
        EXPECT_EQ(result.acceptedSettingsRevision, committed.settingsRevision);
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.requested);
        EXPECT_EQ(status.requested->glue.mix, mix);
        EXPECT_EQ(status.requested->keysTailEnabled, restore.keysTailEnabled);
    }
}

TEST_F(AudioEngineM5ProductionParity, ReplacementClearsRetiredSoloAndAllowsTrackReuse) {
    engine->setTrackMixParams(1, 1.0F, 0.0F, false, true);
    auto &track = tracks[0];
    const auto payload = Engine::decodeClip(track.wavPath);
    ASSERT_TRUE(payload);
    const Engine::PreparedLaneClip clip{0, 11, firstSample, 0, frames, payload};
    const Engine::ProjectTrackMix strip{0, track.params, track.role, track.reverbSend, {}};
    const Engine::ProjectMasterMix master{120.0, {4, 4}, 1.0F, limiter, {}};
    const auto before = engine->m5ProjectContext().value();
    Engine::M5TimelineUpdate open{true,
                                  1,
                                  std::span(&clip, 1),
                                  "one-track",
                                  before.sessionGeneration + 1,
                                  std::span(&strip, 1),
                                  master};
    auto request = authoredRequest(before, 0.0F);
    request.enabled = false;
    ASSERT_EQ(engine->updateM5Configuration(request, false, &open).result,
              ConfigurationResult::Accepted);
    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 128, std::nullopt);
    engine->stopTransport();
    const auto output = (directory.path() / "retired-solo.wav").string();
    const auto result = dsp::exportMixToWav(std::span(&track, 1), output, dsp::WavFormat::Float32,
                                            1.0F, 257, limiter, {}, {false, firstSample, end});
    ASSERT_TRUE(result.ok) << result.error;
    dsp::WavReader wav;
    ASSERT_TRUE(wav.open(output));
    std::vector<float> offline(2 * frames);
    ASSERT_EQ(wav.readFrames(offline.data(), frames), frames);
    compare("retired_solo", live, offline, firstSample, 128, 257, 0, true);

    engine->setTrackMixParams(1, 1.0F, 0.0F, false, true);
    ASSERT_TRUE(engine->addPreparedClip(1, 12, payload, firstSample, 0, frames));
    ASSERT_TRUE(startAt());
    const auto reused = liveAudio(frames, 128, std::nullopt);
    EXPECT_NE(reused, live);
    EXPECT_TRUE(std::ranges::any_of(reused, [](float sample) { return std::abs(sample) > 1e-5F; }));
}

TEST_F(AudioEngineM5ProductionParity, RoleMixBatchChangesDryEqAndWetSendInLiveAndExport) {
    reverb = {.enabled = true, .roomSize = 0.65F};
    engine->setMasterReverbParams(reverb);
    auto context = engine->m5ProjectContext().value();
    ASSERT_EQ(engine->updateM5Configuration(authoredRequest(context, 0)).result,
              ConfigurationResult::Accepted);
    context = engine->m5ProjectContext().value();
    const auto cache = directory.path() / "m5";
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(context, cache));
    const auto baseline = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(baseline);
    const auto originalTracks = tracks;
    std::vector<float> baselineExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*baseline, baselineExport));

    constexpr std::size_t vocal = 1, guitar = 3;
    const dsp::ChannelEqParams guitarEq{.enabled = true, .midGainDb = -12, .midFreqHz = 366};
    std::array strips{
        Engine::ProjectTrackMix{guitar, tracks[guitar].params, dsp::TrackRole::Guitar, 0, guitarEq},
        Engine::ProjectTrackMix{vocal, tracks[vocal].params, dsp::TrackRole::Vocal, 1.1F, {}},
    };
    Engine::M5TimelineUpdate update{false, 0b1111, {}, {}, 0, strips};
    auto request = authoredRequest(context, 0);
    EXPECT_EQ(engine->updateM5Configuration(request, false, &update).result,
              ConfigurationResult::Invalid);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, context.settingsRevision);
    const auto afterRejection = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(afterRejection);
    EXPECT_EQ(afterRejection->identity, baseline->identity);
    ASSERT_TRUE(startAt());
    const auto rejectedLive = liveAudio(frames, 113, PathStatus::Ready);
    const auto latency = engine->m5PreparationStatus().effectiveLatencySamples;
    engine->stopTransport();
    ASSERT_GE(baselineExport.size(), rejectedLive.size());
    compare("role_mix_rejected_live", rejectedLive,
            std::span(baselineExport).first(rejectedLive.size()), firstSample, 113, 257, latency,
            false);

    strips[1].reverbSend = 0.65F;
    const auto accepted = engine->updateM5Configuration(request, false, &update);
    ASSERT_EQ(accepted.result, ConfigurationResult::Accepted);
    EXPECT_EQ(accepted.acceptedSettingsRevision, context.settingsRevision + 1);
    const auto edited = engine->m5ProjectContext().value();
    EXPECT_EQ(edited.sourceRevision, context.sourceRevision);
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin);
    EXPECT_EQ(pin->identity, baseline->identity);
    EXPECT_EQ(pin->generation, baseline->generation);
    EXPECT_EQ(pin->bass, baseline->bass);
    EXPECT_EQ(pin->modulation, baseline->modulation);
    EXPECT_EQ(pin->harmonic, baseline->harmonic);
    EXPECT_EQ(pin->keysWet, baseline->keysWet);
    EXPECT_EQ(pin->configurationIdentity, accepted.acceptedSettingsRevision);

    tracks[guitar].eq = guitarEq;
    std::vector<float> eqOnly;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*pin, eqOnly));
    tracks[vocal].reverbSend = strips[1].reverbSend;
    std::vector<float> withSend;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*pin, withSend));
    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 193, PathStatus::Ready);
    engine->stopTransport();
    ASSERT_GE(withSend.size(), live.size());
    compare("role_mix_live_export", live, std::span(withSend).first(live.size()), firstSample, 193,
            257, latency, false);

    const auto peakDifference = [](std::span<const float> a, std::span<const float> b) {
        double peak = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            peak = std::max(peak, std::abs(double(a[i]) - b[i]));
        return peak;
    };
    // Export can add a longer wet tail when a newly audible send excites it.
    ASSERT_GE(std::min({eqOnly.size(), baselineExport.size(), withSend.size()}), 2 * frames);
    const auto eqDelta = peakDifference(std::span(eqOnly).first(2 * sendEnd),
                                        std::span(baselineExport).first(2 * sendEnd));
    const auto wetDelta = peakDifference(std::span(withSend).first(2 * frames).subspan(2 * sendEnd),
                                         std::span(eqOnly).first(2 * frames).subspan(2 * sendEnd));
    RecordProperty("role_mix_eq_delta", testing::PrintToString(eqDelta));
    RecordProperty("role_mix_wet_delta", testing::PrintToString(wetDelta));
    EXPECT_GT(eqDelta, 1e-3);
    EXPECT_GT(wetDelta, 1e-5);

    tracks = originalTracks;
    std::vector<float> pinnedAgain;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*baseline, pinnedAgain));
    EXPECT_EQ(pinnedAgain, baselineExport);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredEditReusesOnlyUnchangedBackingStores) {
    reverb.enabled = true;
    engine->setMasterReverbParams(reverb);
    auto context = engine->m5ProjectContext().value();
    ASSERT_EQ(engine->updateM5Configuration(authoredRequest(context, 0.625F)).result,
              ConfigurationResult::Accepted);
    const auto cache = directory.path() / "m5";
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto original = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(original && original->keysWet);
    std::vector<float> originalAudio;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*original, originalAudio));

    // Direct EQ on Vocal cannot change pre-insert analysis or prepared PCM.
    engine->setTrackEqParams(1, {.enabled = true, .midGainDb = -3, .midFreqHz = 1800});
    const auto eqOnly = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(eqOnly);
    EXPECT_EQ(eqOnly->generation, original->generation);
    EXPECT_EQ(eqOnly->identity, original->identity);
    EXPECT_EQ(eqOnly->configurationIdentity, original->configurationIdentity + 1);
    // Restore the export fixture's Vocal strip before comparing the send edit.
    engine->setTrackEqParams(1, {});

    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    engine->setTrackReverbSend(2, 0.2F);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_TRUE(engine->isTransportActive()); // A dependent edit resumes through M4.
    engine->stopTransport();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto send = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(send && send->keysWet);
    EXPECT_EQ(send->bass, original->bass);
    EXPECT_EQ(send->modulation, original->modulation);
    EXPECT_EQ(send->harmonic, original->harmonic); // Harmony analyzes the unsent Keys input.
    EXPECT_NE(send->keysWet, original->keysWet);
    EXPECT_NE(send->generation, original->generation);
    std::vector<float> sendAudio;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*send, sendAudio));
    EXPECT_NE(sendAudio, originalAudio);

    engine->beginM5ResourceUpdate(true);
    engine->setTrackMixParams(1, 0.45F, 0.0F, false, false);
    engine->finishM5ResourceUpdate(true, false);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto lead = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(lead && lead->keysWet);
    EXPECT_NE(lead->identity.modulation, send->identity.modulation);
    EXPECT_NE(lead->modulation, send->modulation);
    EXPECT_EQ(lead->harmonic, send->harmonic);
    EXPECT_NE(lead->bass, send->bass);
    EXPECT_NE(lead->keysWet, send->keysWet);

    context = engine->m5ProjectContext().value();
    auto withoutKeys = authoredRequest(context, 0.625F);
    withoutKeys.keysTailEnabled = false;
    ASSERT_EQ(engine->updateM5Configuration(withoutKeys).result, ConfigurationResult::Accepted);
    context = engine->m5ProjectContext().value();
    ASSERT_EQ(engine->submitCurrentM5Preparation(context.projectId, context.sessionGeneration,
                                                 streams & ~dsp::m5::M5KeysWetStream, std::nullopt,
                                                 cache, &context),
              Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Ready);
    const auto dry = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(dry);
    EXPECT_FALSE(dry->keysWet);
    EXPECT_EQ(dry->bass, lead->bass);
    EXPECT_EQ(dry->modulation, lead->modulation);
    EXPECT_EQ(dry->harmonic, lead->harmonic);
    std::vector<float> dryAudio, oldPinAgain;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*dry, dryAudio));
    EXPECT_NE(dryAudio, sendAudio);
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*original, oldPinAgain));
    EXPECT_EQ(oldPinAgain, originalAudio);
}

TEST_F(AudioEngineM5ProductionParity, RoleMixRebuildsTunedRiffAndKeysWetWithoutReanalyzing) {
    constexpr std::size_t riff = 2, keysBass = 3;
    constexpr auto keysRole = dsp::TrackRole::Keys;
    reverb.enabled = true;
    engine->setMasterReverbParams(reverb);
    tracks[keysBass].role = keysRole;
    auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0);
    request.tuner.applyAuthoredCommand = true;
    request.tuner.followAmount01 = 0;
    std::array strips{
        Engine::ProjectTrackMix{riff, tracks[riff].params, keysRole, tracks[riff].reverbSend, {}},
        Engine::ProjectTrackMix{
            keysBass, tracks[keysBass].params, keysRole, 0, {}, dsp::M5KeysRole::Bass},
    };
    Engine::M5TimelineUpdate update{false, 0b1111, {}, {}, 0, strips};
    ASSERT_EQ(engine->updateM5Configuration(request, false, &update).result,
              ConfigurationResult::Accepted);
    const auto cache = directory.path() / "m5";
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto legacy = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(legacy && legacy->bass);

    context = engine->m5ProjectContext().value();
    request.sourceRevision = context.sourceRevision;
    request.expectedSettingsRevision = context.settingsRevision;
    request.keysRolesEnabled = true;
    ASSERT_EQ(engine->updateM5Configuration(request, false, &update).result,
              ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto split = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(split && split->bass && split->keysWet);
    EXPECT_EQ(split->identity.sourceRevision, legacy->identity.sourceRevision);
    EXPECT_NE(split->identity.sourcePcm, legacy->identity.sourcePcm);
    EXPECT_NE(split->bass, legacy->bass);
    EXPECT_EQ(split->modulation, legacy->modulation);
    EXPECT_EQ(split->harmonic, legacy->harmonic);
    EXPECT_EQ(split->keysWet, legacy->keysWet);

    const auto pcmAt = [&](const auto &store, auto &output) {
        ASSERT_EQ(store->read(firstSample, output, store->config().identity),
                  dsp::m5::M5CacheStatus::Ready);
    };
    const auto peakDelta = [](const auto &a, const auto &b) {
        float peak = 0.0F;
        for (std::size_t i = 0; i < a.size(); ++i)
            peak = std::max(peak, std::abs(a[i] - b[i]));
        return peak;
    };
    std::array<float, 4096> dryBefore{}, wetBefore{}, dryAfter{}, wetAfter{}, bassSendWet{};
    ASSERT_NO_FATAL_FAILURE(pcmAt(split->bass, dryBefore));
    ASSERT_NO_FATAL_FAILURE(pcmAt(split->keysWet, wetBefore));
    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    strips[0].eq = {.enabled = true, .midGainDb = -12, .midFreqHz = 440};
    ASSERT_EQ(engine->updateM5Configuration(request, false, &update).result,
              ConfigurationResult::Accepted);
    ASSERT_FALSE(engine->captureM5ExportSnapshot());
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto eq = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(eq && eq->bass && eq->keysWet);
    EXPECT_EQ(eq->modulation, split->modulation);
    EXPECT_EQ(eq->harmonic, split->harmonic);
    ASSERT_NO_FATAL_FAILURE(pcmAt(eq->bass, dryAfter));
    ASSERT_NO_FATAL_FAILURE(pcmAt(eq->keysWet, wetAfter));
    EXPECT_GT(peakDelta(dryAfter, dryBefore), 1e-3F);
    EXPECT_GT(peakDelta(wetAfter, wetBefore), 1e-5F);

    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    strips[1].reverbSend = 0.75F;
    ASSERT_EQ(engine->updateM5Configuration(request, false, &update).result,
              ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto wet = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(wet && wet->keysWet);
    EXPECT_EQ(wet->bass, eq->bass);
    EXPECT_EQ(wet->modulation, eq->modulation);
    EXPECT_EQ(wet->harmonic, eq->harmonic);
    ASSERT_NO_FATAL_FAILURE(pcmAt(wet->keysWet, bassSendWet));
    EXPECT_GT(peakDelta(bassSendWet, wetAfter), 1e-5F);

    tracks[riff].eq = strips[0].eq;
    tracks[keysBass].m5KeysRole = dsp::M5KeysRole::Bass;
    tracks[keysBass].reverbSend = strips[1].reverbSend;
    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 197, PathStatus::Ready);
    const auto latency = engine->m5PreparationStatus().effectiveLatencySamples;
    engine->stopTransport();
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*wet, offline));
    ASSERT_GE(offline.size(), live.size());
    compare("tuned_riff_role_mix", live, std::span(offline).first(live.size()), firstSample, 197,
            257, latency, false);
}

TEST_F(AudioEngineM5ProductionParity, ChannelEqRunsThroughEmptyLiveBlocks) {
    constexpr std::size_t keysFrames = 640; // Ends exactly on a Live block boundary.
    constexpr auto resumeSample = firstSample + 2 * keysFrames;
    ASSERT_NO_FATAL_FAILURE(loadTone(2, 109, keysFrames, keysFrames));
    const std::vector<float> resumedPcm(2 * keysFrames, 0.12F);
    const auto keysPcm = std::make_shared<const Payload>(resumedPcm, 48000, 2, keysFrames);
    ASSERT_TRUE(engine->addPreparedClip(2, 21, keysPcm, resumeSample, 0, keysFrames));
    tracks[2].eq = {.enabled = true, .hpfEnabled = true, .hpfFreqHz = 40};
    // Export the same lane with two distinct clips so the EQ state spans the gap.
    auto resumed = tracks[2];
    resumed.wavPath = (directory.path() / "resumed-keys.wav").string();
    resumed.startFrame = resumeSample;
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(resumed.wavPath, 48000, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(resumedPcm.data(), keysFrames));
    ASSERT_TRUE(writer.close());
    auto clips = std::vector(tracks.begin(), tracks.end());
    clips[2].trackIndex = resumed.trackIndex = 2;
    clips.push_back(resumed);
    engine->setTrackEqParams(2, tracks[2].eq);
    reverb.enabled = true;
    engine->setMasterReverbParams(reverb);

    ASSERT_TRUE(startAt());
    const auto ordinaryLive = liveAudio(frames, 128, std::nullopt);
    engine->stopTransport();
    std::vector<float> ordinaryExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, nullptr, ordinaryExport, end, clips));
    ASSERT_GE(ordinaryExport.size(), ordinaryLive.size());
    compare("eq_gap_m4", ordinaryLive, std::span(ordinaryExport).first(ordinaryLive.size()),
            firstSample, 128, 257, 0, false);

    const auto context = engine->m5ProjectContext().value();
    const auto request = authoredRequest(context, 0);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(
        prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin && pin->keysWet);
    ASSERT_TRUE(startAt());
    const auto live = liveAudio(frames, 128, PathStatus::Ready);
    const auto latency = engine->m5PreparationStatus().effectiveLatencySamples;
    engine->stopTransport();
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*pin, offline, end, clips));
    ASSERT_GE(offline.size(), live.size());
    compare("eq_gap_m5", live, std::span(offline).first(live.size()), firstSample, 128, 257,
            latency, false);
}

TEST_F(AudioEngineM5ProductionParity, EditsOutsidePreparedTracksKeepPreparedBackings) {
    using namespace dsp;
    engine->setTrackRole(3, TrackRole::Keys);
    engine->setTrackReverbSend(3, 0.5F);
    engine->setTrackMixParams(3, 0.75F, 0.25F, true, false);
    engine->setTrackMixParams(2, 0.0F, -0.25F, false, false);
    engine->setTrackRole(4, TrackRole::Keys); // Audible strip, but no source clips.
    engine->setTrackReverbSend(4, 0.5F);
    engine->setMasterReverbParams({.enabled = true});
    const auto context = engine->m5ProjectContext().value();
    const auto request = authoredRequest(context, 0);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(
        prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
    const auto before = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(before && before->keysWet);
    for (const auto track : {2, 3, 4}) {
        engine->setTrackEqParams(track, {.enabled = true, .midGainDb = -6});
        engine->setTrackReverbSend(track, 0.9F);
        const auto after = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(after);
        EXPECT_EQ(after->generation, before->generation);
        EXPECT_EQ(after->keysWet, before->keysWet);
        EXPECT_EQ(after->bass, before->bass);
    }
}

TEST_F(AudioEngineM5ProductionParity, MixerSendCoalescesWhenKeysWetIsDisabledOrOff) {
    using namespace dsp::m5;
    const auto cache = directory.path() / "m5";
    for (const bool enableTail : {false, true}) {
        // An enabled tail with reverb Off still provides an aligned silent stream.
        engine->setMasterReverbParams({.enabled = !enableTail});
        const auto context = engine->m5ProjectContext().value();
        auto request = authoredRequest(context, 0);
        request.keysTailEnabled = enableTail;
        ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
        const auto required = enableTail ? streams : streams & ~M5KeysWetStream;
        const auto submit = [&](const auto &current) {
            return engine->submitCurrentM5Preparation(current.projectId, current.sessionGeneration,
                                                      required, std::nullopt, cache, &current);
        };
        ASSERT_EQ(submit(engine->m5ProjectContext().value()), Result::Accepted);
        before.entered.acquire();
        before.resume.release();
        ASSERT_TRUE(stopped(captures.back()));
        const auto ready = engine->advanceM5Preparation();
        ASSERT_TRUE(ready.ready);
        const auto pin = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(pin);
        EXPECT_EQ(static_cast<bool>(pin->keysWet), enableTail);

        engine->setTrackReverbSend(2, 0.25F);
        ASSERT_EQ(submit(engine->m5ProjectContext().value()), Result::Coalesced);
        const auto stillReady = engine->m5PreparationStatus();
        ASSERT_TRUE(stillReady.ready);
        EXPECT_EQ(stillReady.ready->identity, ready.ready->identity);
        EXPECT_EQ(stillReady.ready->generation, ready.ready->generation);

        ASSERT_TRUE(startAt());
        ASSERT_TRUE(engine->m5PreparationStatus().active);
        const auto previousContext = engine->m5ProjectContext().value();
        engine->setTrackReverbSend(2, 0.75F);
        EXPECT_EQ(submit(previousContext), Result::Stale);
        ASSERT_EQ(submit(engine->m5ProjectContext().value()), Result::Coalesced);
        const auto active = engine->m5PreparationStatus().active;
        ASSERT_TRUE(active);
        EXPECT_EQ(active->identity, ready.ready->identity);
        EXPECT_EQ(active->generation, ready.ready->generation);
        EXPECT_TRUE(engine->isTransportActive());
        engine->stopTransport();
        const auto after = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(after);
        EXPECT_EQ(after->bass, pin->bass);
        EXPECT_EQ(after->keysWet, pin->keysWet);
    }
}

TEST_F(AudioEngineM5ProductionParity, InsertEditsRespectHalfOpenPreparedRange) {
    using namespace dsp;
    engine->setTrackRole(3, TrackRole::Keys);
    engine->setTrackRole(4, TrackRole::Keys);
    ASSERT_TRUE(engine->updateTrackClip(3, 14, end, 0, frames));
    const auto early = std::make_shared<const Payload>(std::vector<float>(firstSample, 0.1F), 48000,
                                                       1, firstSample);
    ASSERT_TRUE(engine->addPreparedClip(4, 15, early, 0, 0, firstSample));
    for (const auto track : {3, 4})
        engine->setTrackReverbSend(track, 0.5F);
    engine->setMasterReverbParams({.enabled = true});
    ASSERT_NO_FATAL_FAILURE(prepareFull());
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin && pin->keysWet);
    ASSERT_EQ(pin->identity.startSample, firstSample);
    ASSERT_EQ(pin->identity.endSample, end);

    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    for (const auto track : {3, 4}) {
        engine->setTrackEqParams(track, {.enabled = true, .midGainDb = -6});
        engine->setTrackReverbSend(track, 0.9F);
        const auto active = engine->m5PreparationStatus().active;
        ASSERT_TRUE(active);
        EXPECT_EQ(active->generation, pin->generation);
        EXPECT_EQ(active->identity, pin->identity);
    }
    engine->setTrackReverbSend(2, 0.9F); // This clip overlaps the range.
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Stale);
}

TEST_F(AudioEngineM5ProductionParity, MixerSendRevokesWiderDeferredRangeWithoutStoppingActive) {
    using namespace dsp;
    engine->setTrackRole(3, TrackRole::Keys);
    ASSERT_TRUE(engine->updateTrackClip(3, 14, end, 0, frames));
    engine->setMasterReverbParams({.enabled = true});
    ASSERT_NO_FATAL_FAILURE(prepareFull());
    ASSERT_TRUE(startAt());
    block();
    const auto playing = engine->m5PreparationStatus();
    ASSERT_TRUE(playing.active);
    ASSERT_EQ(playing.active->identity.endSample, end);
    ASSERT_GT(playing.effectiveLatencySamples, 0);
    const auto stream = Streams::output;
    ASSERT_EQ(submitWithIdentity(playing.active->identity, engine->m5ProjectContext().value(), {},
                                 {}, streams),
              Result::Accepted);
    before.entered.acquire();
    const auto submitWider = [&] {
        const auto context = engine->m5ProjectContext().value();
        return engine->submitCurrentM5Preparation(context.projectId, context.sessionGeneration,
                                                  streams, 1, directory.path() / "wider", &context);
    };
    ASSERT_EQ(submitWider(), Result::Backpressured);
    const auto deferred = engine->m5PreparationStatus();
    ASSERT_TRUE(deferred.requestedIdentity);
    EXPECT_EQ(deferred.requestedIdentity->endSample, end + frames);

    engine->setTrackReverbSend(3, 0.9F);
    const auto edited = engine->m5PreparationStatus();
    EXPECT_FALSE(edited.requestedIdentity);
    ASSERT_TRUE(edited.active);
    EXPECT_EQ(edited.active->identity, playing.active->identity);
    EXPECT_EQ(edited.effectiveLatencySamples, playing.effectiveLatencySamples);

    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    EXPECT_EQ(submitWider(), Result::Backpressured);
    const auto replacement = engine->advanceM5Preparation();
    ASSERT_TRUE(replacement.requestedIdentity);
    EXPECT_NE(replacement.requestedIdentity, deferred.requestedIdentity);
    ASSERT_TRUE(replacement.active);
    EXPECT_EQ(replacement.active->generation, playing.active->generation);
    EXPECT_EQ(Streams::output, stream);
    EXPECT_EQ(stream->closes, 0);

    engine->setTrackReverbSend(4, 0.7F); // Generic strip, outside the prepared Keys send bus.
    EXPECT_NE(engine->m5PreparationStatus().settingsRevision, replacement.settingsRevision);
    submitWider(); // The Studio pump observes the new project settings revision.
    const auto unchanged = engine->advanceM5Preparation();
    EXPECT_EQ(unchanged.requestedIdentity, replacement.requestedIdentity);
    ASSERT_TRUE(unchanged.active);
    EXPECT_EQ(unchanged.active->identity, playing.active->identity);

    engine->stopTransport();
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Rendering);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto ready = engine->advanceM5Preparation();
    ASSERT_TRUE(ready.ready);
    EXPECT_EQ(ready.ready->identity, replacement.requestedIdentity);
}

TEST_F(AudioEngineM5ProductionParity, StopSupersedesKeysSendDuringDeviceStart) {
    using namespace std::chrono_literals;
    using TransitionResult = daw::AudioEngine::M5TransitionResult;
    engine->setMasterReverbParams({.enabled = true});
    ASSERT_NO_FATAL_FAILURE(prepareFull());
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    oboe::AudioStream::beforeOutputStartCompletion = pausePublication;
    daw::test::afterTransportCommandPublication = signalDelivery;
    std::thread edit([&] { engine->setTrackReverbSend(2, 0.2F); });
    const bool reachedStart = publication.entered.try_acquire_for(3s);
    const auto provisional = reachedStart ? Streams::output : nullptr;
    std::thread stop([&] { engine->stopTransport(); });
    if (reachedStart) {
        EXPECT_TRUE(delivery.entered.try_acquire_for(3s));
    }
    publication.resume.release();
    edit.join();
    stop.join();
    oboe::AudioStream::beforeOutputStartCompletion = nullptr;
    daw::test::afterTransportCommandPublication = nullptr;

    ASSERT_TRUE(provisional);
    EXPECT_FALSE(engine->isTransportActive());
    EXPECT_EQ(provisional->closes, 1);
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.lastTransition);
    EXPECT_EQ(status.lastTransition->result, TransitionResult::Superseded);
}

TEST_F(AudioEngineM5ProductionParity, OffRendersAlignedSilentWetWithoutKeys) {
    using namespace dsp::m5;
    ASSERT_TRUE(engine->removeTrackClip(2, 13));
    const auto context = engine->m5ProjectContext().value();
    ASSERT_EQ(engine->updateM5Configuration(authoredRequest(context, 0)).result,
              ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), directory.path()));
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin && pin->keysWet);
    std::vector<float> wet(2 * frames, 1.0F);
    ASSERT_EQ(pin->keysWet->read(firstSample, wet, pin->keysWet->config().identity),
              M5CacheStatus::Ready);
    EXPECT_TRUE(std::ranges::all_of(wet, [](float sample) { return sample == 0.0F; }));
}

TEST_F(AudioEngineM5ProductionParity, PreparedKeysWetFollowsEffectiveModeAndRetainsOldPins) {
    using namespace dsp::m5;
    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0);
    request.keysTail.followAmount01 = 0;
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto cache = directory.path() / "m5";
    const auto prepare = [&] { prepareAuthored(engine->m5ProjectContext().value(), cache); };
    const auto pcm = [&](const Snapshot &pin, std::vector<float> &audio) {
        ASSERT_TRUE(pin.keysWet);
        audio.resize(2 * frames);
        ASSERT_EQ(pin.keysWet->read(firstSample, audio, pin.keysWet->config().identity),
                  M5CacheStatus::Ready);
    };
    const auto verifyBackings = [](const Snapshot &previous, const Snapshot &next) {
        EXPECT_EQ(next.bass, previous.bass);
        EXPECT_EQ(next.modulation, previous.modulation);
        EXPECT_EQ(next.harmonic, previous.harmonic);
        EXPECT_NE(next.keysWet, previous.keysWet);
        EXPECT_NE(next.identity.tail, previous.identity.tail);
    };

    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto off = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(off);
    std::vector<float> silent, stereoPcm, smartPcm, bypassPcm, pinnedAgain;
    ASSERT_NO_FATAL_FAILURE(pcm(*off, silent));
    EXPECT_TRUE(std::ranges::all_of(silent, [](float sample) { return sample == 0.0F; }));

    engine->setMasterReverbParams({.enabled = true, .roomSize = 0.72F});
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto stereo = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(stereo);
    verifyBackings(*off, *stereo);
    ASSERT_NO_FATAL_FAILURE(pcm(*stereo, stereoPcm));
    EXPECT_NE(stereoPcm, silent);

    constexpr std::array<float, 11> smartParams{500, 1400, 110, -28, 5, 5, 150, 1.8F, .3F, -12, 0};
    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    request.style = Engine::M4StyleRequest{{}, {}, smartParams, false, false, 2, true};
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto smart = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(smart);
    verifyBackings(*stereo, *smart);
    ASSERT_NO_FATAL_FAILURE(pcm(*smart, smartPcm));
    EXPECT_NE(smartPcm, stereoPcm);
    EXPECT_NE(smartPcm, silent);

    // Changing the inactive master Stereo section must not evict Smart PCM.
    engine->setMasterReverbParams({.enabled = false, .roomSize = 0.8F});
    const auto unchanged = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged->keysWet, smart->keysWet);
    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    request.bypass = true;
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto bypass = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(bypass);
    verifyBackings(*smart, *bypass);
    ASSERT_NO_FATAL_FAILURE(pcm(*bypass, bypassPcm));
    EXPECT_EQ(bypassPcm, silent);
    ASSERT_NO_FATAL_FAILURE(pcm(*smart, pinnedAgain));
    EXPECT_EQ(pinnedAgain, smartPcm);

    engine->setMasterReverbParams({.enabled = true, .roomSize = 0.72F});
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto bypassStereo = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(bypassStereo);
    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    request.keysTail.releaseMs = 350;
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto longerRelease = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(longerRelease);
    verifyBackings(*bypassStereo, *longerRelease);
}

TEST(M5AuthoredVoiceProjectionTest, DecodesBandsIdentitySectionsAndRevisionWithoutActivation) {
    daw::M5AuthoredVoiceProfiles authored{};
    authored.presentMask = 3;
    authored.active = 2;
    constexpr std::array<float, 8> vocal{1100, 2, -24, 3, 12, 150, -8, 0};
    constexpr std::array<float, 8> keys{2200, 3, -30, 4, 15, 180, -9, 1};
    std::copy(vocal.begin(), vocal.end(), authored.vocal[1].begin());
    std::copy(keys.begin(), keys.end(), authored.keys[0].begin());
    authored.vocalSizes[1] = vocal.size();
    authored.keysSizes[0] = keys.size();
    authored.sectionCount = 2;
    authored.sections[0] = {10, 20, 2};
    authored.sections[1] = {20, std::numeric_limits<std::int64_t>::max(), 1};
    // Unused capacity is not decoded, including nonfinite garbage.
    authored.vocal[0].back() = std::numeric_limits<float>::quiet_NaN();
    authored.sections.back() = {-1, -1, -1};
    dsp::m5::VoiceProfileProjectionConfig candidate{};
    candidate.enabled = true;
    candidate.chest.calibrated = candidate.falsetto.calibrated = true;
    candidate.baseBandCount = 1;
    ASSERT_TRUE(authored.stageProjection(candidate, 73));
    EXPECT_FALSE(candidate.enabled);
    EXPECT_EQ(candidate.revision, 73u);
    EXPECT_EQ(candidate.sampleRate, 48000);
    EXPECT_EQ(candidate.baseBandCount, 0u);
    EXPECT_EQ(candidate.mode, dsp::m5::RegisterEstimator::Mode::ManualFalsetto);
    EXPECT_TRUE(candidate.hasChest && candidate.hasFalsetto);
    EXPECT_EQ(candidate.chest.identity, dsp::m5::VoiceProfileIdentity::Chest);
    EXPECT_EQ(candidate.falsetto.identity, dsp::m5::VoiceProfileIdentity::Falsetto);
    EXPECT_FALSE(candidate.chest.calibrated || candidate.falsetto.calibrated);
    EXPECT_EQ(candidate.chest.eligibleFrameCount, 0u);
    EXPECT_EQ(candidate.chest.sourceRevision, 0u);
    EXPECT_EQ(candidate.chest.mu, (std::array<double, 4>{}));
    EXPECT_EQ(candidate.falsetto.dynamicBandCount, 1u);
    EXPECT_EQ(candidate.falsetto.dynamicBands[0],
              (dsp::DynamicBandConfig{1100, 2, -24, 3, 12, 150, -8, false}));
    EXPECT_EQ(candidate.chest.dynamicBandCount, 0u);
    EXPECT_EQ(candidate.chest.sidechainBandCount, 1u);
    const auto &band = candidate.chest.sidechainBands[0];
    EXPECT_EQ(band.frequencyHz, 2200);
    EXPECT_EQ(band.q, 3);
    EXPECT_EQ(band.thresholdDb, -30);
    EXPECT_EQ(band.ratio, 4);
    EXPECT_EQ(band.attackMs, 15);
    EXPECT_EQ(band.releaseMs, 180);
    EXPECT_EQ(band.maxReductionDb, -9);
    EXPECT_TRUE(band.isActive);
    EXPECT_EQ(candidate.sectionCount, 2u);
    EXPECT_EQ(candidate.sections[0].profile, dsp::m5::VoiceProfileIdentity::Falsetto);
    EXPECT_EQ(candidate.sections[1].profile, dsp::m5::VoiceProfileIdentity::Chest);
    EXPECT_EQ(candidate.sections[0].startSample, 10);
    EXPECT_EQ(candidate.sections[0].endSample, 20);
    EXPECT_EQ(candidate.sections[1].endSample, std::numeric_limits<std::int64_t>::max());
    authored = {};
    ASSERT_TRUE(authored.stageProjection(candidate, 74));
    EXPECT_FALSE(candidate.hasChest || candidate.hasFalsetto);
    EXPECT_EQ(candidate.sectionCount, 0u);
    EXPECT_EQ(candidate.chest.sidechainBandCount, 0u);
    EXPECT_EQ(candidate.falsetto.dynamicBandCount, 0u);
    EXPECT_EQ(candidate.mode, dsp::m5::RegisterEstimator::Mode::ManualUnspecified);
}

TEST(M5AuthoredVoiceProjectionTest, ModesRemainIntentAndMissingSectionProfileIsNotSubstituted) {
    using namespace dsp::m5;
    daw::M5AuthoredVoiceProfiles authored{};
    authored.presentMask = 1;
    authored.sectionCount = 1;
    authored.sections[0] = {10, 20, 2};
    VoiceProfileProjectionConfig candidate{};
    for (const int mode : {0, 1}) {
        authored.mode = mode;
        ASSERT_TRUE(authored.stageProjection(candidate, 17));
        EXPECT_EQ(candidate.mode, mode == 0 ? RegisterEstimator::Mode::ManualUnspecified
                                            : RegisterEstimator::Mode::Auto);
        EXPECT_FALSE(candidate.enabled);
        // Only the test enables the internal seam, not an AudioEngine consumer.
        candidate.enabled = true;
        VoiceProfileProjection projection;
        ASSERT_TRUE(projection.prepare(candidate));
        for (const int sample : {0, 10, 19, 20}) {
            const auto result =
                projection.process(nullptr, nullptr, ModulationFrame::neutral(), sample);
            EXPECT_FALSE(result.profileApplied);
            EXPECT_TRUE(result.usingBaseBands);
        }
    }
    for (const int active : {1, 2}) {
        authored.presentMask = 3;
        authored.mode = 0;
        authored.active = active;
        ASSERT_TRUE(authored.stageProjection(candidate, 18));
        EXPECT_EQ(candidate.mode, active == 1 ? RegisterEstimator::Mode::ManualChest
                                              : RegisterEstimator::Mode::ManualFalsetto);
    }
}

TEST(M5AuthoredVoiceProjectionTest, FullBandCapacityCopiesSidechainPrefixAndKeepsTailEmpty) {
    daw::M5AuthoredVoiceProfiles authored{};
    authored.presentMask = 3;
    constexpr std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    for (std::size_t profile = 0; profile < 2; ++profile) {
        for (std::size_t i = 0; i < authored.vocal[profile].size(); i += band.size())
            std::copy(band.begin(), band.end(), authored.vocal[profile].begin() + i);
        for (std::size_t i = 0; i < authored.keys[profile].size(); i += band.size())
            std::copy(band.begin(), band.end(), authored.keys[profile].begin() + i);
        authored.vocalSizes[profile] = authored.vocal[profile].size();
        authored.keysSizes[profile] = authored.keys[profile].size();
    }
    dsp::m5::VoiceProfileProjectionConfig candidate{};
    ASSERT_TRUE(authored.stageProjection(candidate, 1));
    for (const auto *profile : {&candidate.chest, &candidate.falsetto}) {
        EXPECT_EQ(profile->dynamicBandCount, dsp::DynamicBiquadEQ::kMaxBands);
        EXPECT_EQ(profile->sidechainBandCount, dsp::SidechainUnmasker::kMaxBands);
        EXPECT_EQ(profile->dynamicBands.back().frequencyHz, 1000);
        EXPECT_EQ(profile->sidechainBands[profile->sidechainBandCount - 1].frequencyHz, 1000);
        for (std::size_t i = profile->sidechainBandCount; i < profile->sidechainBands.size(); ++i)
            EXPECT_EQ(profile->sidechainBands[i], dsp::SidechainBandConfig{});
    }
}

TEST(M5AuthoredVoiceProjectionTest, InvalidAdmissionPreservesDestination) {
    for (int defect = 0; defect < 10; ++defect) {
        daw::M5AuthoredVoiceProfiles authored{};
        switch (defect) {
        case 0:
            authored.mode = 2;
            break;
        case 1:
            authored.active = 1;
            break;
        case 2:
            authored.presentMask = -1;
            break;
        case 3:
            authored.sectionCount = authored.sections.size() + 1;
            break;
        case 4:
            authored.sectionCount = 1;
            authored.sections[0] = {10, 10, 1};
            break;
        case 5:
            authored.sectionCount = 1;
            authored.sections[0] = {0, 10, 3};
            break;
        case 6:
            authored.vocalSizes[0] = authored.vocal[0].size() + 1;
            break;
        case 7:
            authored.presentMask = 1;
            authored.vocalSizes[0] = 7;
            break;
        case 8:
            authored.presentMask = 1;
            authored.keysSizes[0] = 8;
            break;
        case 9:
            authored.vocalSizes[0] = 8;
            break;
        }
        dsp::m5::VoiceProfileProjectionConfig candidate{};
        candidate.enabled = true;
        candidate.revision = 99;
        candidate.chest.calibrated = true;
        candidate.sectionCount = 1;
        candidate.sections[0] = {42, 84, dsp::m5::VoiceProfileIdentity::Falsetto};
        EXPECT_FALSE(authored.stageProjection(candidate, 100)) << defect;
        EXPECT_TRUE(candidate.enabled);
        EXPECT_EQ(candidate.revision, 99u);
        EXPECT_TRUE(candidate.chest.calibrated);
        EXPECT_EQ(candidate.sectionCount, 1u);
        EXPECT_EQ(candidate.sections[0].startSample, 42);
    }
}

TEST_F(AudioEngineM5ProductionParity, AuthoredVoiceBandsValidateCommitAndClearAtomically) {
    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0.625F);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    auto changed = request;
    changed.voiceProfiles.presentMask = 3;
    changed.voiceProfiles.active = 2;
    constexpr std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    std::copy(band.begin(), band.end(), changed.voiceProfiles.vocal[0].begin());
    changed.voiceProfiles.vocalSizes[0] = band.size();
    const auto revision = request.expectedSettingsRevision;
    EXPECT_EQ(engine->updateM5Configuration(changed, true).result, ConfigurationResult::Validated);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    for (int defect = 0; defect < 10; ++defect) {
        auto invalid = changed;
        switch (defect) {
        case 0:
            invalid.voiceProfiles.presentMask = 1;
            break;
        case 1:
            invalid.voiceProfiles.active = 3;
            break;
        case 2:
            invalid.voiceProfiles.vocalSizes[0] = 7;
            break;
        case 3:
            invalid.voiceProfiles.keysSizes[1] = 10000;
            break;
        case 4:
            invalid.voiceProfiles.vocal[0][0] = std::numeric_limits<float>::quiet_NaN();
            break;
        case 5:
            invalid.voiceProfiles.vocal[0][7] = 0.5F;
            break;
        case 6:
            invalid.voiceProfiles.presentMask = -1;
            break;
        case 7:
            invalid.voiceProfiles.active = 0;
            invalid.voiceProfiles.presentMask = 2; // Bands in an absent slot.
            break;
        case 8:
        case 9:
            std::copy(band.begin(), band.end(), invalid.voiceProfiles.keys[1].begin());
            invalid.voiceProfiles.keysSizes[1] = band.size();
            invalid.voiceProfiles.keys[1][defect == 8 ? 0 : 7] =
                defect == 8 ? std::numeric_limits<float>::infinity() : 0.5F;
            break;
        }
        invalid.intensity = 0.5F;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
        EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    }
    ASSERT_EQ(engine->updateM5Configuration(changed).result, ConfigurationResult::Accepted);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision + 1);
    EXPECT_EQ(engine->updateM5Configuration(changed).result, ConfigurationResult::Stale);
    changed.expectedSettingsRevision = revision + 1;
    changed.voiceProfiles.vocal[0].back() = 99; // Unused capacity is not authored state.
    EXPECT_EQ(engine->updateM5Configuration(changed).result, ConfigurationResult::NoOp);
    request.expectedSettingsRevision = revision + 1;
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    request.expectedSettingsRevision = revision + 2;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
}

TEST_F(AudioEngineM5ProductionParity,
       AuthoredVoiceModeIsExplicitAtomicIntentNotRendererActivation) {
    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0.625F);
    request.enabled = false;
    // Establish a disabled baseline; Auto may be authored without calibration,
    // but this storage checkpoint must not turn on a render path.
    const auto baseline = engine->updateM5Configuration(request);
    ASSERT_TRUE(baseline.result == ConfigurationResult::Accepted ||
                baseline.result == ConfigurationResult::NoOp);
    request.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    const auto revision = request.expectedSettingsRevision;
    auto autoRequest = request;
    autoRequest.voiceProfiles.mode = 1;
    EXPECT_EQ(engine->updateM5Configuration(autoRequest, true).result,
              ConfigurationResult::Validated);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    for (const int mode : {-1, 2}) {
        auto invalid = request;
        invalid.voiceProfiles.mode = mode;
        invalid.intensity = 0.5F;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
        EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    }
    const auto accepted = engine->updateM5Configuration(autoRequest);
    ASSERT_EQ(accepted.result, ConfigurationResult::Accepted);
    EXPECT_EQ(accepted.acceptedSettingsRevision, revision + 1);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    EXPECT_EQ(engine->updateM5Configuration(autoRequest).result, ConfigurationResult::Stale);
    autoRequest.expectedSettingsRevision = revision + 1;
    EXPECT_EQ(engine->updateM5Configuration(autoRequest).result, ConfigurationResult::NoOp);
    request.expectedSettingsRevision = revision + 1;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    request.expectedSettingsRevision = revision + 2;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredVoiceSectionsAreBoundedAtomicProjectState) {
    const auto context = engine->m5ProjectContext().value();
    auto baseline = authoredRequest(context, 0.625F);
    baseline.enabled = false;
    const auto initial = engine->updateM5Configuration(baseline);
    ASSERT_TRUE(initial.result == ConfigurationResult::Accepted ||
                initial.result == ConfigurationResult::NoOp);
    baseline.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    const auto revision = baseline.expectedSettingsRevision;
    auto request = baseline;
    // A missing profile ID is a valid authored choice (eventual base fallback),
    // not permission to substitute the other profile or create calibration.
    request.voiceProfiles.sectionCount = 2;
    request.voiceProfiles.sections[0] = {0, 100, 1};
    request.voiceProfiles.sections[1] = {100, std::numeric_limits<std::int64_t>::max(), 2};
    EXPECT_EQ(engine->updateM5Configuration(request, true).result, ConfigurationResult::Validated);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
    EXPECT_EQ(engine->updateM5Configuration(baseline).result, ConfigurationResult::NoOp);
    for (int defect = 0; defect < 7; ++defect) {
        auto invalid = request;
        switch (defect) {
        case 0:
            invalid.voiceProfiles.sectionCount = invalid.voiceProfiles.sections.size() + 1;
            break;
        case 1:
            invalid.voiceProfiles.sections[0][0] = -1;
            break;
        case 2:
            invalid.voiceProfiles.sections[0][1] = 0;
            break;
        case 3:
            invalid.voiceProfiles.sections[1][0] = 99;
            break;
        case 4:
            invalid.voiceProfiles.sections[0][2] = 0;
            break;
        case 5:
            invalid.voiceProfiles.sections[1][2] = 3;
            break;
        case 6:
            std::swap(invalid.voiceProfiles.sections[0], invalid.voiceProfiles.sections[1]);
            break;
        }
        invalid.intensity = 0.5F;
        EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
        EXPECT_EQ(engine->updateM5Configuration(invalid, true).result,
                  ConfigurationResult::Invalid);
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision);
        EXPECT_EQ(engine->updateM5Configuration(baseline).result, ConfigurationResult::NoOp);
    }
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, revision + 1);
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Stale);
    request.expectedSettingsRevision = revision + 1;
    request.voiceProfiles.sections.back() = {-1, -1, -1}; // Unused storage is normalized.
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    // Project replacement clears sections as part of the same accepted transaction.
    baseline.expectedSettingsRevision = revision + 1;
    Engine::M5TimelineUpdate replacement{
        true, 0, {}, "sections-replaced", context.sessionGeneration + 1};
    ASSERT_EQ(engine->updateM5Configuration(baseline, false, &replacement).result,
              ConfigurationResult::Accepted);
    const auto replaced = engine->m5ProjectContext().value();
    auto cleared = authoredRequest(replaced, 0.625F);
    cleared.enabled = false;
    EXPECT_EQ(engine->updateM5Configuration(cleared).result, ConfigurationResult::NoOp);
    auto limit = cleared;
    limit.voiceProfiles.sectionCount = limit.voiceProfiles.sections.size();
    for (std::size_t i = 0; i < limit.voiceProfiles.sectionCount; ++i) {
        const auto start = static_cast<std::int64_t>(2 * i);
        limit.voiceProfiles.sections[i] = {start, start + 1, 1};
    }
    EXPECT_EQ(engine->updateM5Configuration(limit, true).result, ConfigurationResult::Validated);
    EXPECT_EQ(engine->updateM5Configuration(cleared).result, ConfigurationResult::NoOp);
}

TEST_F(AudioEngineM5ProductionParity, VoiceCaptureUsesExactAuthoredContextAndOwnsItsData) {
    using namespace dsp::m5;
    const auto before = engine->m5ProjectContext().value();
    const auto baseline = engine->captureM5VoiceProfiles(before);
    ASSERT_TRUE(baseline);
    auto request = authoredRequest(before, 0.625F);
    request.enabled = false;
    request.voiceProfiles.presentMask = 1;
    request.voiceProfiles.active = 1;
    request.voiceProfiles.sectionCount = 1;
    request.voiceProfiles.sections[0] = {10, 20, 2};
    constexpr std::array<float, 8> band{1100, 2, -24, 3, 12, 150, -8, 1};
    constexpr std::array<float, 8> baseBand{2200, 3, -30, 4, 15, 180, -9, 0};
    constexpr std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8F, .3F, -12, 0};
    request.style = Engine::M4StyleRequest{baseBand, band, reverb, true, true, 2, true};
    request.intensity = 1.5F;
    request.bypass = true;
    std::copy(band.begin(), band.end(), request.voiceProfiles.vocal[0].begin());
    request.voiceProfiles.vocalSizes[0] = band.size();
    ASSERT_EQ(engine->updateM5Configuration(request, true).result, ConfigurationResult::Validated);
    const auto preview = engine->captureM5VoiceProfiles(before);
    ASSERT_TRUE(preview);
    EXPECT_EQ(preview->baseStyle.styleIntensity, baseline->baseStyle.styleIntensity);
    EXPECT_EQ(preview->baseStyle.styleBypass, baseline->baseStyle.styleBypass);
    EXPECT_EQ(preview->baseStyle.dynamicEqBandCount, baseline->baseStyle.dynamicEqBandCount);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    EXPECT_FALSE(engine->captureM5VoiceProfiles(before));
    const auto context = engine->m5ProjectContext().value();
    const auto capture = engine->captureM5VoiceProfiles(context);
    ASSERT_TRUE(capture);
    EXPECT_EQ(capture->context.projectId, context.projectId);
    EXPECT_EQ(capture->context.projectKey, context.projectKey);
    EXPECT_EQ(capture->context.sourceRevision, context.sourceRevision);
    EXPECT_EQ(capture->context.sessionGeneration, context.sessionGeneration);
    EXPECT_EQ(capture->context.engineEpoch, context.engineEpoch);
    EXPECT_EQ(capture->context.settingsRevision, context.settingsRevision);
    EXPECT_EQ(capture->candidate.revision, context.settingsRevision);
    EXPECT_FALSE(capture->candidate.enabled);
    EXPECT_EQ(capture->candidate.mode, RegisterEstimator::Mode::ManualChest);
    EXPECT_EQ(capture->candidate.chest.dynamicBands[0].frequencyHz, 1100);
    EXPECT_FALSE(capture->candidate.chest.calibrated);
    EXPECT_EQ(capture->candidate.sections[0].profile, VoiceProfileIdentity::Falsetto);
    EXPECT_EQ(capture->baseStyle.styleIntensity, 1.5F);
    EXPECT_TRUE(capture->baseStyle.styleBypass);
    EXPECT_TRUE(capture->baseStyle.dynamicEqEnabled);
    EXPECT_EQ(capture->baseStyle.dynamicEqBandCount, 1u);
    EXPECT_EQ(capture->baseStyle.dynamicEqBands[0],
              (dsp::DynamicBandConfig{2200, 3, -30, 4, 15, 180, -9, false}));
    EXPECT_EQ(capture->baseStyle.unmaskMode, 2);
    EXPECT_EQ(capture->baseStyle.unmaskBandCount, 1u);
    EXPECT_EQ(capture->baseStyle.unmaskBands[0].frequencyHz, 1100);
    EXPECT_TRUE(capture->baseStyle.smartReverbEnabled);
    EXPECT_EQ(capture->baseStyle.wetGainDb, -12);
    EXPECT_EQ(capture->candidate.baseBandCount, 0u); // Raw inputs, no ownership policy applied.
    EXPECT_EQ(baseline->candidate.sectionCount, 0u);
    EXPECT_FALSE(baseline->candidate.hasChest);
    for (int defect = 0; defect < 6; ++defect) {
        auto stale = context;
        switch (defect) {
        case 0:
            stale.projectId += "-wrong";
            break;
        case 1:
            ++stale.projectKey;
            break;
        case 2:
            ++stale.sessionGeneration;
            break;
        case 3:
            ++stale.sourceRevision;
            break;
        case 4:
            ++stale.settingsRevision;
            break;
        case 5:
            ++stale.engineEpoch;
            break;
        }
        EXPECT_FALSE(engine->captureM5VoiceProfiles(stale)) << defect;
    }
    request.expectedSettingsRevision = context.settingsRevision;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    EXPECT_TRUE(engine->captureM5VoiceProfiles(context));
    request.voiceProfiles.mode = 2;
    request.intensity = 0.25F;
    request.bypass = false;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Invalid);
    const auto afterInvalid = engine->captureM5VoiceProfiles(context);
    ASSERT_TRUE(afterInvalid);
    EXPECT_EQ(afterInvalid->baseStyle.styleIntensity, 1.5F);
    EXPECT_TRUE(afterInvalid->baseStyle.styleBypass);
    request.voiceProfiles = {};
    request.style = Engine::M4StyleRequest{band, {}, reverb, false, false, 2, false};
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    EXPECT_FALSE(engine->captureM5VoiceProfiles(context));
    const auto cleared = engine->captureM5VoiceProfiles(engine->m5ProjectContext().value());
    ASSERT_TRUE(cleared);
    EXPECT_FALSE(cleared->candidate.hasChest);
    EXPECT_EQ(cleared->candidate.sectionCount, 0u);
    EXPECT_EQ(cleared->baseStyle.styleIntensity, 0.25F);
    EXPECT_FALSE(cleared->baseStyle.styleBypass);
    EXPECT_FALSE(cleared->baseStyle.dynamicEqEnabled);
    EXPECT_FALSE(cleared->baseStyle.smartReverbEnabled);
    EXPECT_EQ(cleared->baseStyle.unmaskMode, 0);
    EXPECT_EQ(cleared->baseStyle.dynamicEqBands[0].frequencyHz, 1100);
    // Old value remains independent of later edits and caller-owned request buffers.
    request.voiceProfiles.vocal[0][0] = 9999;
    EXPECT_EQ(capture->candidate.chest.dynamicBands[0].frequencyHz, 1100);
    EXPECT_EQ(capture->candidate.sectionCount, 1u);
    EXPECT_EQ(capture->baseStyle.styleIntensity, 1.5F);
    EXPECT_TRUE(capture->baseStyle.styleBypass);
    EXPECT_EQ(capture->baseStyle.dynamicEqBands[0].frequencyHz, 2200);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
}

TEST_F(AudioEngineM5ProductionParity, VoicePolicyReplacesBundleAndReusesUnchangedBackings) {
    const auto initial = engine->m5ProjectContext().value();
    auto request = authoredRequest(initial, 0.625F);
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto preparedContext = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(preparedContext, directory.path() / "m5"));
    const auto ready = engine->m5PreparationStatus();
    ASSERT_EQ(ready.state, State::Ready);
    const auto pinned = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pinned);
    EXPECT_TRUE(captures.back().voicePolicy.expired());
    const auto oldCapture = engine->captureM5VoiceProfiles(preparedContext);
    ASSERT_TRUE(oldCapture);

    request.expectedSettingsRevision = preparedContext.settingsRevision;
    request.voiceProfiles.presentMask = 3;
    request.voiceProfiles.active = 1;
    request.voiceProfiles.sectionCount = 1;
    request.voiceProfiles.sections[0] = {firstSample + 512, firstSample + 1024, 2};
    const auto ack = engine->updateM5Configuration(request);
    ASSERT_EQ(ack.result, ConfigurationResult::Accepted);
    const auto authoredContext = engine->m5ProjectContext().value();
    EXPECT_EQ(authoredContext.settingsRevision, preparedContext.settingsRevision + 1);
    EXPECT_FALSE(engine->captureM5VoiceProfiles(preparedContext));
    const auto capture = engine->captureM5VoiceProfiles(authoredContext);
    ASSERT_TRUE(capture);
    EXPECT_EQ(capture->candidate.revision, ack.acceptedSettingsRevision);
    EXPECT_TRUE(capture->candidate.hasChest);
    EXPECT_FALSE(capture->candidate.enabled);
    EXPECT_FALSE(oldCapture->candidate.hasChest);
    EXPECT_EQ(capture->baseStyle.dynamicEqBandCount, oldCapture->baseStyle.dynamicEqBandCount);

    EXPECT_EQ(engine->m5PreparationStatus().state, State::Stale);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    ASSERT_TRUE(ready.requestedIdentity);
    EXPECT_FALSE(engine->captureM5VoiceDecisionAtStoppedPlayhead(*ready.requestedIdentity));
    ASSERT_EQ(engine->submitCurrentM5Preparation(
                  authoredContext.projectId, authoredContext.sessionGeneration, streams,
                  std::nullopt, directory.path() / "m5", &authoredContext),
              Result::Accepted);
    before.entered.acquire();
    const auto policy = captures.back().voicePolicy.lock();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Ready);
    const auto after = engine->m5PreparationStatus();
    EXPECT_NE(after.preparationGeneration, ready.preparationGeneration);
    EXPECT_NE(after.requestedIdentity, ready.requestedIdentity);
    ASSERT_TRUE(policy);
    EXPECT_TRUE(policy->enabled);
    ASSERT_TRUE(after.requestedIdentity);
    EXPECT_EQ(policy->revision, after.requestedIdentity->settingsRevision);
    EXPECT_EQ(policy->mode, dsp::m5::RegisterEstimator::Mode::ManualChest);
    ASSERT_EQ(policy->sectionCount, 1u);
    EXPECT_EQ(policy->sections[0].startSample, firstSample + 512);
    EXPECT_FALSE(policy->chest.calibrated);

    engine->setPlayheadFrames(firstSample + 720);
    const auto sectionDecision =
        engine->captureM5VoiceDecisionAtStoppedPlayhead(*after.requestedIdentity);
    ASSERT_TRUE(sectionDecision);
    EXPECT_EQ(sectionDecision->sampleIndex, firstSample + 720);
    EXPECT_EQ(sectionDecision->effectiveProfile, dsp::m5::VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(sectionDecision->profileApplied);
    engine->setPlayheadFrames(firstSample + 2048);
    const auto coldSeekDecision =
        engine->captureM5VoiceDecisionAtStoppedPlayhead(*after.requestedIdentity);
    ASSERT_TRUE(coldSeekDecision);
    EXPECT_EQ(coldSeekDecision->sampleIndex, firstSample + 2048);
    EXPECT_EQ(coldSeekDecision->effectiveProfile, dsp::m5::VoiceProfileIdentity::Chest);
    EXPECT_TRUE(coldSeekDecision->profileApplied);
    engine->setPlayheadFrames(after.requestedIdentity->endSample);
    EXPECT_FALSE(engine->captureM5VoiceDecisionAtStoppedPlayhead(*after.requestedIdentity));

    const auto updatedPin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(updatedPin);
    EXPECT_NE(updatedPin->identity, pinned->identity);
    EXPECT_NE(updatedPin->generation, pinned->generation);
    EXPECT_EQ(updatedPin->bass, pinned->bass);
    EXPECT_EQ(updatedPin->modulation, pinned->modulation);
    EXPECT_EQ(updatedPin->harmonic, pinned->harmonic);
    EXPECT_EQ(updatedPin->keysWet, pinned->keysWet);
    EXPECT_EQ(updatedPin->configurationIdentity, authoredContext.settingsRevision);
    EXPECT_EQ(pinned->configurationIdentity, preparedContext.settingsRevision);
    EXPECT_TRUE(updatedPin->config.voiceProfile.enabled);
    EXPECT_TRUE(updatedPin->voiceDecisions);
    EXPECT_FALSE(pinned->config.voiceProfile.enabled);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredVoiceDecisionsAreConsumedByLiveAndPinnedExport) {
    using namespace dsp::m5;
    const auto &vocalPath = tracks[1].wavPath;
    dsp::WavReader sourceBefore;
    ASSERT_TRUE(sourceBefore.open(vocalPath));
    ASSERT_EQ(sourceBefore.channels(), 2);
    ASSERT_EQ(sourceBefore.totalFrames(), frames);
    std::vector<float> originalVocal(2 * frames);
    ASSERT_EQ(sourceBefore.readFrames(originalVocal.data(), frames), frames);

    const auto initial = engine->m5ProjectContext().value();
    auto baselineRequest = authoredRequest(initial, 0.625F);
    constexpr std::array<float, 8> baseKeysBand{440, 4, -48, 4, 2, 80, -9, 1};
    constexpr std::array<float, 11> reverb{50, 10000, 0, -20, 1, 5, 100, 1, 0, 0, 0};
    baselineRequest.style = Engine::M4StyleRequest{{}, baseKeysBand, reverb, false, true, 2, false};
    ASSERT_EQ(engine->updateM5Configuration(baselineRequest).result, ConfigurationResult::Accepted);
    const auto baselineContext = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(baselineContext, directory.path() / "m5"));
    const auto baselineSnapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(baselineSnapshot);
    ASSERT_FALSE(baselineSnapshot->voiceDecisions);
    ASSERT_TRUE(startAt());
    const auto baselineLive = liveAudio(frames, 128, PathStatus::Ready);
    engine->stopTransport();
    std::vector<float> baselineExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*baselineSnapshot, baselineExport));
    auto withoutBaseKeys = *baselineSnapshot;
    withoutBaseKeys.config.riffUnmaskMode = dsp::UnmaskingMode::Off;
    std::vector<float> noBaseKeysExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &withoutBaseKeys, noBaseKeysExport));
    ASSERT_GE(std::min(baselineExport.size(), noBaseKeysExport.size()), 2 * 2048U);
    double baseKeysDifference = 0.0;
    for (std::size_t i = 2 * 1024; i < 2 * 2048; ++i) {
        baseKeysDifference =
            std::max(baseKeysDifference, std::abs(double(baselineExport[i]) - noBaseKeysExport[i]));
    }
    EXPECT_GT(baseKeysDifference, 1e-4);

    auto voiceRequest = authoredRequest(baselineContext, 0.625F);
    voiceRequest.voiceProfiles.presentMask = 3;
    // Auto is unavailable here. The explicit section must still be audible.
    voiceRequest.voiceProfiles.mode = 1;
    voiceRequest.voiceProfiles.sectionCount = 1;
    voiceRequest.voiceProfiles.sections[0] = {firstSample + 2048, firstSample + 6144, 2};
    constexpr std::array<float, 8> chestBand{220, 10, -60, 20, 0.1F, 5, -24, 1};
    constexpr std::array<float, 8> falsettoBand{220, 10, -60, 20, 0.1F, 5, -3, 1};
    std::copy(chestBand.begin(), chestBand.end(), voiceRequest.voiceProfiles.vocal[0].begin());
    std::copy(falsettoBand.begin(), falsettoBand.end(),
              voiceRequest.voiceProfiles.vocal[1].begin());
    voiceRequest.voiceProfiles.vocalSizes[0] = chestBand.size();
    voiceRequest.voiceProfiles.vocalSizes[1] = falsettoBand.size();
    voiceRequest.expectedSettingsRevision = baselineContext.settingsRevision;
    ASSERT_EQ(engine->updateM5Configuration(voiceRequest).result, ConfigurationResult::Accepted);
    const auto voiceContext = engine->m5ProjectContext().value();
    ASSERT_EQ(voiceContext.settingsRevision, baselineContext.settingsRevision + 1);
    EXPECT_EQ(voiceContext.sourceRevision, baselineContext.sourceRevision);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(voiceContext, directory.path() / "m5"));
    const auto voiceSnapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(voiceSnapshot);
    ASSERT_TRUE(voiceSnapshot->config.voiceProfile.enabled);
    ASSERT_TRUE(voiceSnapshot->voiceDecisions);
    EXPECT_FALSE(voiceSnapshot->voiceDecisions->at(firstSample + 2047).profileApplied);
    EXPECT_EQ(voiceSnapshot->voiceDecisions->at(firstSample + 2048).effectiveProfile,
              VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(voiceSnapshot->voiceDecisions->at(firstSample + 2048).profileApplied);
    EXPECT_FALSE(voiceSnapshot->voiceDecisions->at(firstSample + 6144).profileApplied);
    EXPECT_EQ(voiceSnapshot->configurationIdentity, voiceContext.settingsRevision);
    ASSERT_TRUE(startAt());
    const auto voiceLive = liveAudio(frames, 128, PathStatus::Ready);
    const auto voiceLatency = engine->m5PreparationStatus().effectiveLatencySamples;
    ASSERT_GT(voiceLatency, 0);
    engine->stopTransport();
    std::vector<float> voiceExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*voiceSnapshot, voiceExport));

    compare("authored_voice_live_export", voiceLive, voiceExport, firstSample, 128, 257,
            voiceLatency, false);

    const auto skip = static_cast<std::size_t>(2 * voiceLatency);
    ASSERT_EQ(baselineLive.size(), voiceLive.size());
    ASSERT_GT(voiceLive.size(), skip);
    double maxDifference = 0.0;
    for (std::size_t i = skip; i < voiceLive.size(); ++i)
        maxDifference =
            std::max(maxDifference, std::abs(static_cast<double>(baselineLive[i]) - voiceLive[i]));
    RecordProperty("authored_voice_baseline_difference", testing::PrintToString(maxDifference));
    EXPECT_GT(maxDifference, 2e-6);

    ASSERT_EQ(baselineExport.size(), voiceExport.size());
    EXPECT_TRUE(
        std::equal(baselineExport.begin(), baselineExport.begin() + 2 * 1024, voiceExport.begin()));
    maxDifference = 0.0;
    for (std::size_t i = 0; i < voiceExport.size(); ++i)
        maxDifference = std::max(maxDifference,
                                 std::abs(static_cast<double>(baselineExport[i]) - voiceExport[i]));
    RecordProperty("authored_voice_export_difference", testing::PrintToString(maxDifference));
    EXPECT_GT(maxDifference, 2e-6);

    // Keep the exact same decision and other DSP settings while changing only
    // the selected section's bands. A test with identical profile bands cannot
    // detect a renderer that ignores the section selection.
    voiceRequest.expectedSettingsRevision = voiceContext.settingsRevision;
    std::copy(chestBand.begin(), chestBand.end(), voiceRequest.voiceProfiles.vocal[1].begin());
    ASSERT_EQ(engine->updateM5Configuration(voiceRequest).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(
        prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
    const auto alternate = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(alternate);
    ASSERT_TRUE(startAt());
    const auto alternateLive = liveAudio(frames, 193, PathStatus::Ready);
    engine->stopTransport();
    std::vector<float> alternateExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*alternate, alternateExport));
    compare("authored_voice_alternate_live_export", alternateLive, alternateExport, firstSample,
            193, 257, voiceLatency, false);
    ASSERT_EQ(alternateExport.size(), voiceExport.size());
    EXPECT_TRUE(
        std::equal(voiceExport.begin(), voiceExport.begin() + 2 * 1024, alternateExport.begin()));
    double sectionDifference = 0.0;
    for (std::size_t i = 2 * 4096; i < 2 * 5500; ++i)
        sectionDifference =
            std::max(sectionDifference, std::abs(double(voiceExport[i]) - alternateExport[i]));
    EXPECT_GT(sectionDifference, 1e-4);

    constexpr std::array<float, 8> keysBand{440, 4, -60, 20, 0.5F, 5, -12, 1};
    voiceRequest.expectedSettingsRevision = engine->m5ProjectContext()->settingsRevision;
    std::copy(keysBand.begin(), keysBand.end(), voiceRequest.voiceProfiles.keys[1].begin());
    voiceRequest.voiceProfiles.keysSizes[1] = keysBand.size();
    ASSERT_EQ(engine->updateM5Configuration(voiceRequest).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(
        prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
    const auto keysPin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(keysPin);
    ASSERT_TRUE(startAt());
    const auto keysLive = liveAudio(frames, 199, PathStatus::Ready);
    engine->stopTransport();
    std::vector<float> keysExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*keysPin, keysExport));
    compare("authored_keys_profile_live_export", keysLive, keysExport, firstSample, 199, 257,
            voiceLatency, false);
    ASSERT_EQ(keysExport.size(), alternateExport.size());
    // Glue's latency-aligned oversampling filter can ring around the section
    // boundary. The prefix before that window must still null exactly.
    ASSERT_LT(voiceLatency, 2048);
    EXPECT_TRUE(std::equal(keysExport.begin(), keysExport.begin() + 2 * (2048 - voiceLatency),
                           alternateExport.begin()));
    double keysDifference = 0;
    for (std::size_t i = 2 * 4096; i < 2 * 5500; ++i)
        keysDifference =
            std::max(keysDifference, std::abs(double(keysExport[i]) - alternateExport[i]));
    EXPECT_GT(keysDifference, 1e-4);

    // With the live Keys bus silent, the same authored Keys bands must not
    // change standalone Bass. The prepared tail is identical in both renders.
    tracks[2].params.muted = true;
    std::vector<float> isolatedBassWithKeysBands, isolatedBassWithoutKeysBands;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*keysPin, isolatedBassWithKeysBands));
    ASSERT_NO_FATAL_FAILURE(
        exportAudio(firstSample, 257, &*alternate, isolatedBassWithoutKeysBands));
    EXPECT_EQ(isolatedBassWithKeysBands, isolatedBassWithoutKeysBands);

    dsp::WavReader sourceAfter;
    ASSERT_TRUE(sourceAfter.open(vocalPath));
    ASSERT_EQ(sourceAfter.channels(), sourceBefore.channels());
    ASSERT_EQ(sourceAfter.totalFrames(), sourceBefore.totalFrames());
    std::vector<float> renderedVocalSource(2 * frames);
    ASSERT_EQ(sourceAfter.readFrames(renderedVocalSource.data(), frames), frames);
    EXPECT_TRUE(std::equal(originalVocal.begin(), originalVocal.end(), renderedVocalSource.begin(),
                           [](float before, float after) {
                               return std::bit_cast<std::uint32_t>(before) ==
                                      std::bit_cast<std::uint32_t>(after);
                           }));
    RecordProperty("recorded_vocal_pcm_compared_samples", std::to_string(originalVocal.size()));
}

TEST_F(AudioEngineM5ProductionParity,
       AuthoredVoiceDecisionSurvivesStoppedSeekIntoLiveAndPinnedExport) {
    using namespace dsp::m5;
    ASSERT_NO_FATAL_FAILURE(loadTone(2, 109, frames));
    const auto memoryBefore = Engine::m5MemoryUsageForTest();
    const auto initial = engine->m5ProjectContext().value();
    auto request = authoredRequest(initial, 0.625F);
    request.voiceProfiles.presentMask = 3;
    request.voiceProfiles.active = 1;
    request.voiceProfiles.sectionCount = 1;
    request.voiceProfiles.sections[0] = {firstSample + 2048, firstSample + 6144, 2};
    constexpr std::array<float, 8> chestBand{220, 10, -60, 20, 0.1F, 5, -24, 1};
    constexpr std::array<float, 8> falsettoBand{220, 10, -60, 20, 0.1F, 5, -3, 1};
    std::copy(chestBand.begin(), chestBand.end(), request.voiceProfiles.vocal[0].begin());
    std::copy(falsettoBand.begin(), falsettoBand.end(), request.voiceProfiles.vocal[1].begin());
    request.voiceProfiles.vocalSizes[0] = chestBand.size();
    request.voiceProfiles.vocalSizes[1] = falsettoBand.size();
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto context = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(context, directory.path() / "m5"));
    auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot && snapshot->voiceDecisions);
    ASSERT_TRUE(startAt());
    engine->stopTransport();

    constexpr auto sectionSample = firstSample + 4096;
    constexpr auto manualSample = firstSample + 12288;
    engine->setPlayheadFrames(sectionSample);
    const auto stoppedSection = engine->captureM5VoiceDecisionAtStoppedPlayhead(snapshot->identity);
    ASSERT_TRUE(stoppedSection);
    const auto pinnedSection = snapshot->voiceDecisions->at(sectionSample);
    EXPECT_EQ(stoppedSection->sampleIndex, sectionSample);
    EXPECT_EQ(stoppedSection->revision, context.settingsRevision);
    EXPECT_EQ(stoppedSection->effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(stoppedSection->profileApplied);
    EXPECT_EQ(stoppedSection->revision, pinnedSection.revision);
    EXPECT_EQ(stoppedSection->effectiveProfile, pinnedSection.effectiveProfile);
    EXPECT_EQ(stoppedSection->profileApplied, pinnedSection.profileApplied);
    EXPECT_EQ(stoppedSection->usingBaseBands, pinnedSection.usingBaseBands);

    engine->setPlayheadFrames(manualSample);
    const auto stoppedManual = engine->captureM5VoiceDecisionAtStoppedPlayhead(snapshot->identity);
    ASSERT_TRUE(stoppedManual);
    const auto pinnedManual = snapshot->voiceDecisions->at(manualSample);
    EXPECT_EQ(stoppedManual->sampleIndex, manualSample);
    EXPECT_EQ(stoppedManual->effectiveProfile, VoiceProfileIdentity::Chest);
    EXPECT_TRUE(stoppedManual->profileApplied);
    EXPECT_FALSE(stoppedManual->registerResult.valid);
    EXPECT_EQ(stoppedManual->revision, pinnedManual.revision);
    EXPECT_EQ(stoppedManual->effectiveProfile, pinnedManual.effectiveProfile);
    EXPECT_EQ(stoppedManual->profileApplied, pinnedManual.profileApplied);
    EXPECT_EQ(stoppedManual->usingBaseBands, pinnedManual.usingBaseBands);

    constexpr std::size_t count = 4096;
    constexpr auto seek = sectionSample;
    ASSERT_TRUE(startAt(seek));
    const auto live = liveAudio(count, 113, PathStatus::Ready);
    const auto memoryLive = Engine::m5MemoryUsageForTest();
    const auto latency = engine->m5PreparationStatus().effectiveLatencySamples;
    ASSERT_GT(latency, 0);
    engine->stopTransport();
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(seek, 257, &*snapshot, offline, seek + count));
    compare("authored_voice_stopped_seek", live, offline, seek, 113, 257, latency, false);

    // Seek into the Vocal pause while Riff still plays. Neither the prepared
    // Export decision nor the live observation may drop the Manual selection.
    constexpr std::size_t pauseFrames = 1024;
    ASSERT_TRUE(startAt(manualSample));
    const auto pauseLive = liveAudio(pauseFrames, 113, PathStatus::Ready);
    const auto pauseDecision = engine->m5PreparationStatus().voiceObservation;
    ASSERT_TRUE(pauseDecision);
    EXPECT_TRUE(pauseDecision->profileApplied);
    EXPECT_EQ(pauseDecision->effectiveProfile, VoiceProfileIdentity::Chest);
    EXPECT_FALSE(pauseDecision->registerResult.valid);
    engine->stopTransport();
    std::vector<float> pauseExport;
    ASSERT_NO_FATAL_FAILURE(
        exportAudio(manualSample, 257, &*snapshot, pauseExport, manualSample + pauseFrames));
    compare("authored_voice_manual_pause", pauseLive, pauseExport, manualSample, 113, 257, latency,
            false);
    EXPECT_TRUE(
        std::ranges::any_of(pauseExport, [](float sample) { return std::abs(sample) > .01F; }));

    // Pin the section trace through engine teardown and render the same identity.
    engine.reset();
    const auto exportOnly = Engine::m5MemoryUsageForTest();
    EXPECT_EQ(exportOnly.pcm, memoryBefore.pcm);
    EXPECT_EQ(exportOnly.worker, memoryBefore.worker);
    EXPECT_GE(exportOnly.timeline,
              memoryBefore.timeline + snapshot->voiceDecisions->storageBytes());
    EXPECT_LT(exportOnly.timeline, memoryLive.timeline);
    std::vector<float> afterTeardown;
    ASSERT_NO_FATAL_FAILURE(exportAudio(seek, 257, &*snapshot, afterTeardown, seek + count));
    EXPECT_EQ(afterTeardown, offline);
    snapshot.reset();
    EXPECT_EQ(Engine::m5MemoryUsageForTest().timeline, memoryBefore.timeline);

    RecordProperty("stopped_seek_section_sample", std::to_string(sectionSample));
    RecordProperty("stopped_seek_manual_sample", std::to_string(manualSample));
    RecordProperty("stopped_seek_export_frames", std::to_string(offline.size() / 2));
}

TEST_F(AudioEngineM5ProductionParity, VoiceWorkerReceivesOnlyCurrentCalibration) {
    using namespace dsp::m5;
    constexpr std::int64_t calibrationFrames = 56000;
    ASSERT_NO_FATAL_FAILURE(loadTone(1, 216, calibrationFrames, calibrationFrames));
    const auto initial = engine->m5ProjectContext().value();
    auto request = authoredRequest(initial, 0.625F);
    request.voiceProfiles.presentMask = 1;
    request.voiceProfiles.mode = 1;
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto uncalibrated = engine->m5ProjectContext().value();
    const auto cache = directory.path() / "m5";
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(uncalibrated, cache));
    const auto oldIdentity = engine->m5PreparationStatus().requestedIdentity.value();

    std::uint64_t fingerprint = 0;
    const auto measured = engine->calibrateM5VoiceClip(uncalibrated, 1, 12,
                                                       VoiceProfileIdentity::Chest, &fingerprint);
    ASSERT_TRUE(measured.ok) << measured.error;
    request.expectedSettingsRevision = uncalibrated.settingsRevision;
    request.voiceCalibration.emplace()[0] = Engine::M5VoiceCalibrationInput{
        .track = 1,
        .clipId = 12,
        .length = calibrationFrames,
        .fingerprint = fingerprint,
        .eligibleFrames = static_cast<std::int64_t>(measured.diagnostics.eligibleFrames),
        .eligibleSpanSamples = measured.diagnostics.eligibleSpanSamples,
        .medians = measured.profile.mu,
        .scales = measured.profile.sigma,
    };
    request.requiredVoiceCalibrationMask = 1;
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Stale);
    const auto calibrated = engine->m5ProjectContext().value();
    ASSERT_EQ(engine->submitCurrentM5Preparation(calibrated.projectId, calibrated.sessionGeneration,
                                                 streams, std::nullopt, cache, &calibrated),
              Result::Accepted);
    before.entered.acquire();
    const auto policy = captures.back().voicePolicy.lock();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Ready);
    ASSERT_TRUE(policy);
    EXPECT_EQ(policy->mode, RegisterEstimator::Mode::Auto);
    EXPECT_TRUE(policy->chest.calibrated);
    EXPECT_EQ(policy->chest.sourceRevision, calibrated.sourceRevision);
    EXPECT_EQ(policy->chest.mu, measured.profile.mu);
    EXPECT_FALSE(policy->falsetto.calibrated);
    EXPECT_FALSE(engine->captureM5PreparationRequest(oldIdentity, calibrated.projectId,
                                                     calibrated.sessionGeneration,
                                                     calibrated.engineEpoch, 1, streams, 1));
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin);
    ASSERT_TRUE(pin->voiceDecisions);
    const auto neutral = pin->voiceDecisions->at(firstSample + 12000);
    EXPECT_FALSE(neutral.profileApplied);
    EXPECT_TRUE(neutral.registerResult.neutral);
    EXPECT_EQ(neutral.registerResult.activity, 0);
    ASSERT_TRUE(startAt());
    (void)liveAudio(256, 113, PathStatus::Ready);
    engine->stopTransport();

    ASSERT_NO_FATAL_FAILURE(loadTone(1, 109, calibrationFrames, calibrationFrames));
    const auto replaced = engine->m5ProjectContext().value();
    EXPECT_NE(replaced.sourceRevision, calibrated.sourceRevision);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(replaced, cache));
    const auto status = engine->m5PreparationStatus();
    const auto work = engine->captureM5PreparationRequest(
        status.requestedIdentity.value(), replaced.projectId, replaced.sessionGeneration,
        replaced.engineEpoch, status.preparationGeneration, streams, 1);
    ASSERT_TRUE(work && work->voicePolicy);
    EXPECT_FALSE(work->voicePolicy->chest.calibrated);
}

TEST_F(AudioEngineM5ProductionParity, AuthoredVoiceGapMatchesLiveAndPinnedExportOnReplay) {
    using dsp::m5::VoiceProfileIdentity;
    constexpr auto clipFrames = 3072;
    constexpr auto gapStart = firstSample + clipFrames;
    constexpr auto transition = gapStart + 256;
    constexpr auto resumeSample = gapStart + 512;
    constexpr auto replayStart = firstSample + 1024;
    constexpr std::size_t replayFrames = 6144;
    std::vector<dsp::MixdownTrackSpec> clips;
    reverb = {.enabled = true, .roomSize = 0.65F};
    engine->setMasterReverbParams(reverb);
    for (std::size_t track = 0; track < tracks.size(); ++track) {
        tracks[track].reverbSend = 0.0F;
        engine->setTrackReverbSend(track, 0.0F);
    }
    tracks[1].reverbSend = 0.65F;
    engine->setTrackReverbSend(1, tracks[1].reverbSend);
    ASSERT_NO_FATAL_FAILURE(loadGappedVocal(clipFrames, resumeSample, clips));
    auto noSendClips = clips;
    noSendClips[1].reverbSend = 0.0F;
    noSendClips.back().reverbSend = 0.0F;
    std::vector<float> noSendExport, sendExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, nullptr, noSendExport, end, noSendClips));
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, nullptr, sendExport, end, clips));
    ASSERT_GE(sendExport.size(), noSendExport.size());
    noSendExport.resize(sendExport.size(), 0.0F);
    double vocalSendDelta = 0.0;
    for (auto i = 2 * static_cast<std::size_t>(frames); i < sendExport.size(); ++i)
        vocalSendDelta = std::max(vocalSendDelta,
                                  std::abs(static_cast<double>(sendExport[i]) - noSendExport[i]));
    RecordProperty("authored_voice_gap_vocal_send_delta", testing::PrintToString(vocalSendDelta));
    EXPECT_GT(vocalSendDelta, 1e-5);

    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0);
    request.voiceProfiles.presentMask = 3;
    request.voiceProfiles.sectionCount = 2;
    request.voiceProfiles.sections[0] = {firstSample, transition, 1};
    request.voiceProfiles.sections[1] = {transition, end, 2};
    constexpr std::array<float, 8> chestBand{220, 4, -60, 20, 0.1F, 100, -24, 1};
    constexpr std::array<float, 8> falsettoBand{220, 4, -60, 20, 0.1F, 100, -3, 1};
    std::copy(chestBand.begin(), chestBand.end(), request.voiceProfiles.vocal[0].begin());
    std::copy(falsettoBand.begin(), falsettoBand.end(), request.voiceProfiles.vocal[1].begin());
    request.voiceProfiles.vocalSizes[0] = chestBand.size();
    request.voiceProfiles.vocalSizes[1] = falsettoBand.size();
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto cache = directory.path() / "m5";
    const auto authored = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(authored, cache));
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin && pin->voiceDecisions);
    EXPECT_EQ(pin->voiceDecisions->at(gapStart).effectiveProfile, VoiceProfileIdentity::Chest);
    EXPECT_EQ(pin->voiceDecisions->at(transition).effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(pin->voiceDecisions->at(resumeSample).profileApplied);

    ASSERT_TRUE(startAt(replayStart));
    const auto live = liveAudio(replayFrames, 128, PathStatus::Ready);
    const auto latency = engine->m5PreparationStatus().effectiveLatencySamples;
    engine->stopTransport();
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(
        exportAudio(replayStart, 257, &*pin, offline, replayStart + replayFrames, clips));
    ASSERT_GE(offline.size(), live.size());
    compare("authored_voice_clip_gap", live, std::span(offline).first(live.size()), replayStart,
            128, 257, latency, false);

    ASSERT_TRUE(startAt(replayStart));
    const auto repeated = liveAudio(replayFrames, 128, PathStatus::Ready);
    engine->stopTransport();
    EXPECT_EQ(repeated, live);
    std::vector<float> repeatedExport;
    ASSERT_NO_FATAL_FAILURE(
        exportAudio(replayStart, 257, &*pin, repeatedExport, replayStart + replayFrames, clips));
    EXPECT_EQ(repeatedExport, offline);

    request.expectedSettingsRevision = authored.settingsRevision;
    std::copy(chestBand.begin(), chestBand.end(), request.voiceProfiles.vocal[1].begin());
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(engine->m5ProjectContext().value(), cache));
    const auto alternate = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(alternate);
    std::vector<float> alternateExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(replayStart, 257, &*alternate, alternateExport,
                                        replayStart + replayFrames, clips));
    constexpr auto resumedOffset = 2 * (resumeSample - replayStart);
    constexpr auto resumedEnd = resumedOffset + 2 * 512;
    ASSERT_GE(offline.size(), resumedEnd);
    ASSERT_GE(alternateExport.size(), resumedEnd);
    double reentryDifference = 0.0;
    for (auto i = resumedOffset; i < resumedEnd; ++i) {
        reentryDifference =
            std::max(reentryDifference, std::abs(double(offline[i]) - alternateExport[i]));
    }
    RecordProperty("authored_voice_clip_gap_reentry_profile_difference",
                   testing::PrintToString(reentryDifference));
    EXPECT_GT(reentryDifference, 1e-4);
}

TEST_F(AudioEngineM5ProductionParity, ProfileToBaseAcrossGapMatchesLiveAndPinnedExport) {
    constexpr auto clipFrames = 3072;
    constexpr auto gapStart = firstSample + clipFrames;
    constexpr auto transition = gapStart + 256;
    constexpr auto resumeSample = gapStart + 512;
    constexpr auto replayStart = firstSample + 1024;
    constexpr auto windowFrames = resumeSample + 512 - replayStart;
    constexpr std::size_t replayFrames = 6144;
    constexpr std::size_t livePartition = 128;
    constexpr std::size_t exportPartition = 257;
    std::vector<dsp::MixdownTrackSpec> clips;
    ASSERT_NO_FATAL_FAILURE(loadGappedVocal(clipFrames, resumeSample, clips));

    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0);
    request.voiceProfiles.presentMask = 3;
    request.voiceProfiles.sectionCount = 1;
    request.voiceProfiles.sections[0] = {firstSample, transition, 1};
    constexpr std::array<float, 8> chestBand{220, 4, -60, 20, 0.1F, 100, -24, 1};
    constexpr std::array<float, 8> falsettoBand{220, 4, -60, 20, 0.1F, 100, -3, 1};
    constexpr dsp::DynamicBandConfig base{220, 4, -60, 20, 0.1F, 100, -12, true};
    constexpr std::array<float, 8> baseBand{
        base.frequencyHz, base.q,         base.thresholdDb, base.ratio,
        base.attackMs,    base.releaseMs, base.depthDb,     1};
    constexpr std::array<float, 11> reverbSettings{500, 6000, 25,  -20, 3, 5,
                                                   150, 1.8F, .3F, -12, 0};
    request.style = Engine::M4StyleRequest{baseBand, {}, reverbSettings, true, false, 2, false};
    for (auto &clip : clips) {
        if (clip.role == dsp::TrackRole::Vocal) {
            clip.dynamicEqBandCount = 1;
            clip.dynamicEqBands[0] = base;
        }
    }
    std::copy(chestBand.begin(), chestBand.end(), request.voiceProfiles.vocal[0].begin());
    std::copy(falsettoBand.begin(), falsettoBand.end(), request.voiceProfiles.vocal[1].begin());
    request.voiceProfiles.vocalSizes[0] = chestBand.size();
    request.voiceProfiles.vocalSizes[1] = falsettoBand.size();
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    ASSERT_NO_FATAL_FAILURE(
        prepareAuthored(engine->m5ProjectContext().value(), directory.path() / "m5"));
    const auto pin = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pin && pin->voiceDecisions);
    EXPECT_TRUE(pin->voiceDecisions->at(gapStart).profileApplied);
    EXPECT_TRUE(pin->voiceDecisions->at(transition).usingBaseBands);
    EXPECT_TRUE(pin->voiceDecisions->at(resumeSample).usingBaseBands);

    ASSERT_TRUE(startAt(replayStart));
    const auto live = liveAudio(replayFrames, livePartition, PathStatus::Ready);
    const auto latency = engine->m5PreparationStatus().effectiveLatencySamples;
    engine->stopTransport();
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(replayStart, exportPartition, &*pin, offline,
                                        replayStart + replayFrames, clips));
    // Include both sides of the transition and reentry, away from range-end processing.
    const auto comparisonSamples = static_cast<std::size_t>(2 * (windowFrames + latency));
    ASSERT_GE(live.size(), comparisonSamples);
    ASSERT_GE(offline.size(), comparisonSamples);
    compare("authored_profile_to_base_gap", std::span(live).first(comparisonSamples),
            std::span(offline).first(comparisonSamples), replayStart, livePartition,
            exportPartition, latency, true);

    ASSERT_TRUE(startAt(replayStart));
    constexpr auto preGapFrames = gapStart - replayStart;
    static_assert(preGapFrames % livePartition == 0);
    (void)liveAudio(preGapFrames, livePartition, PathStatus::Ready);
    constexpr auto gapFrames = resumeSample - gapStart;
    static_assert(gapFrames % livePartition == 0);
    std::array<float, 2 * gapFrames> gap{};
    const auto stream = Streams::output;
    const auto counts = dsp::test::measureCppAllocations([&] {
        for (std::size_t offset = 0; offset < gapFrames; offset += livePartition) {
            stream->callback->onAudioReady(stream.get(), gap.data() + 2 * offset, livePartition);
        }
    });
    EXPECT_EQ(engine->m5PreparationStatus().blockResult, PathStatus::Ready);
    engine->stopTransport();
    EXPECT_EQ(counts[0], 0U);
    EXPECT_EQ(counts[1], 0U);
    EXPECT_TRUE(std::ranges::equal(gap, std::span(live).subspan(2 * preGapFrames, gap.size())));
}

TEST_F(AudioEngineM5ProductionParity, CalibratedAuthoredAutoReachesLiveAndPinnedExport) {
    using namespace dsp::m5;
    constexpr std::int64_t calibrationFrames = 56000;
    constexpr std::int64_t falsettoClip = 42;
    ASSERT_NO_FATAL_FAILURE(loadTone(1, 216, calibrationFrames, calibrationFrames));
    ASSERT_NO_FATAL_FAILURE(loadTone(2, 109, 2 * calibrationFrames, 2 * calibrationFrames));
    std::vector<float> falsettoPcm(2 * calibrationFrames);
    for (std::int64_t i = 0; i < calibrationFrames; ++i) {
        const auto phase = 6.283185307179586 * (i % 109) / 109;
        falsettoPcm[2 * i] = static_cast<float>(0.32 * std::sin(phase));
        falsettoPcm[2 * i + 1] = static_cast<float>(0.29 * std::sin(phase + 0.17));
    }
    auto falsettoTrack = tracks[1];
    falsettoTrack.startFrame = firstSample + calibrationFrames;
    falsettoTrack.wavPath = (directory.path() / "falsetto.wav").string();
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(falsettoTrack.wavPath, 48000, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(falsettoPcm.data(), calibrationFrames));
    ASSERT_TRUE(writer.close());
    tracks.push_back(falsettoTrack);
    const auto falsetto =
        std::make_shared<const Payload>(std::move(falsettoPcm), 48000, 2, calibrationFrames);
    ASSERT_TRUE(engine->addPreparedClip(1, falsettoClip, falsetto, falsettoTrack.startFrame, 0,
                                        calibrationFrames));
    const auto initial = engine->m5ProjectContext().value();
    auto request = authoredRequest(initial, 0.625F);
    request.voiceProfiles.presentMask = 3;
    request.voiceProfiles.mode = 1;
    constexpr std::array<float, 8> chestBand{220, 10, -60, 20, 0.1F, 5, -24, 1};
    constexpr std::array<float, 8> falsettoBand{440, 10, -60, 20, 0.1F, 5, -12, 1};
    std::copy(chestBand.begin(), chestBand.end(), request.voiceProfiles.vocal[0].begin());
    std::copy(falsettoBand.begin(), falsettoBand.end(), request.voiceProfiles.vocal[1].begin());
    request.voiceProfiles.vocalSizes[0] = chestBand.size();
    request.voiceProfiles.vocalSizes[1] = falsettoBand.size();
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto uncalibrated = engine->m5ProjectContext().value();
    const auto cache = directory.path() / "m5";
    constexpr auto seek = firstSample + 12000;
    constexpr std::size_t count = 4096;
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(uncalibrated, cache));
    const auto base = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(base);
    ASSERT_TRUE(base->voiceDecisions);
    const auto unavailable = base->voiceDecisions->at(seek);
    EXPECT_TRUE(unavailable.registerResult.neutral);
    EXPECT_EQ(unavailable.registerResult.balance, 0.5);
    EXPECT_EQ(unavailable.registerResult.activity, 0);
    EXPECT_TRUE(unavailable.usingBaseBands);
    ASSERT_TRUE(startAt(seek));
    const auto baseLive = liveAudio(count, 113, PathStatus::Ready);
    const auto baseLatency = engine->m5PreparationStatus().effectiveLatencySamples;
    engine->stopTransport();
    std::vector<float> baseExport;
    ASSERT_NO_FATAL_FAILURE(exportAudio(seek, 257, &*base, baseExport, seek + count));
    compare("unavailable_auto_live_export", baseLive, baseExport, seek, 113, 257, baseLatency,
            false);

    Engine::M5VoiceCalibrationInputs inputs{};
    for (std::size_t profile = 0; profile < inputs.size(); ++profile) {
        std::uint64_t fingerprint = 0;
        const auto clip = profile == 0 ? 12 : falsettoClip;
        const auto measured = engine->calibrateM5VoiceClip(
            uncalibrated, 1, clip,
            profile == 0 ? VoiceProfileIdentity::Chest : VoiceProfileIdentity::Falsetto,
            &fingerprint);
        ASSERT_TRUE(measured.ok) << measured.error;
        inputs[profile] = Engine::M5VoiceCalibrationInput{
            .track = 1,
            .clipId = clip,
            .length = calibrationFrames,
            .fingerprint = fingerprint,
            .eligibleFrames = static_cast<std::int64_t>(measured.diagnostics.eligibleFrames),
            .eligibleSpanSamples = measured.diagnostics.eligibleSpanSamples,
            .medians = measured.profile.mu,
            .scales = measured.profile.sigma,
        };
    }
    request.expectedSettingsRevision = uncalibrated.settingsRevision;
    request.voiceCalibration = inputs;
    request.requiredVoiceCalibrationMask = 3;
    request.voiceProfiles.sectionCount = 1;
    request.voiceProfiles.sections[0] = {firstSample + 1024, firstSample + 2048, 2};
    ASSERT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Accepted);
    const auto calibrated = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(calibrated, cache));

    const auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot);
    EXPECT_TRUE(snapshot->config.voiceProfile.enabled);
    EXPECT_EQ(snapshot->config.voiceProfile.mode, RegisterEstimator::Mode::Auto);
    ASSERT_TRUE(snapshot->voiceDecisions);
    const auto initialDecision = snapshot->voiceDecisions->at(snapshot->startSample);
    EXPECT_TRUE(initialDecision.registerResult.neutral);
    EXPECT_TRUE(initialDecision.usingBaseBands);
    const auto sectionDecision = snapshot->voiceDecisions->at(firstSample + 1024);
    EXPECT_TRUE(sectionDecision.profileApplied);
    EXPECT_EQ(sectionDecision.effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_FALSE(snapshot->voiceDecisions->at(firstSample + 2048).profileApplied);
    const auto autoDecision = snapshot->voiceDecisions->at(seek);
    EXPECT_TRUE(autoDecision.registerResult.valid);
    EXPECT_EQ(autoDecision.registerResult.label, RegisterEstimator::Result::Label::Chest);
    EXPECT_TRUE(autoDecision.profileApplied);
    EXPECT_FALSE(autoDecision.usingBaseBands);
    auto firstEvidence = firstSample + 2048;
    while (firstEvidence < seek) {
        const auto decision = snapshot->voiceDecisions->at(firstEvidence).registerResult;
        if (decision.valid && decision.balance <= 0.35)
            break;
        ++firstEvidence;
    }
    const auto dwellEnd = firstEvidence + 7200;
    ASSERT_LE(dwellEnd, seek);
    EXPECT_FALSE(snapshot->voiceDecisions->at(dwellEnd - 1).profileApplied);
    EXPECT_EQ(snapshot->voiceDecisions->at(dwellEnd).registerResult.label,
              RegisterEstimator::Result::Label::Chest);
    engine->setPlayheadFrames(seek);
    const auto stoppedDecision =
        engine->captureM5VoiceDecisionAtStoppedPlayhead(snapshot->identity);
    ASSERT_TRUE(stoppedDecision);
    EXPECT_EQ(stoppedDecision->registerResult.label, autoDecision.registerResult.label);
    EXPECT_EQ(stoppedDecision->profileApplied, autoDecision.profileApplied);

    ASSERT_TRUE(startAt(seek));
    const auto live = liveAudio(count, 113, PathStatus::Ready);
    const auto status = engine->m5PreparationStatus();
    const auto latency = status.effectiveLatencySamples;
    ASSERT_EQ(latency, baseLatency);
    ASSERT_GT(latency, 0);
    EXPECT_EQ(status.effectiveVoiceMode, Engine::M5PreparationStatus::VoiceMode::Auto);
    ASSERT_TRUE(status.voiceObservation);
    const auto &observed = *status.voiceObservation;
    EXPECT_GE(observed.sampleIndex, seek);
    EXPECT_EQ(observed.revision, snapshot->identity.settingsRevision);
    EXPECT_EQ(observed.registerResult.label, RegisterEstimator::Result::Label::Chest);
    EXPECT_EQ(observed.registerResult.balance,
              snapshot->voiceDecisions->at(observed.sampleIndex).registerResult.balance);
    engine->stopTransport();
    EXPECT_FALSE(engine->m5PreparationStatus().voiceObservation);
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(seek, 257, &*snapshot, offline, seek + count));
    compare("calibrated_auto_live_export", live, offline, seek, 113, 257, latency, false);
    ASSERT_TRUE(startAt(seek));
    std::vector<float> unpolled(2 * count);
    for (std::size_t offset = 0; offset < count; offset += 113)
        Streams::output->process(unpolled.data() + 2 * offset,
                                 std::min<std::size_t>(113, count - offset));
    engine->stopTransport();
    EXPECT_EQ(unpolled, live);
    ASSERT_EQ(offline.size(), baseExport.size());
    double peakDifference = 0;
    for (std::size_t i = 0; i < offline.size(); ++i)
        peakDifference = std::max(peakDifference, std::abs(double(offline[i]) - baseExport[i]));
    EXPECT_GT(peakDifference, 1e-4);

    const auto falsettoSeek = firstSample + calibrationFrames + 18000;
    const auto falsettoDecision = snapshot->voiceDecisions->at(falsettoSeek);
    EXPECT_EQ(falsettoDecision.registerResult.label, RegisterEstimator::Result::Label::Falsetto);
    EXPECT_GT(falsettoDecision.registerResult.balance, 0.65);
    EXPECT_TRUE(falsettoDecision.profileApplied);
    EXPECT_FALSE(falsettoDecision.usingBaseBands);
    ASSERT_TRUE(startAt(falsettoSeek));
    const auto falsettoLive = liveAudio(count, 192, PathStatus::Ready);
    engine->stopTransport();
    std::vector<float> falsettoExport;
    ASSERT_NO_FATAL_FAILURE(
        exportAudio(falsettoSeek, 311, &*snapshot, falsettoExport, falsettoSeek + count));
    compare("calibrated_falsetto_live_export", falsettoLive, falsettoExport, falsettoSeek, 192, 311,
            latency, false);
    auto withoutMirror = *snapshot;
    withoutMirror.config.mirror.enabled = false;
    std::vector<float> noMirrorExport;
    ASSERT_NO_FATAL_FAILURE(
        exportAudio(falsettoSeek, 311, &withoutMirror, noMirrorExport, falsettoSeek + count));
    ASSERT_EQ(noMirrorExport.size(), falsettoExport.size());
    double mirrorDifference = 0;
    for (std::size_t i = 0; i < falsettoExport.size(); ++i)
        mirrorDifference =
            std::max(mirrorDifference, std::abs(double(falsettoExport[i]) - noMirrorExport[i]));
    EXPECT_GT(mirrorDifference, 1e-4);

    std::vector<float> pinnedBase;
    ASSERT_NO_FATAL_FAILURE(exportAudio(seek, 257, &*base, pinnedBase, seek + count));
    EXPECT_EQ(pinnedBase, baseExport);
}

TEST_F(AudioEngineM5ProductionParity,
       VoiceCaptureRejectsResourceUpdatesReplacementCloseAndShutdown) {
    const auto initial = engine->m5ProjectContext().value();
    engine->beginM5ResourceUpdate();
    EXPECT_FALSE(engine->captureM5VoiceProfiles(initial));
    engine->finishM5ResourceUpdate(true, false);
    const auto coherent = engine->m5ProjectContext().value();
    ASSERT_TRUE(engine->captureM5VoiceProfiles(coherent));
    auto request = authoredRequest(coherent, 0.625F);
    request.enabled = false;
    Engine::M5TimelineUpdate replacement{
        true, 0, {}, "voice-capture-replaced", coherent.sessionGeneration + 1};
    ASSERT_EQ(engine->updateM5Configuration(request, false, &replacement).result,
              ConfigurationResult::Accepted);
    EXPECT_FALSE(engine->captureM5VoiceProfiles(coherent));
    const auto replaced = engine->m5ProjectContext().value();
    ASSERT_TRUE(engine->captureM5VoiceProfiles(replaced));
    engine->shutdownM5Preparation();
    EXPECT_FALSE(engine->captureM5VoiceProfiles(replaced));
    engine->closeM5ProjectContext();
    EXPECT_FALSE(engine->captureM5VoiceProfiles(replaced));
}

TEST_F(AudioEngineM5ProductionParity,
       VoiceCaptureRejectsIncoherentResourcesAndCloseBeforeShutdown) {
    const auto initial = engine->m5ProjectContext().value();
    engine->beginM5ResourceUpdate();
    engine->finishM5ResourceUpdate(false, false);
    EXPECT_FALSE(engine->captureM5VoiceProfiles(initial));
    EXPECT_FALSE(engine->m5ProjectContext());
    engine->closeM5ProjectContext();
    EXPECT_FALSE(engine->captureM5VoiceProfiles(initial));
}

TEST_F(AudioEngineM5ProductionParity, VoiceCaptureRejectsClosedCoherentProjectBeforeShutdown) {
    const auto context = engine->m5ProjectContext().value();
    ASSERT_TRUE(engine->captureM5VoiceProfiles(context));
    engine->closeM5ProjectContext();
    EXPECT_FALSE(engine->captureM5VoiceProfiles(context));
}

TEST_F(AudioEngineM5ProductionParity, AuthoredConfigurationRejectsWithoutLosingReadyOrExport) {
    const auto context = engine->m5ProjectContext().value();
    auto request = authoredRequest(context, 0.625F);
    constexpr std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    constexpr std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8F, .3F, -12, 0};
    request.intensity = 1.5F;
    request.bypass = false;
    request.style = Engine::M4StyleRequest{band, {}, reverb, true, false, 1, false};
    const auto ack = engine->updateM5Configuration(request);
    ASSERT_EQ(ack.result, ConfigurationResult::Accepted);
    EXPECT_EQ(ack.expectedSettingsRevision, context.settingsRevision);
    EXPECT_EQ(ack.acceptedSettingsRevision, context.settingsRevision + 1);
    EXPECT_EQ(engine->styleIntensity(), 1.5F);
    const auto committed = engine->m5ProjectContext().value();
    ASSERT_NO_FATAL_FAILURE(prepareAuthored(committed, directory.path() / "m5"));
    const auto pinned = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(pinned);
    EXPECT_EQ(pinned->identity.settingsRevision, ack.configurationIdentity);

    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::Stale);
    request.expectedSettingsRevision = committed.settingsRevision;
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    auto invalid = request;
    invalid.glue.mix = 0.5;
    invalid.intensity = 0.5F;
    invalid.style->reverb = {};
    EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
    const auto ready = engine->m5PreparationStatus();
    ASSERT_EQ(ready.state, State::Ready);
    EXPECT_EQ(engine->updateM5Configuration(invalid, true).result, ConfigurationResult::Invalid);
    auto preview = request;
    preview.intensity = 0.75F;
    EXPECT_EQ(engine->updateM5Configuration(preview, true).result, ConfigurationResult::Validated);
    const auto afterPreview = engine->m5PreparationStatus();
    EXPECT_EQ(afterPreview.state, State::Ready);
    EXPECT_EQ(afterPreview.preparationGeneration, ready.preparationGeneration);
    EXPECT_EQ(afterPreview.requestedIdentity, ready.requestedIdentity);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, committed.settingsRevision);
    EXPECT_EQ(engine->styleIntensity(), 1.5F);
    // Preview neither authorizes a superseded handoff nor admits a candidate
    // whose prepared lanes fail validation after the preview.
    for (const auto project : {"replacement", ""}) {
        const bool replacing = *project != '\0';
        Engine::M5TimelineUpdate lanes{
            true, 1, {}, project, replacing ? committed.sessionGeneration + 1 : 0};
        EXPECT_EQ(engine->updateM5Configuration(preview, true, &lanes).result,
                  ConfigurationResult::Validated);
        auto stale = preview;
        --stale.sourceRevision;
        EXPECT_EQ(engine->updateM5Configuration(stale, false, &lanes).result,
                  ConfigurationResult::Stale);
        const Engine::PreparedLaneClip unavailable{0, 1, 0, 0, 8, {}};
        lanes.clips = {&unavailable, 1};
        EXPECT_EQ(engine->updateM5Configuration(preview, false, &lanes).result,
                  ConfigurationResult::Invalid);
        EXPECT_EQ(engine->m5ProjectContext()->projectId, committed.projectId);
        EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, committed.sourceRevision);
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, committed.settingsRevision);
        EXPECT_EQ(engine->m5PreparationStatus().preparationGeneration, ready.preparationGeneration);
        EXPECT_EQ(engine->m5PreparationStatus().requestedIdentity, ready.requestedIdentity);
        const auto afterRejection = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(afterRejection);
        EXPECT_EQ(afterRejection->bass, pinned->bass);
        EXPECT_EQ(afterRejection->configurationIdentity, pinned->configurationIdentity);
    }
    invalid.style = request.style;
    invalid.glue.oversampling = 1;
    EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Invalid);
    ++invalid.wireVersion;
    EXPECT_EQ(engine->updateM5Configuration(invalid).result,
              ConfigurationResult::UnsupportedVersion);
    invalid.wireVersion = request.wireVersion;
    invalid.glue.oversampling = 2;
    ASSERT_TRUE(startAt());
    const auto output = Streams::output;
    EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Busy);
    EXPECT_EQ(engine->updateM5Configuration(request).result, ConfigurationResult::NoOp);
    EXPECT_EQ(Streams::output, output);
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_EQ(engine->styleIntensity(), 1.5F);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, committed.settingsRevision);
    const auto active = engine->m5PreparationStatus().active;
    ASSERT_TRUE(active);
    EXPECT_EQ(active->identity, pinned->identity);
    engine->stopTransport();

    invalid.keysTailEnabled = false;
    const auto next = engine->updateM5Configuration(invalid);
    ASSERT_EQ(next.result, ConfigurationResult::Accepted);
    EXPECT_EQ(next.acceptedSettingsRevision, committed.settingsRevision + 1);
    const auto newContext = engine->m5ProjectContext().value();
    const auto blocked = directory.path() / "blocked";
    std::ofstream(blocked) << "not a directory";
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    ASSERT_EQ(engine->submitCurrentM5Preparation(newContext.projectId, newContext.sessionGeneration,
                                                 streams & ~dsp::m5::M5KeysWetStream, std::nullopt,
                                                 blocked, &newContext),
              Result::ResourceLimited);
    EXPECT_EQ(engine->advanceM5Preparation().state, State::ResourceLimited);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, next.acceptedSettingsRevision);
    EXPECT_EQ(engine->styleIntensity(), 0.5F);
    EXPECT_EQ(engine->updateM5Configuration(invalid).result, ConfigurationResult::Stale);

    invalid.expectedSettingsRevision = newContext.settingsRevision;
    const auto payload =
        std::make_shared<const Engine::ClipPayload>(std::vector<float>(16), 48000, 2, 8);
    const Engine::PreparedLaneClip clip{0, 1, 0, 0, 8, payload};
    Engine::M5TimelineUpdate replacement{
        true, 1, {&clip, 1}, "replacement", newContext.sessionGeneration + 1};
    EXPECT_EQ(engine->updateM5Configuration(invalid, false, &replacement).result,
              ConfigurationResult::Accepted);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    const auto replacementContext = engine->m5ProjectContext();
    ASSERT_TRUE(replacementContext);
    EXPECT_EQ(replacementContext->projectId, "replacement");
    EXPECT_EQ(replacementContext->sessionGeneration, newContext.sessionGeneration + 1);
    EXPECT_GT(replacementContext->sourceRevision, newContext.sourceRevision);
    EXPECT_FALSE(engine->captureM5ExportSnapshot());
    EXPECT_EQ(pinned->config.glue.mix, 0.625);
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*pinned, offline));
}

TEST_F(AudioEngineM5ProductionParity, IndependentlyExcitedHarmonicReturn) {
    using namespace dsp::m5;
    constexpr std::int64_t driveEnd = 12288;
    for (const auto track : {1u, 2u}) {
        // Keys supply A4 to harmonic analysis; a separate vocal track drives
        // its E5 mode after the analysis has acquired the note.
        const auto hz = track == 2 ? 440.0 : 440.0 * std::exp2(7.0 / 12.0);
        std::vector<float> pcm(2 * frames);
        for (std::int64_t frame = 0; frame < driveEnd; ++frame) {
            const auto sample =
                static_cast<float>(0.20 * std::sin(6.283185307179586 * hz * frame / 48000.0));
            pcm[2 * frame] = pcm[2 * frame + 1] = sample;
        }
        dsp::WavWriter writer;
        ASSERT_TRUE(writer.open(tracks[track].wavPath, 48000, 2, dsp::WavFormat::Float32));
        ASSERT_TRUE(writer.writeFrames(pcm.data(), frames));
        ASSERT_TRUE(writer.close());
        ASSERT_TRUE(engine->removeTrackClip(track, track + 11));
        auto payload = std::make_shared<const Payload>(std::move(pcm), 48000, 2, frames);
        ASSERT_TRUE(engine->addPreparedClip(track, track + 11, payload, firstSample, 0, frames));
    }

    constexpr std::int64_t noteAcquired = 9216;
    const std::array offsets{std::int64_t{0}, noteAcquired + 37};
    std::array<std::vector<float>, offsets.size()> disabledLive, disabledExport;
    for (const bool enabled : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(prepareFull(true, enabled, false));
        const auto snapshot = engine->captureM5ExportSnapshot();
        ASSERT_TRUE(snapshot && snapshot->harmonic);
        HarmonicContextFrame context{};
        constexpr auto acquiredFrame =
            (noteAcquired - HarmonicContextTimeline::kWindow) / HarmonicContextTimeline::kHop;
        ASSERT_EQ(snapshot->harmonic->read(acquiredFrame, snapshot->identity.harmonic, &context),
                  M5ReadStatus::Ready);
        ASSERT_TRUE(context.validFlags & HarmonicContextFrame::ValidActiveNotes);
        ASSERT_LE(context.activeNoteCount, context.activeNotes.size());
        ASSERT_TRUE(std::any_of(
            context.activeNotes.begin(), context.activeNotes.begin() + context.activeNoteCount,
            [](const auto &note) { return note.midiNote == 69 && note.confidence > 0.0F; }));
        for (std::size_t run = 0; run < offsets.size(); ++run) {
            const auto offset = offsets[run];
            const auto start = firstSample + offset;
            ASSERT_TRUE(startAt(start));
            const auto latency = engine->m5PreparationStatus().declaredLatencySamples;
            auto live = liveAudio(frames - offset, 128, PathStatus::Ready);
            std::vector<float> offline;
            ASSERT_NO_FATAL_FAILURE(exportAudio(start, 257, &*snapshot, offline));
            const std::string label = run == 0 ? "resonator_full" : "resonator_seek";
            ASSERT_NO_FATAL_FAILURE(compare(label + (enabled ? "_on" : "_off"), live, offline,
                                            start, 128, 257, latency, false));
            engine->stopTransport();

            if (!enabled) {
                disabledLive[run] = std::move(live);
                disabledExport[run] = std::move(offline);
                continue;
            }
            ASSERT_EQ(live.size(), disabledLive[run].size());
            ASSERT_EQ(offline.size(), disabledExport[run].size());
            float liveDelta = 0.0F, exportDelta = 0.0F;
            for (auto i = 2 * (std::max(noteAcquired, offset) - offset);
                 i < 2 * (driveEnd - offset); ++i) {
                liveDelta = std::max(liveDelta, std::abs(live[i] - disabledLive[run][i]));
                exportDelta = std::max(exportDelta, std::abs(offline[i] - disabledExport[run][i]));
            }
            RecordProperty(label + "_live_peak_delta", testing::PrintToString(liveDelta));
            RecordProperty(label + "_export_peak_delta", testing::PrintToString(exportDelta));
            EXPECT_GT(liveDelta, 1e-6F);
            EXPECT_GT(exportDelta, 1e-6F);
        }
    }
}

TEST_F(AudioEngineM5ProductionParity, ExportPinReleasesPreparationOnlyDisk) {
    using namespace dsp::m5;
    const auto diskBefore = daw::AudioEngine::m5DiskCacheBytesForTest();
    const auto context = engine->m5ProjectContext().value();
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    const auto root = directory.path() / "m5";
    ASSERT_EQ(engine->submitCurrentM5Preparation(context.projectId, context.sessionGeneration,
                                                 M5PcmStream, 1, root),
              Result::Accepted);
    before.entered.acquire();
    const auto diskDuring = daw::AudioEngine::m5DiskCacheBytesForTest();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    ASSERT_EQ(engine->advanceM5Preparation().state, State::Ready);

    auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot && snapshot->bass);
    EXPECT_FALSE(snapshot->modulation || snapshot->harmonic || snapshot->keysWet);
    const auto diskReady = daw::AudioEngine::m5DiskCacheBytesForTest();
    EXPECT_LT(diskReady, diskDuring);
    EXPECT_EQ(diskReady - diskBefore, static_cast<std::uint64_t>(end) * 2 * sizeof(float) + 192);
    for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            EXPECT_EQ(entry.path().filename(), "bass.pcm");
        }
    }
    engine.reset();
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), diskReady);
    snapshot.reset();
    EXPECT_EQ(daw::AudioEngine::m5DiskCacheBytesForTest(), diskBefore);
    RecordProperty("preparing_disk_reserved_bytes", std::to_string(diskDuring - diskBefore));
    RecordProperty("pinned_disk_reserved_bytes", std::to_string(diskReady - diskBefore));
}

TEST_F(AudioEngineM5ProductionParity, FullBundleAndNonzeroStoppedSeek) {
    ASSERT_NO_FATAL_FAILURE(prepareFull());
    const auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot);
    const auto generation = snapshot->generation;
    ASSERT_TRUE(snapshot->bass && snapshot->keysWet && snapshot->modulation && snapshot->harmonic);
    RecordProperty("bundle_generation", std::to_string(generation));
    RecordProperty("bundle_request", std::to_string(snapshot->identity.request));
    RecordProperty("required_stream_mask", static_cast<int>(streams));

    ASSERT_TRUE(startAt());
    const auto active = engine->m5PreparationStatus();
    ASSERT_TRUE(active.active);
    EXPECT_EQ(active.active->identity, snapshot->identity);
    EXPECT_EQ(active.active->generation, generation);
    ASSERT_GT(active.declaredLatencySamples, 0);
    const auto live = liveAudio(frames, 128, PathStatus::Ready);
    EXPECT_EQ(engine->m5PreparationStatus().effectiveLatencySamples, active.declaredLatencySamples);
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 128, &*snapshot, offline));
    compare("full_same_partition", live, offline, firstSample, 128, 128,
            active.declaredLatencySamples, true);
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 257, &*snapshot, offline));
    compare("full_other_partition", live, offline, firstSample, 128, 257,
            active.declaredLatencySamples, false);

    // Seek into the prepared Keys decay, after the source has fallen silent.
    // The live streaming state resets, while the prepared wet tail retains its
    // earlier causal excitation and must be addressed in project coordinates.
    constexpr auto seek = firstSample + sendEnd + 512;
    engine->stopTransport();
    ASSERT_TRUE(startAt(seek));
    EXPECT_EQ(engine->playheadFrames(), seek);
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->m5PreparationStatus().active->generation, generation);
    const auto seekLive = liveAudio(end - seek, 113, PathStatus::Ready);
    EXPECT_EQ(engine->playheadFrames(), end);
    ASSERT_NO_FATAL_FAILURE(exportAudio(seek, 257, &*snapshot, offline));
    // The tail has a different level from the driven fixture. Compare the
    // complete range and verify causal energy separately.
    EXPECT_TRUE(std::any_of(seekLive.begin(), seekLive.end(),
                            [](float value) { return std::abs(value) > 1e-6F; }));
    compare("stopped_seek", seekLive, offline, seek, 113, 257, active.declaredLatencySamples,
            false);
    engine->stopTransport();
    ASSERT_TRUE(startAt(seek));
    EXPECT_EQ(liveAudio(end - seek, 113, PathStatus::Ready), seekLive);
    engine->stopTransport();
    ASSERT_NO_FATAL_FAILURE(prepareFull());
    ASSERT_TRUE(startAt(seek));
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_NE(engine->m5PreparationStatus().active->generation, generation);
    EXPECT_EQ(liveAudio(end - seek, 113, PathStatus::Ready), seekLive);
}

TEST_F(AudioEngineM5ProductionParity, StoppedSeekMatchesPreparedDiskPcmAndColdDsp) {
    reverb.enabled = true;
    engine->setMasterReverbParams(reverb);
    ASSERT_NO_FATAL_FAILURE(prepareFull(/*enabled=*/true, /*harmonicReturns=*/false));
    const auto snapshot = engine->captureM5ExportSnapshot();
    ASSERT_TRUE(snapshot);

    // Drive the stateful graph, stop, then seek between control hops after the
    // source tracks fall silent. Only the prepared Bass and Keys streams can
    // contribute in this window with the streaming harmonic returns disabled.
    ASSERT_TRUE(startAt());
    liveAudio(sendEnd, 128, PathStatus::Ready);
    engine->stopTransport();
    constexpr auto seek = firstSample + sendEnd + 613;
    ASSERT_TRUE(startAt(seek));
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->m5PreparationStatus().active->generation, snapshot->generation);
    EXPECT_EQ(engine->playheadFrames(), seek);
    constexpr auto count = end - seek;
    const auto live = liveAudio(count, 113, PathStatus::Ready);
    EXPECT_EQ(engine->playheadFrames(), end);

    using namespace dsp::m5;
    std::vector<float> bass(2 * count), wet(2 * count);
    const auto &preparedBass = snapshot->bass;
    const auto &preparedWet = snapshot->keysWet;
    ASSERT_TRUE(preparedBass);
    ASSERT_TRUE(preparedWet);
    ASSERT_EQ(preparedBass->read(seek, bass, snapshot->identity), M5CacheStatus::Ready);
    ASSERT_EQ(preparedWet->read(seek, wet, snapshot->identity), M5CacheStatus::Ready);
    EXPECT_TRUE(std::any_of(wet.begin(), wet.end(), [](float x) { return std::abs(x) > 1e-6F; }));

    // Spec 021: 12 frames of parallel PDC at 48 kHz, followed by cold Glue
    // and the master limiter. Read disk by absolute sample; do not reuse
    // the engine's resident provider, graph, or the export renderer.
    constexpr std::size_t parallelDelay = 12;
    std::vector<float> left(count), right(count), reference(2 * count);
    for (std::size_t i = 0; i < count - parallelDelay; ++i) {
        left[i + parallelDelay] = bass[2 * i] + wet[2 * i];
        right[i + parallelDelay] = bass[2 * i + 1] + wet[2 * i + 1];
    }
    dsp::m5::Glue glue;
    ASSERT_TRUE(glue.prepare(snapshot->config.glue));
    const auto latency = parallelDelay + glue.latencySamples();
    EXPECT_EQ(latency, 59u);
    EXPECT_EQ(engine->m5PreparationStatus().effectiveLatencySamples, 59);
    glue.process(left.data(), right.data(), left.data(), right.data(), count);
    for (std::size_t i = 0; i < count; ++i) {
        reference[2 * i] = left[i];
        reference[2 * i + 1] = right[i];
    }
    dsp::MasterLimiter coldLimiter;
    coldLimiter.prepare(48000);
    coldLimiter.setParams(limiter);
    coldLimiter.processStereoInPlace(reference.data(), count);
    EXPECT_TRUE(std::all_of(live.begin(), live.begin() + 2 * parallelDelay,
                            [](float x) { return x == 0.0F; }));
    compare("stopped_seek_disk_oracle", live, reference, seek, 113, count, latency, false, false);
}

TEST_F(AudioEngineM5ProductionParity, DisabledAndCacheFailureMatchCompleteM4) {
    reverb.enabled = true;
    const auto oldStyle = engine->exportStyle();
    engine->setMasterReverbParams(reverb);
    const auto committedStyle = engine->exportStyle();
    EXPECT_NE(committedStyle.configurationIdentity, oldStyle.configurationIdentity);
    EXPECT_EQ(engine->exportStyle().configurationIdentity, committedStyle.configurationIdentity);
    EXPECT_FALSE(oldStyle.snapshot.masterReverb.enabled);
    EXPECT_TRUE(committedStyle.snapshot.masterReverb.enabled);
    constexpr auto clipFrames = 3072;
    constexpr auto resumeSample = firstSample + clipFrames + 512;
    std::vector<dsp::MixdownTrackSpec> clips;
    ASSERT_NO_FATAL_FAILURE(loadGappedVocal(clipFrames, resumeSample, clips));
    ASSERT_NO_FATAL_FAILURE(prepareFull(false));
    std::vector<float> offline;
    ASSERT_NO_FATAL_FAILURE(exportAudio(firstSample, 128, nullptr, offline, end, clips));
    ASSERT_GT(offline.size(), 2u * frames);
    ASSERT_TRUE(startAt());
    EXPECT_EQ(engine->m5PreparationStatus().selection, PathStatus::Disabled);
    compare("disabled_with_reverb_tail", liveAudio(offline.size() / 2, 128, std::nullopt), offline,
            firstSample, 128, 128, 0, true);
    engine->stopTransport();

    ASSERT_NO_FATAL_FAILURE(prepareFull());
    std::filesystem::path wet;
    for (const auto &file :
         std::filesystem::recursive_directory_iterator(directory.path() / "m5")) {
        if (file.path().filename() == "keys-wet.pcm")
            wet = file.path();
    }
    ASSERT_FALSE(wet.empty());
    auto backup = wet;
    backup += ".saved";
    std::filesystem::rename(wet, backup);
    for (const auto *failure : {"missing", "truncated", "malformed"}) {
        SCOPED_TRACE(failure);
        ASSERT_TRUE(startAt());
        auto status = engine->m5PreparationStatus();
        EXPECT_EQ(status.selection, PathStatus::Unavailable);
        EXPECT_FALSE(status.active);
        EXPECT_EQ(status.effectiveLatencySamples, 0);
        compare(std::string("fallback_") + failure,
                liveAudio(offline.size() / 2, 128, std::nullopt), offline, firstSample, 128, 128, 0,
                true);
        std::filesystem::copy_file(backup, wet, std::filesystem::copy_options::overwrite_existing);
        engine->advanceM5Preparation();
        EXPECT_FALSE(engine->m5PreparationStatus().active);
        engine->stopTransport();
        if (std::string_view(failure) == "missing") {
            std::filesystem::resize_file(wet, std::filesystem::file_size(wet) - 1);
        } else if (std::string_view(failure) == "truncated") {
            std::fstream(wet, std::ios::binary | std::ios::in | std::ios::out).put('X');
        }
    }
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_NE(liveAudio(128, 128, PathStatus::Ready),
              std::vector<float>(offline.begin(), offline.begin() + 256));
}

TEST_F(AudioEngineM5StoppedBoundary, ReadyInvalidatedBeforeStartCannotBecomeActive) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_TRUE(prepare());
    ASSERT_TRUE(engine->m5PreparationStatus().ready);
    engine->setTrackMixParams(0, 0.75F, 0.0F, false, false);
    ASSERT_TRUE(startAt());
    const auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.state, State::Stale);
    EXPECT_EQ(status.selection, PathStatus::Stale);
    EXPECT_FALSE(status.ready);
    EXPECT_FALSE(status.active);
    EXPECT_FALSE(status.lastTransition);
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_EQ(Streams::outputOpenAttempts, 1U);
}

TEST_F(AudioEngineM5StoppedBoundary, CommitSerializesWithACompetingSettingsEdit) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepare());
    const auto context = engine->m5ProjectContext().value();
    engine->setPlayheadFrames(firstSample);
    daw::test::beforeM5ActivationCommit = pausePublication;
    daw::test::afterTransportStartOperation = pausePublication;
    bool started = false;
    std::thread starter([&] { started = engine->startTransport(); });
    publication.entered.acquire();
    EXPECT_TRUE(engine->m5PreparationStatus().ready);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(Streams::output->started);
    // Hold Play at the operation boundary until the entire settings edit finishes.
    // This catches an intent whose lifetime extends beyond the operation locks.
    publication.resume.release();
    publication.entered.acquire();
    EXPECT_TRUE(engine->m5PreparationStatus().active);
    engine->setTrackMixParams(0, 0.75F, 0.0F, false, false);
    publication.resume.release();
    starter.join();
    daw::test::beforeM5ActivationCommit = nullptr;
    daw::test::afterTransportStartOperation = nullptr;
    EXPECT_TRUE(started);
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, context.settingsRevision + 1);
    const auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.state, State::Stale);
    EXPECT_FALSE(status.active);
    EXPECT_EQ(Streams::outputOpenAttempts, 2U);
    ASSERT_TRUE(status.lastTransition);
    EXPECT_EQ(status.lastTransition->result, daw::AudioEngine::M5TransitionResult::RestartedM4);
    EXPECT_EQ(status.lastTransition->projectSample, firstSample);
    engine->stopTransport();
    ASSERT_TRUE(startAt());
    EXPECT_FALSE(engine->m5PreparationStatus().active);
}

TEST_F(AudioEngineM5StoppedBoundary, PendingBundleCannotActivate) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    EXPECT_TRUE(startAt());
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Rendering);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Ready);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
}

TEST_F(AudioEngineM5StoppedBoundary, ResourceLimitKeepsM4) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    dsp::m5::M5RenderBudget tight;
    tight.workerTemp = 1;
    ASSERT_TRUE(prepare(dsp::m5::M5PcmStream, tight));
    ASSERT_TRUE(startAt());
    const auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.state, State::ResourceLimited);
    EXPECT_EQ(status.selection, PathStatus::Unavailable);
    EXPECT_FALSE(status.active);
    EXPECT_NEAR(block().front(), 0.35355339F, 2e-6F);
}

TEST_F(AudioEngineM5StoppedBoundary, IncompatibleOutputRateCannotActivate) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_TRUE(prepare());
    Streams::actualOutputRate = 44100;
    EXPECT_FALSE(startAt());
    const auto status = engine->m5PreparationStatus();
    EXPECT_TRUE(status.ready);
    EXPECT_FALSE(status.active);
    EXPECT_EQ(status.selection, PathStatus::Invalid);
}

TEST_F(AudioEngineM5StoppedBoundary, IncompatibleConfigurationVersionAndRateAreRejected) {
    auto config = configuration();
    EXPECT_FALSE(engine->setM5Configuration(config, version + 1));
    config.sampleRate = 44100;
    EXPECT_FALSE(engine->setM5Configuration(config, version));
    EXPECT_FALSE(engine->m5PreparationStatus().requested);
}

TEST_F(AudioEngineM5StoppedBoundary, IncompatibleAlgorithmCannotBindReady) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(), version));
    ASSERT_TRUE(prepare(dsp::m5::M5PcmStream, {}, version + 1));
    ASSERT_TRUE(startAt());
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_TRUE(engine->m5PreparationStatus().ready);
    EXPECT_EQ(engine->m5PreparationStatus().selection, PathStatus::Invalid);
}

TEST_F(AudioEngineM5StoppedBoundary, InvalidDspConfigurationRollsBackWithoutPartialActive) {
    auto config = configuration(true);
    config.glue.oversampling = 3;
    ASSERT_TRUE(engine->setM5Configuration(config, version));
    ASSERT_TRUE(prepare());
    ASSERT_TRUE(startAt());
    const auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.selection, PathStatus::Invalid);
    EXPECT_EQ(status.state, State::Ready);
    EXPECT_FALSE(status.active);
    EXPECT_NEAR(block().front(), 0.35355339F, 2e-6F);
}

TEST_F(AudioEngineM5StoppedBoundary, FailedDeviceStartReturnsBundleToReady) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepare());
    Streams::failOutputStart = true;
    EXPECT_FALSE(startAt());
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_TRUE(engine->m5PreparationStatus().ready);
    Streams::failOutputStart = false;
    ASSERT_TRUE(startAt());
    EXPECT_TRUE(engine->m5PreparationStatus().active);
}

TEST_F(AudioEngineM5StoppedBoundary, BlockOutsidePreparedRangeUsesFullM4AndZeroEffectiveLatency) {
    ASSERT_TRUE(startAt(11));
    const auto expected = block();
    engine->stopTransport();
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepare());
    ASSERT_TRUE(startAt(11));
    EXPECT_EQ(block(), expected);
    const auto status = engine->m5PreparationStatus();
    EXPECT_TRUE(status.active);
    EXPECT_EQ(status.blockResult, PathStatus::Missing);
    EXPECT_GT(status.declaredLatencySamples, 0);
    EXPECT_EQ(status.effectiveLatencySamples, 0);
}

TEST_F(AudioEngineM5StoppedBoundary, CallbackDoesNotAllocateOrFreeCppObjects) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    Block pcm{};
    const auto stream = Streams::output;
    const auto counts = dsp::test::measureCppAllocations([&] {
        // Exercise the stream-owned production callback without fake device locking.
        stream->callback->onAudioReady(stream.get(), pcm.data(), 64);
        stream->callback->onAudioReady(stream.get(), pcm.data(), 64);
    });
    EXPECT_EQ(counts[0], 0U);
    EXPECT_EQ(counts[1], 0U);
}

TEST_F(AudioEngineM5StoppedBoundary, InFlightCallbackPinsActiveBundleEvenWhenCloseReturns) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto stream = Streams::output;
    const auto cache = directory.path() / "m5";
    ASSERT_FALSE(std::filesystem::is_empty(cache));
    stream->serializeOutputStop = false;
    daw::test::beforeM5PcmRead = pauseTelemetry;
    std::counting_semaphore<> outcome(0);
    static std::counting_semaphore<> *event = nullptr;
    event = &outcome;
    daw::test::outputWaitingForReaders = [] { event->release(); };
    std::atomic_bool invalidated{false};
    Block running{};
    std::thread callback([&] { stream->process(running.data(), 64); });
    telemetryEntered.acquire();
    std::thread editor([&] {
        engine->clearTrackClips(0);
        engine->advanceM5Preparation();
        invalidated.store(true);
        outcome.release();
    });
    outcome.acquire(); // Either the reader barrier was observed or invalidation escaped it.
    EXPECT_FALSE(invalidated.load());
    EXPECT_FALSE(stream->started);
    EXPECT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(std::filesystem::is_empty(cache));
    Block late;
    late.fill(1);
    EXPECT_EQ(stream->callback->onAudioReady(stream.get(), late.data(), 64),
              oboe::DataCallbackResult::Stop);
    EXPECT_EQ(late, Block{});
    resumeTelemetry.release();
    callback.join();
    editor.join();
    event = nullptr;
    daw::test::outputWaitingForReaders = nullptr;
    daw::test::beforeM5PcmRead = nullptr;
    EXPECT_TRUE(invalidated.load());
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_TRUE(std::filesystem::is_empty(cache));
    EXPECT_TRUE(std::ranges::any_of(running, [](float sample) { return sample != 0.0F; }));
}

enum class ActiveM5Edit {
    Disable,
    Geometry,
    Gain,
    Role,
    BeginUpdate,
    ReplaceProject,
    CloseProject,
    Cancel,
    Shutdown,
    ReplaceRequest,
    SourcePcm,
    Tempo
};

class AudioEngineM5ActiveInvalidation : public AudioEngineM5StoppedBoundary,
                                        public testing::WithParamInterface<ActiveM5Edit> {};

TEST_P(AudioEngineM5ActiveInvalidation, DetachesBeforePublishingChangeAndNeverHotReplaces) {
    ASSERT_NO_FATAL_FAILURE(startActive(true));
    const auto stream = Streams::output;
    const auto original = engine->m5PreparationStatus().active->identity;
    switch (GetParam()) {
    case ActiveM5Edit::Disable:
        EXPECT_TRUE(engine->setM5Configuration({}, version));
        break;
    case ActiveM5Edit::Geometry:
        EXPECT_TRUE(engine->updateTrackClip(0, 1, 11, 0, 63));
        break;
    case ActiveM5Edit::SourcePcm:
        EXPECT_TRUE(engine->addPreparedClip(
            0, 1, std::make_shared<const Payload>(std::vector<float>(128, 0.5F), 48000, 2, 64),
            firstSample, 0, 64));
        break;
    case ActiveM5Edit::Tempo:
        engine->setBpm(99);
        break;
    case ActiveM5Edit::Gain:
        engine->setTrackMixParams(0, 0.5F, 0, false, false);
        break;
    case ActiveM5Edit::Role:
        engine->setTrackRole(0, dsp::TrackRole::Other);
        break;
    case ActiveM5Edit::BeginUpdate:
        engine->beginM5ResourceUpdate();
        break;
    case ActiveM5Edit::ReplaceProject:
        EXPECT_TRUE(commitM5Project(*engine, "B", kProjectGeneration + 1));
        break;
    case ActiveM5Edit::CloseProject:
        engine->closeM5ProjectContext();
        break;
    case ActiveM5Edit::Cancel:
        EXPECT_TRUE(engine->cancelM5Preparation());
        break;
    case ActiveM5Edit::Shutdown:
        engine->shutdownM5Preparation();
        break;
    case ActiveM5Edit::ReplaceRequest:
        // This case changes the covered range. Equivalent regeneration has its own witness.
        ASSERT_EQ(submit(), Result::Accepted);
        before.entered.acquire();
        before.resume.release();
        ASSERT_TRUE(stopped(captures.back()));
        engine->advanceM5Preparation();
        ASSERT_TRUE(engine->m5PreparationStatus().ready);
        EXPECT_NE(engine->m5PreparationStatus().ready->identity, original);
        break;
    }
    const bool restarts = GetParam() == ActiveM5Edit::Gain;
    EXPECT_EQ(engine->isTransportActive(), restarts);
    EXPECT_EQ(Streams::outputOpenAttempts, restarts ? 2u : 1u);
    const auto outcome = engine->m5PreparationStatus().lastTransition;
    ASSERT_TRUE(outcome);
    using TransitionResult = daw::AudioEngine::M5TransitionResult;
    EXPECT_EQ(outcome->result,
              restarts ? TransitionResult::RestartedM4 : TransitionResult::RestartProhibited);
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    EXPECT_FALSE(engine->m5PreparationStatus().blockResult);
    EXPECT_EQ(engine->m5PreparationStatus().effectiveLatencySamples, 0);
    EXPECT_FALSE(stream->started);
    ASSERT_TRUE(startAt());
    EXPECT_EQ(engine->m5PreparationStatus().active.has_value(),
              GetParam() == ActiveM5Edit::ReplaceRequest);
}

std::string activeM5EditName(const testing::TestParamInfo<ActiveM5Edit> &info) {
    constexpr std::array names{"Disable",     "Geometry",       "Gain",         "Role",
                               "BeginUpdate", "ReplaceProject", "CloseProject", "Cancel",
                               "Shutdown",    "ReplaceRequest", "SourcePcm",    "Tempo"};
    return names[static_cast<std::size_t>(info.param)];
}

INSTANTIATE_TEST_SUITE_P(Active, AudioEngineM5ActiveInvalidation,
                         testing::Values(ActiveM5Edit::Disable, ActiveM5Edit::Geometry,
                                         ActiveM5Edit::Gain, ActiveM5Edit::Role,
                                         ActiveM5Edit::BeginUpdate, ActiveM5Edit::ReplaceProject,
                                         ActiveM5Edit::CloseProject, ActiveM5Edit::Cancel,
                                         ActiveM5Edit::Shutdown, ActiveM5Edit::ReplaceRequest,
                                         ActiveM5Edit::SourcePcm, ActiveM5Edit::Tempo),
                         activeM5EditName);

TEST_F(AudioEngineM5Transition, PlaybackOnlyAllowlistUsesTheSameBoundary) {
    const struct {
        const char *name;
        std::function<void(bool)> apply;
        bool sourceRevision;
    } edits[]{
        {"Gain",
         [&](bool changed) { engine->setTrackMixParams(0, changed ? 0.5F : 1, 0, false, false); },
         false},
        {"Pan",
         [&](bool changed) { engine->setTrackMixParams(0, 1, changed ? -0.5F : 0, false, false); },
         false},
        {"Mute", [&](bool changed) { engine->setTrackMixParams(0, 1, 0, changed, false); }, true},
        {"Solo", [&](bool changed) { engine->setTrackMixParams(0, 1, 0, false, changed); }, true},
        {"EQ",
         [&](bool changed) {
             engine->setTrackEqParams(0, {.enabled = changed, .lowGainDb = changed ? 3.0F : 0});
         },
         false},
        {"Style preset",
         [&](bool changed) {
             constexpr std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
             constexpr std::array<float, 11> reverb{500, 6000, 25,  -20, 3, 5,
                                                    150, 1.8F, .3F, -12, 0};
             const auto values =
                 changed ? std::span<const float>{reverb} : std::span<const float>{};
             EXPECT_EQ(engine->applyStylePreset(band, {}, values, true, false, 1, false), changed);
         },
         false},
        {"Style intensity", [&](bool changed) { engine->setStyleIntensity(changed ? 1.5F : 1); },
         false},
        {"Style bypass", [&](bool changed) { engine->setStyleBypass(changed); }, false},
    };
    for (const auto &edit : edits) {
        SCOPED_TRACE(edit.name);
        edit.apply(false);
        ASSERT_NO_FATAL_FAILURE(startActive());
        const auto previous = Streams::output;
        const auto attempts = Streams::outputOpenAttempts;
        const auto before = *engine->m5ProjectContext();
        const auto identity = engine->m5PreparationStatus().active->identity;
        edit.apply(false);
        ASSERT_TRUE(engine->m5PreparationStatus().active);
        EXPECT_EQ(engine->m5PreparationStatus().active->identity, identity);
        EXPECT_TRUE(previous->started);
        EXPECT_EQ(Streams::output, previous);
        EXPECT_EQ(Streams::outputOpenAttempts, attempts);
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, before.settingsRevision);
        EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, before.sourceRevision);

        edit.apply(true);
        EXPECT_EQ(engine->m5ProjectContext()->sourceRevision,
                  before.sourceRevision + (edit.sourceRevision ? 1 : 0));
        EXPECT_EQ(engine->m5ProjectContext()->settingsRevision,
                  before.settingsRevision + (edit.sourceRevision ? 0 : 1));
        EXPECT_TRUE(engine->isTransportActive());
        EXPECT_TRUE(engine->isPlaybackActive());
        EXPECT_FALSE(previous->started);
        EXPECT_EQ(Streams::outputOpenAttempts, attempts + 1);
        EXPECT_EQ(Streams::output->starts, 1);
        EXPECT_EQ(engine->m5PreparationStatus().selection, PathStatus::Stale);
        expectTransition(TransitionResult::RestartedM4, firstSample);
        engine->stopTransport();
        edit.apply(false);
    }
}

TEST_F(AudioEngineM5Transition, InvalidTrackOperationsAndMasterGainPreserveActiveM5) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto before = *engine->m5ProjectContext();
    const auto identity = engine->m5PreparationStatus().active->identity;
    const auto stream = Streams::output;
    engine->setTrackMixParams(-1, 0.5F, 0, true, true);
    engine->setTrackEqParams(-1, {.enabled = true});
    engine->setTrackReverbSend(-1, 0.5F);
    engine->setStyleIntensity(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FALSE(engine->setM5Configuration(configuration(), version + 1));
    engine->setMasterGain(0.5F);
    engine->setMasterGainDb(-6.0F);
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.active);
    EXPECT_EQ(status.active->identity, identity);
    EXPECT_FALSE(status.lastTransition);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, before.settingsRevision);
    EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, before.sourceRevision);
    EXPECT_EQ(Streams::output, stream);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_EQ(stream->starts, 1);
    EXPECT_TRUE(engine->isPlaybackActive());
}

TEST_F(AudioEngineM5Transition, RetiredTrackReactivationAndM5TopologyChangesStayStopped) {
    constexpr int retiredTrack = 2;
    engine->retireTrack(retiredTrack);
    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto before = *engine->m5ProjectContext();
    engine->setTrackMixParams(retiredTrack, 0.5F, 0, false, false);
    EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, before.sourceRevision + 1);
    EXPECT_EQ(Streams::outputOpenAttempts, 1u);
    EXPECT_FALSE(engine->isTransportActive());
    expectTransition(TransitionResult::RestartProhibited, firstSample);

    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto attempts = Streams::outputOpenAttempts;
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    EXPECT_EQ(Streams::outputOpenAttempts, attempts);
    EXPECT_FALSE(engine->isTransportActive());
    EXPECT_EQ(engine->m5PreparationStatus().selection, PathStatus::Missing);
    expectTransition(TransitionResult::RestartProhibited, firstSample);
}

// D1 witness and the seek functional witness family (W02-W06). The fixture keeps the
// accepted D1 scenario: a running seek must reset the DSP at the consumed target before
// the first block at that coordinate is processed. The vulnerable publication/consumption
// ordering is forced by consuming the published seek inside setPlayheadFrames, before
// the command returns.
class AudioEngineM5Seek : public AudioEngineM5Transition {
  protected:
    using Block = std::array<float, 128>;

    struct ReferenceBlocks {
        Block first{};
        Block second{};
    };

    struct Comparison {
        float peak = 0.0F;
        float referencePeak = 0.0F;
        float maxAbs = 0.0F;
        std::size_t nonFinite = 0;
    };

    static constexpr std::int64_t clipFrames = 512;
    static constexpr std::int64_t seekTarget = 100;
    static constexpr std::int32_t blockFrames = 64;

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(AudioEngineM5Transition::SetUp());
        seekTest = this;
        // Position-dependent PCM with strong sample-to-sample contrast: a stale
        // delay/oversampler history is then clearly distinguishable from a fresh one.
        std::vector<float> pcm(2 * static_cast<std::size_t>(clipFrames));
        for (std::int64_t frame = 0; frame < clipFrames; ++frame) {
            const float value = (frame % 4 < 2) ? 0.55F : -0.45F;
            const float tilt = static_cast<float>(frame) / 1024.0F;
            const auto index = static_cast<std::size_t>(frame) * 2;
            pcm[index] = value + tilt;
            pcm[index + 1] = value - tilt;
        }
        const auto payload = std::make_shared<const Payload>(std::move(pcm), 48000, 2, clipFrames);
        source = payload;
        for (int track = 0; track < 2; ++track)
            ASSERT_TRUE(
                engine->addPreparedClip(track, track + 1, payload, clipStart, 0, clipFrames));
    }

    void TearDown() override {
        daw::test::afterRunningSeekPublication = nullptr;
        daw::test::beforeM5PcmRead = nullptr;
        seekTest = nullptr;
        AudioEngineM5Transition::TearDown();
    }

    bool prepareRange(daw::AudioEngine &subject, const std::filesystem::path &cacheRoot,
                      std::int64_t start, std::int64_t end) {
        auto id = snapshotIdentity(subject);
        id.algorithm = 1;
        id.cacheFormat = 1;
        id.startSample = start;
        id.endSample = end;
        const auto context = subject.m5ProjectContext().value();
        const auto result = subject.submitM5Preparation(
            id, context.projectId, context.sessionGeneration, context.engineEpoch,
            dsp::m5::M5PcmStream, 1, cacheRoot, {});
        EXPECT_EQ(result, Result::Accepted);
        if (result != Result::Accepted)
            return false;
        before.entered.acquire();
        before.resume.release();
        const auto capture = captures.back();
        if (!subject.waitForM5WorkerStoppedForTest(capture.identity, capture.generation))
            return false;
        const auto published = subject.advanceM5Preparation();
        EXPECT_TRUE(published.ready);
        return published.ready.has_value();
    }

    // Prepares a resident M5 graph that covers the whole witness window for any engine.
    bool prepareWindow(daw::AudioEngine &subject, const std::filesystem::path &cacheRoot) {
        return prepareRange(subject, cacheRoot, clipStart, clipStart + clipFrames);
    }

    std::optional<Block> buildM4Reference(std::int64_t target) {
        const auto mainOutput = Streams::output;
        auto reference = std::make_unique<daw::AudioEngine>();
        const auto pcm = source.lock();
        if (!pcm)
            return std::nullopt;
        reference->setTrackRole(0, dsp::TrackRole::Bass);
        reference->setTrackRole(1, dsp::TrackRole::Vocal);
        if (!reference->addPreparedClip(0, 1, pcm, clipStart, 0, clipFrames) ||
            !reference->addPreparedClip(1, 2, pcm, clipStart, 0, clipFrames))
            return std::nullopt;
        reference->setPlayheadFrames(target);
        if (!reference->startTransport())
            return std::nullopt;
        Block result{};
        Streams::output->process(result.data(), blockFrames);
        reference->stopTransport();
        reference.reset();
        Streams::output = mainOutput;
        return result;
    }

    // Builds an independent fresh graph at the same coordinate and renders two blocks.
    // The reference never runs the running-seek path, so it cannot share the D1 defect.
    std::optional<ReferenceBlocks> buildReference(std::int64_t target) {
        const auto mainOutput = Streams::output;
        auto reference = std::make_unique<daw::AudioEngine>();
        const auto pcm = source.lock();
        if (!pcm)
            return std::nullopt;
        reference->setTrackRole(0, dsp::TrackRole::Bass);
        reference->setTrackRole(1, dsp::TrackRole::Vocal);
        if (!reference->addPreparedClip(0, 1, pcm, clipStart, 0, clipFrames) ||
            !reference->addPreparedClip(1, 2, pcm, clipStart, 0, clipFrames) ||
            !commitM5Project(*reference) ||
            !reference->setM5Configuration(configuration(true), version) ||
            !prepareWindow(*reference,
                           directory.path() / ("m5-reference-" + std::to_string(referenceIndex++))))
            return std::nullopt;
        reference->setPlayheadFrames(target); // stopped: establishes a fresh coordinate
        if (!reference->startTransport() || !reference->m5PreparationStatus().active)
            return std::nullopt;
        ReferenceBlocks blocks;
        Streams::output->process(blocks.first.data(), blockFrames);
        Streams::output->process(blocks.second.data(), blockFrames);
        reference->stopTransport();
        reference.reset();
        Streams::output = mainOutput;
        return blocks;
    }

    // Shared numerical comparison: finiteness, non-vacuity and the 2e-6 tolerance.
    Comparison compareBlocks(const Block &actual, const Block &expected, const char *label,
                             std::int64_t latency) {
        Comparison result;
        for (std::size_t i = 0; i < 2 * static_cast<std::size_t>(blockFrames); ++i) {
            if (!std::isfinite(actual[i]) || !std::isfinite(expected[i]))
                ++result.nonFinite;
            result.peak = std::max(result.peak, std::abs(actual[i]));
            result.referencePeak = std::max(result.referencePeak, std::abs(expected[i]));
            result.maxAbs = std::max(result.maxAbs, std::abs(actual[i] - expected[i]));
        }
        std::cout << "D1 seek witness: " << label << " peak=" << result.peak
                  << " referencePeak=" << result.referencePeak << " latency=" << latency
                  << " maxAbs=" << result.maxAbs << '\n';
        EXPECT_EQ(result.nonFinite, 0u) << label;
        EXPECT_GT(result.referencePeak, 0.0F) << label;
        EXPECT_LE(result.maxAbs, 2e-6F) << label;
        return result;
    }

    static float peakOf(const Block &block) {
        float peak = 0.0F;
        for (float value : block)
            peak = std::max(peak, std::abs(value));
        return peak;
    }

    static void processPublishedSeekBlock() {
        auto &self = *seekTest;
        self.publishedTarget = self.engine->playheadFrames();
        self.publicationObserved = true;
        if (self.deferSeekConsumption)
            return;
        self.published = self.block(blockFrames);
        self.publishedPlayhead = self.engine->playheadFrames();
    }

    static void countPreparedRead() { ++seekTest->preparedReadCount; }

    static inline AudioEngineM5Seek *seekTest = nullptr;
    Block published{};
    std::int64_t publishedPlayhead = -1;
    std::int64_t publishedTarget = -1;
    bool publicationObserved = false;
    bool deferSeekConsumption = false;
    std::int64_t clipStart = firstSample;
    unsigned referenceIndex = 0;
    std::size_t preparedReadCount = 0;
};

TEST_F(AudioEngineM5Seek, InvalidSeekDoesNotPublishOrInterruptM5History) {
    constexpr auto invalid = std::numeric_limits<std::int64_t>::max();
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    const auto reference = buildReference(firstSample);
    const auto afterSeek = buildReference(seekTarget);
    ASSERT_TRUE(reference);
    ASSERT_TRUE(afterSeek);
    engine->setPlayheadFrames(firstSample);
    engine->setPlayheadFrames(invalid);
    EXPECT_EQ(engine->playheadFrames(), firstSample);
    ASSERT_TRUE(startAt()); // Re-establish the starting point on RED, too.
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    daw::test::beforeM5PcmRead = &AudioEngineM5Seek::countPreparedRead;
    compareBlocks(block(blockFrames), reference->first, "before-invalid-seek", 47);
    ASSERT_EQ(preparedReadCount, 1U);

    deferSeekConsumption = true;
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(invalid);
    EXPECT_FALSE(publicationObserved);
    EXPECT_EQ(engine->playheadFrames(), firstSample + blockFrames);
    EXPECT_EQ(preparedReadCount, 1U);

    Block continued{};
    const auto stream = Streams::output;
    const auto counts = dsp::test::measureCppAllocations(
        [&] { stream->callback->onAudioReady(stream.get(), continued.data(), blockFrames); });
    const auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.blockResult, PathStatus::Ready);
    EXPECT_EQ(status.effectiveLatencySamples, 47);
    EXPECT_EQ(engine->playheadFrames(), firstSample + 2 * blockFrames);
    EXPECT_EQ(preparedReadCount, 2U);
    EXPECT_EQ(counts[0], 0U);
    EXPECT_EQ(counts[1], 0U);
    std::cout << "R1 rejected seek=" << invalid << " position=" << engine->playheadFrames()
              << " reads=" << preparedReadCount
              << " effectiveLatency=" << status.effectiveLatencySamples
              << " allocations=" << counts[0] << " frees=" << counts[1] << '\n';
    compareBlocks(continued, reference->second, "continuation-after-rejected-command",
                  status.effectiveLatencySamples);

    engine->setPlayheadFrames(seekTarget);
    publicationObserved = false;
    engine->setPlayheadFrames(invalid);
    EXPECT_FALSE(publicationObserved);
    EXPECT_EQ(engine->playheadFrames(), seekTarget);
    const auto resumed = block(blockFrames);
    EXPECT_EQ(engine->playheadFrames(), seekTarget + blockFrames);
    EXPECT_EQ(engine->m5PreparationStatus().blockResult, PathStatus::Ready);
    EXPECT_EQ(preparedReadCount, 3U);
    compareBlocks(resumed, afterSeek->first, "preserved-pending-valid-seek", 47);
}

TEST_F(AudioEngineM5Seek, CallbackRendersOnlyRepresentableProjectFrames) {
    constexpr auto end = std::numeric_limits<std::int64_t>::max();
    constexpr auto start = end - blockFrames;
    const auto reference = buildM4Reference(firstSample);
    ASSERT_TRUE(reference);
    const auto pcm = source.lock();
    ASSERT_TRUE(pcm);
    for (int track = 0; track < 2; ++track)
        ASSERT_TRUE(engine->addPreparedClip(track, track + 10, pcm, start, 0, blockFrames));
    engine->setPlayheadFrames(start);
    ASSERT_EQ(engine->playheadFrames(), start);
    ASSERT_TRUE(engine->startTransport());
    compareBlocks(block(blockFrames), *reference, "exact-int64-exclusive-end-fit", 0);
    EXPECT_EQ(engine->playheadFrames(), end);

    // Seek one frame back from the exhausted cursor. Compare the last legal
    // stereo frame and require silence in the unrepresentable device suffix.
    engine->setPlayheadFrames(end - 1);
    EXPECT_EQ(engine->playheadFrames(), end - 1);
    Block clipped{}, exhausted{};
    const auto stream = Streams::output;
    const auto counts = dsp::test::measureCppAllocations([&] {
        stream->callback->onAudioReady(stream.get(), clipped.data(), blockFrames);
        stream->callback->onAudioReady(stream.get(), exhausted.data(), blockFrames);
    });
    Block expected{};
    std::copy_n(reference->end() - 2, 2, expected.begin());
    compareBlocks(clipped, expected, "one-project-frame-before-int64-exclusive-end", 0);
    EXPECT_EQ(exhausted, Block{});
    EXPECT_EQ(engine->playheadFrames(), end);
    EXPECT_EQ(counts[0], 0U);
    EXPECT_EQ(counts[1], 0U);
    std::cout << "R1 endpoint=" << engine->playheadFrames() << " clippedPeak=" << peakOf(clipped)
              << " exhaustedPeak=" << peakOf(exhausted) << " allocations=" << counts[0]
              << " frees=" << counts[1] << '\n';

    // The device suffix beyond the end must not fill a spectrum window.
    engine->setSpectrumTrackIndex(0);
    engine->setPlayheadFrames(end - 1);
    std::array<float, daw::AudioEngine::spectrumFrameSamples()> deviceBlock{};
    const auto spectrumBefore = engine->analysisCounters()[0];
    stream->process(deviceBlock.data(), static_cast<std::int32_t>(deviceBlock.size() / 2));
    const auto spectrumDelta = engine->analysisCounters()[0] - spectrumBefore;
    EXPECT_EQ(spectrumDelta, 0);
    std::cout << "R1 endpoint spectrum publications=" << spectrumDelta << '\n';

    engine->setPlayheadFrames(firstSample);
    compareBlocks(block(blockFrames), *reference, "return-from-int64-exclusive-end", 0);
    EXPECT_EQ(engine->playheadFrames(), firstSample + blockFrames);
}

TEST_F(AudioEngineM5Seek, RunningSeekResetsDspAtConsumedTarget) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    // Prime the DSP/delay history with nonzero PCM from the prepared window.
    const auto primeA = block(blockFrames);
    const auto primeB = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), firstSample + 2 * blockFrames);
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    const auto primed = engine->m5PreparationStatus();
    ASSERT_TRUE(primed.blockResult);
    EXPECT_EQ(*primed.blockResult, PathStatus::Ready);
    const auto latency = primed.effectiveLatencySamples;
    EXPECT_GT(latency, 0);

    // Force the vulnerable publication/consumption ordering: the callback consumes the
    // published seek inside setPlayheadFrames, before the command returns.
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(seekTarget);
    daw::test::afterRunningSeekPublication = nullptr;
    ASSERT_TRUE(publicationObserved);
    EXPECT_EQ(publishedTarget, seekTarget);
    EXPECT_EQ(publishedPlayhead, seekTarget + blockFrames);
    EXPECT_EQ(engine->playheadFrames(), seekTarget + blockFrames);

    // Independent oracle: a separate, freshly started graph at the exact same target
    // coordinate. It never runs the running-seek path, so it cannot share the defect.
    const auto reference = buildReference(seekTarget);
    ASSERT_TRUE(reference);

    const auto continuation = block(blockFrames);
    const auto firstComparison =
        compareBlocks(published, reference->first, "first-block-at-target", latency);
    const auto continuationComparison =
        compareBlocks(continuation, reference->second, "continuation", latency);
    std::cout << "D1 seek witness: target=" << seekTarget
              << " firstMaxAbs=" << firstComparison.maxAbs
              << " continuationMaxAbs=" << continuationComparison.maxAbs << '\n';
}

TEST_F(AudioEngineM5Seek, FailedActivationStaysCompleteM4AcrossSeekFxResetAndRewind) {
    const std::int64_t residentEnd = clipStart + 256;
    const std::int64_t failureTarget = residentEnd - blockFrames / 2;
    constexpr std::int64_t restoredTarget = 100;
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(
        prepareRange(*engine, directory.path() / "m5-b2-lifecycle", clipStart, residentEnd));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    daw::test::beforeM5PcmRead = &AudioEngineM5Seek::countPreparedRead;

    const auto stream = Streams::output;
    ASSERT_TRUE(stream && stream->callback);
    const auto measureBlock = [&](std::int64_t start, PathStatus expected, const char *phase) {
        Block pcm{};
        auto result = oboe::DataCallbackResult::Stop;
        EXPECT_EQ(engine->playheadFrames(), start);
        const auto counts = dsp::test::measureCppAllocations([&] {
            result = stream->callback->onAudioReady(stream.get(), pcm.data(), blockFrames);
        });
        EXPECT_EQ(result, oboe::DataCallbackResult::Continue);
        EXPECT_EQ(engine->playheadFrames(), start + blockFrames);
        const auto status = engine->m5PreparationStatus();
        EXPECT_EQ(status.blockResult, expected);
        EXPECT_EQ(status.declaredLatencySamples, 47);
        EXPECT_EQ(status.effectiveLatencySamples, expected == PathStatus::Ready ? 47 : 0);
        EXPECT_EQ(counts[0], 0U);
        EXPECT_EQ(counts[1], 0U);
        std::cout << "B3 RT " << phase << " callbacks=1 frames=" << blockFrames << " range=["
                  << start << ',' << start + blockFrames << ") status="
                  << static_cast<int>(status.blockResult.value_or(PathStatus::Disabled))
                  << " effective=" << status.effectiveLatencySamples << " allocations=" << counts[0]
                  << " frees=" << counts[1] << '\n';
        return pcm;
    };

    const auto primeA = measureBlock(clipStart, PathStatus::Ready, "healthy");
    const auto primeB = measureBlock(clipStart + blockFrames, PathStatus::Ready, "healthy");
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    ASSERT_EQ(preparedReadCount, 2U);
    const auto healthy = engine->m5PreparationStatus();
    ASSERT_EQ(healthy.blockResult, PathStatus::Ready);
    ASSERT_EQ(healthy.declaredLatencySamples, 47);
    ASSERT_EQ(healthy.effectiveLatencySamples, 47);

    engine->setPlayheadFrames(failureTarget);
    const auto failedPcm = measureBlock(failureTarget, PathStatus::Missing, "first failure");
    const auto failedReference = buildM4Reference(failureTarget);
    ASSERT_TRUE(failedReference);
    const auto failed = engine->m5PreparationStatus();
    ASSERT_TRUE(failed.active);
    EXPECT_EQ(failed.selection, PathStatus::Ready);
    EXPECT_EQ(failed.blockResult, PathStatus::Missing);
    EXPECT_EQ(failed.declaredLatencySamples, 47);
    EXPECT_EQ(failed.effectiveLatencySamples, 0);
    EXPECT_EQ(preparedReadCount, 2U); // Range preflight fails before the resident read.
    compareBlocks(failedPcm, *failedReference, "B2-fallback-crossing-range", 0);

    measureBlock(failureTarget + blockFrames, PathStatus::Missing, "latched continuation");
    EXPECT_EQ(preparedReadCount, 2U);
    engine->setPlayheadFrames(restoredTarget);
    const auto restoredPcm = measureBlock(restoredTarget, PathStatus::Missing, "resident again");
    const auto restoredReference = buildM4Reference(restoredTarget);
    ASSERT_TRUE(restoredReference);
    auto status = engine->m5PreparationStatus();
    EXPECT_EQ(status.blockResult, PathStatus::Missing);
    EXPECT_EQ(status.declaredLatencySamples, 47);
    EXPECT_EQ(status.effectiveLatencySamples, 0);
    EXPECT_EQ(preparedReadCount, 2U);
    compareBlocks(restoredPcm, *restoredReference, "B2-latched-after-running-seek", 0);

    engine->requestFxReset();
    const auto fxStart = restoredTarget + blockFrames;
    const auto fxResetPcm = block(blockFrames);
    const auto fxResetReference = buildM4Reference(fxStart);
    ASSERT_TRUE(fxResetReference);
    status = engine->m5PreparationStatus();
    EXPECT_EQ(status.blockResult, PathStatus::Missing);
    EXPECT_EQ(status.effectiveLatencySamples, 0);
    EXPECT_EQ(preparedReadCount, 2U);
    compareBlocks(fxResetPcm, *fxResetReference, "B2-latched-after-independent-fx-reset", 0);

    engine->rewindTransport();
    const auto rewindPcm = block(blockFrames);
    const auto rewindReference = buildM4Reference(0);
    ASSERT_TRUE(rewindReference);
    status = engine->m5PreparationStatus();
    EXPECT_EQ(engine->playheadFrames(), blockFrames);
    EXPECT_EQ(status.blockResult, PathStatus::Missing);
    EXPECT_EQ(status.declaredLatencySamples, 47);
    EXPECT_EQ(status.effectiveLatencySamples, 0);
    EXPECT_EQ(preparedReadCount, 2U);
    compareBlocks(rewindPcm, *rewindReference, "B2-latched-after-running-rewind", 0);

    std::cout << "W02 AudioEngine lifecycle: resident=[" << clipStart << ',' << residentEnd
              << ") failure=[" << failureTarget << ',' << failureTarget + blockFrames
              << ") restored=[" << restoredTarget << ',' << restoredTarget + blockFrames
              << ") fxReset=[" << fxStart << ',' << fxStart + blockFrames << ") rewind=[0,"
              << blockFrames << ") frames=" << blockFrames
              << " interleavedSamples=" << 2 * blockFrames << " declaredLatency=47"
              << " effectiveLatency=0 preparedReads=" << preparedReadCount << '\n';
}

TEST_F(AudioEngineM5Seek, ValidStoppedActivationClearsFallbackAndStartsWithFreshHistory) {
    const std::int64_t residentEnd = clipStart + 256;
    const std::int64_t failureTarget = residentEnd - blockFrames / 2;
    constexpr std::int64_t activationTarget = 100;
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(
        prepareRange(*engine, directory.path() / "m5-b2-reactivation", clipStart, residentEnd));
    ASSERT_TRUE(startAt());
    daw::test::beforeM5PcmRead = &AudioEngineM5Seek::countPreparedRead;
    block(blockFrames);
    block(blockFrames);
    ASSERT_EQ(preparedReadCount, 2U);

    engine->setPlayheadFrames(failureTarget);
    block(blockFrames);
    auto failed = engine->m5PreparationStatus();
    ASSERT_EQ(failed.blockResult, PathStatus::Missing);
    ASSERT_EQ(failed.effectiveLatencySamples, 0);
    ASSERT_EQ(preparedReadCount, 2U);
    engine->setPlayheadFrames(activationTarget);
    const auto stillLatched = block(blockFrames);
    const auto m4Reference = buildM4Reference(activationTarget);
    ASSERT_TRUE(m4Reference);
    compareBlocks(stillLatched, *m4Reference, "B2-before-stopped-activation", 0);
    ASSERT_EQ(preparedReadCount, 2U);

    engine->stopTransport();
    EXPECT_FALSE(engine->m5PreparationStatus().active);
    engine->setPlayheadFrames(activationTarget);
    ASSERT_TRUE(engine->startTransport());
    const auto selected = engine->m5PreparationStatus();
    ASSERT_TRUE(selected.active);
    EXPECT_FALSE(selected.blockResult);
    EXPECT_EQ(selected.declaredLatencySamples, 47);
    EXPECT_EQ(selected.effectiveLatencySamples, 0);

    daw::test::beforeM5PcmRead = nullptr; // The independent oracle has its own reads.
    const auto reference = buildReference(activationTarget);
    daw::test::beforeM5PcmRead = &AudioEngineM5Seek::countPreparedRead;
    ASSERT_TRUE(reference);
    const auto first = block(blockFrames);
    const auto second = block(blockFrames);
    const auto active = engine->m5PreparationStatus();
    ASSERT_EQ(active.blockResult, PathStatus::Ready);
    EXPECT_EQ(active.declaredLatencySamples, 47);
    EXPECT_EQ(active.effectiveLatencySamples, 47);
    EXPECT_EQ(preparedReadCount, 4U);
    const auto firstComparison =
        compareBlocks(first, reference->first, "B2-valid-activation-first", 47);
    const auto secondComparison =
        compareBlocks(second, reference->second, "B2-valid-activation-continuation", 47);
    std::cout << "W03 stopped activation: target=" << activationTarget
              << " firstEnd=" << activationTarget + blockFrames
              << " continuationEnd=" << activationTarget + 2 * blockFrames
              << " frames=" << 2 * blockFrames << " interleavedSamples=" << 4 * blockFrames
              << " declaredLatency=47 effectiveLatency=47 preparedReads=" << preparedReadCount
              << " firstMaxAbs=" << firstComparison.maxAbs
              << " continuationMaxAbs=" << secondComparison.maxAbs << '\n';
}

// W02 — two distinct seek targets are published before any callback consumes them.
// Only the latest target may be processed, and it must not be replayed afterwards.
TEST_F(AudioEngineM5Seek, LatestPublishedSeekWinsBeforeConsumption) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    const auto primeA = block(blockFrames);
    const auto primeB = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), firstSample + 2 * blockFrames);
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    const auto primed = engine->m5PreparationStatus();
    ASSERT_TRUE(primed.blockResult);
    EXPECT_EQ(*primed.blockResult, PathStatus::Ready);
    const auto latency = primed.effectiveLatencySamples;
    EXPECT_GT(latency, 0);

    // Publish two distinct targets while no callback can consume them.
    constexpr std::int64_t earlierTarget = 140;
    deferSeekConsumption = true;
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(earlierTarget);
    ASSERT_TRUE(publicationObserved);
    EXPECT_EQ(publishedTarget, earlierTarget);
    engine->setPlayheadFrames(seekTarget);
    EXPECT_EQ(publishedTarget, seekTarget);
    daw::test::afterRunningSeekPublication = nullptr;
    deferSeekConsumption = false;
    // The pending (latest) target is visible; no block was processed yet.
    EXPECT_EQ(engine->playheadFrames(), seekTarget);

    // The first callback consumes the latest target only.
    const auto first = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), seekTarget + blockFrames);
    const auto continuation = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), seekTarget + 2 * blockFrames);

    const auto reference = buildReference(seekTarget);
    ASSERT_TRUE(reference);
    const auto firstComparison =
        compareBlocks(first, reference->first, "latest-target-first-block", latency);
    const auto continuationComparison =
        compareBlocks(continuation, reference->second, "latest-target-continuation", latency);

    // The earlier target was never processed: a fresh graph there renders other PCM.
    const auto earlierReference = buildReference(earlierTarget);
    ASSERT_TRUE(earlierReference);
    float earlierMaxAbs = 0.0F;
    for (std::size_t i = 0; i < 2 * static_cast<std::size_t>(blockFrames); ++i)
        earlierMaxAbs = std::max(earlierMaxAbs, std::abs(first[i] - earlierReference->first[i]));
    std::cout << "W02 seek witness: earlierTarget=" << earlierTarget
              << " earlierMaxAbs=" << earlierMaxAbs << " firstMaxAbs=" << firstComparison.maxAbs
              << " continuationMaxAbs=" << continuationComparison.maxAbs << '\n';
    EXPECT_GT(earlierMaxAbs, 2e-6F);
}

// W03 — the independent (non-seek) FX reset request path stays effective across a
// seek boundary. AudioEngine::requestFxReset() is the public production request used
// by stopTransportLocked, beginM5TransitionLocked, the stopped seek and the stopped
// rewind; it is not a seek-associated reset.
TEST_F(AudioEngineM5Seek, IndependentFxResetSurvivesSeekBoundaries) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    const auto primeA = block(blockFrames);
    const auto primeB = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), firstSample + 2 * blockFrames);
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    const auto primed = engine->m5PreparationStatus();
    ASSERT_TRUE(primed.blockResult);
    EXPECT_EQ(*primed.blockResult, PathStatus::Ready);
    const auto latency = primed.effectiveLatencySamples;
    EXPECT_GT(latency, 0);

    // Case 1: an independent reset published before the seek is consumed. The seek and
    // the independent reset may share the single reset at that boundary.
    engine->requestFxReset();
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(seekTarget);
    daw::test::afterRunningSeekPublication = nullptr;
    ASSERT_TRUE(publicationObserved);
    EXPECT_EQ(publishedTarget, seekTarget);
    EXPECT_EQ(publishedPlayhead, seekTarget + blockFrames);
    const auto firstReference = buildReference(seekTarget);
    ASSERT_TRUE(firstReference);
    compareBlocks(published, firstReference->first, "reset-before-seek-first-block", latency);

    // Case 2: an independent reset published after the seek publication but before the
    // seek is consumed.
    constexpr std::int64_t secondTarget = 200;
    deferSeekConsumption = true;
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(secondTarget);
    engine->requestFxReset();
    daw::test::afterRunningSeekPublication = nullptr;
    deferSeekConsumption = false;
    const auto second = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), secondTarget + blockFrames);
    const auto secondReference = buildReference(secondTarget);
    ASSERT_TRUE(secondReference);
    compareBlocks(second, secondReference->first, "reset-after-publication-first-block", latency);

    // Case 3: an independent reset published after the seek was consumed must still be
    // effective on the following block.
    engine->requestFxReset();
    const auto afterReset = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), secondTarget + 2 * blockFrames);
    const auto resetReference = buildReference(secondTarget + blockFrames);
    ASSERT_TRUE(resetReference);
    compareBlocks(afterReset, resetReference->first, "reset-after-consumption-first-block",
                  latency);
    // The late reset is observable: without it the block would continue the old graph.
    float continuingMaxAbs = 0.0F;
    for (std::size_t i = 0; i < 2 * static_cast<std::size_t>(blockFrames); ++i)
        continuingMaxAbs =
            std::max(continuingMaxAbs, std::abs(afterReset[i] - secondReference->second[i]));
    std::cout << "W03 seek witness: continuingMaxAbs=" << continuingMaxAbs << '\n';
    EXPECT_GT(continuingMaxAbs, 2e-6F);
}

// W04 — the prepared render range must include project sample zero, so the running
// rewind can be compared against a fresh graph that starts at zero.
class AudioEngineM5Rewind : public AudioEngineM5Seek {
  protected:
    void SetUp() override {
        clipStart = 0;
        AudioEngineM5Seek::SetUp();
    }
};

TEST_F(AudioEngineM5Rewind, RunningRewindResetsDspAtProjectZero) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt(0));
    const auto active = engine->m5PreparationStatus().active;
    ASSERT_TRUE(active);
    EXPECT_EQ(active->identity.startSample, 0);
    EXPECT_EQ(active->identity.endSample, clipFrames);

    // Prime nonzero DSP history.
    const auto primeA = block(blockFrames);
    const auto primeB = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), 2 * blockFrames);
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    const auto primed = engine->m5PreparationStatus();
    ASSERT_TRUE(primed.blockResult);
    EXPECT_EQ(*primed.blockResult, PathStatus::Ready);
    const auto latency = primed.effectiveLatencySamples;
    EXPECT_EQ(latency, 47);

    // The actual running rewind command.
    engine->rewindTransport();
    ASSERT_TRUE(engine->isTransportActive());
    const auto first = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), blockFrames);
    const auto continuation = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), 2 * blockFrames);

    // The M5 path stayed live: no resource fallback and no lost latency.
    const auto after = engine->m5PreparationStatus();
    ASSERT_TRUE(after.blockResult);
    EXPECT_EQ(*after.blockResult, PathStatus::Ready);
    EXPECT_EQ(after.effectiveLatencySamples, 47);

    const auto reference = buildReference(0);
    ASSERT_TRUE(reference);
    const auto firstComparison =
        compareBlocks(first, reference->first, "rewind-first-block", latency);
    const auto continuationComparison =
        compareBlocks(continuation, reference->second, "rewind-continuation", latency);
    std::cout << "W04 rewind witness: firstMaxAbs=" << firstComparison.maxAbs
              << " continuationMaxAbs=" << continuationComparison.maxAbs << '\n';
}

// W05 — a stopped seek to a nonzero absolute target must read the prepared PCM at that
// absolute project coordinate. The reference is an isolated Glue delay path fed with
// the clip payload at the absolute coordinate, not another AudioEngine seek.
TEST_F(AudioEngineM5Seek, StoppedSeekReadsPreparedPcmAtAbsoluteTarget) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    const auto declared = engine->m5PreparationStatus().declaredLatencySamples;
    EXPECT_EQ(declared, 47);

    engine->stopTransport();
    constexpr std::int64_t target = 300;
    engine->setPlayheadFrames(target);
    EXPECT_EQ(engine->playheadFrames(), target);
    ASSERT_TRUE(engine->startTransport());
    ASSERT_TRUE(engine->m5PreparationStatus().active);
    EXPECT_EQ(engine->playheadFrames(), target);

    const auto pcm = block(blockFrames);
    EXPECT_EQ(engine->playheadFrames(), target + blockFrames);
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.blockResult);
    EXPECT_EQ(*status.blockResult, PathStatus::Ready);
    EXPECT_EQ(status.declaredLatencySamples, declared);
    EXPECT_EQ(status.effectiveLatencySamples, declared);

    // Isolated reference: standalone Glue fed with the payload at the absolute target.
    // The prepared Bass replaces the live Bass role and both centered tracks contribute
    // cos(pi/4), so the aligned sum is sqrt(2) times the clip sample.
    const auto payload = source.lock();
    ASSERT_TRUE(payload);
    dsp::m5::Glue referenceGlue;
    ASSERT_TRUE(referenceGlue.prepare({.enabled = true}));
    EXPECT_EQ(referenceGlue.latencySamples(), declared);
    const float scale = std::sqrt(2.0F);
    std::array<float, blockFrames> inputLeft{}, inputRight{}, expectedLeft{}, expectedRight{};
    for (std::int32_t frame = 0; frame < blockFrames; ++frame) {
        const auto index = static_cast<std::size_t>(target + frame - clipStart) * 2;
        inputLeft[frame] = scale * payload->samples[index];
        inputRight[frame] = scale * payload->samples[index + 1];
    }
    referenceGlue.process(inputLeft.data(), inputRight.data(), expectedLeft.data(),
                          expectedRight.data(), blockFrames);

    float maxAbs = 0.0F;
    float peak = 0.0F;
    std::size_t nonFinite = 0;
    for (std::int32_t frame = 0; frame < blockFrames; ++frame) {
        const float actualLeft = pcm[2 * frame];
        const float actualRight = pcm[2 * frame + 1];
        if (!std::isfinite(actualLeft) || !std::isfinite(actualRight))
            ++nonFinite;
        peak = std::max(peak, std::max(std::abs(actualLeft), std::abs(actualRight)));
        maxAbs = std::max(maxAbs, std::max(std::abs(actualLeft - expectedLeft[frame]),
                                           std::abs(actualRight - expectedRight[frame])));
    }
    std::cout << "W05 stopped-seek witness: target=" << target << " peak=" << peak
              << " maxAbs=" << maxAbs << " latency=" << declared << '\n';
    EXPECT_EQ(nonFinite, 0u);
    EXPECT_GT(peak, 0.0F);
    EXPECT_LE(maxAbs, 2e-6F);

    // The physical latency is verified independently of the reported one: an impulse
    // probe of the isolated stage puts its peak exactly on the declared latency, and
    // the engine reproduces the isolated stage sample by sample at that coordinate.
    dsp::m5::Glue probe;
    ASSERT_TRUE(probe.prepare({.enabled = true}));
    std::array<float, 128> probeLeft{}, probeRight{};
    probeLeft[0] = 1.0F;
    probeRight[0] = 1.0F;
    probe.process(probeLeft.data(), probeRight.data(), probeLeft.data(), probeRight.data(),
                  probeLeft.size());
    const auto peakIndex = static_cast<std::size_t>(
        std::max_element(probeLeft.begin(), probeLeft.end()) - probeLeft.begin());
    EXPECT_EQ(peakIndex, static_cast<std::size_t>(declared));
    EXPECT_EQ(peakIndex, static_cast<std::size_t>(referenceGlue.latencySamples()));
    // The engine and the isolated stage share the same physical onset.
    const auto onset = [](const Block &block) {
        for (std::size_t i = 0; i < block.size(); ++i)
            if (std::abs(block[i]) > 2e-6F)
                return i / 2;
        return block.size();
    };
    Block expectedInterleaved{};
    for (std::int32_t frame = 0; frame < blockFrames; ++frame) {
        expectedInterleaved[2 * frame] = expectedLeft[frame];
        expectedInterleaved[2 * frame + 1] = expectedRight[frame];
    }
    EXPECT_EQ(onset(pcm), onset(expectedInterleaved));
    EXPECT_LT(onset(pcm), static_cast<std::size_t>(declared));

    // An incorrect prepared-PCM read offset must be detectable.
    std::array<float, blockFrames> wrongInputLeft{}, wrongInputRight{}, wrongLeft{}, wrongRight{};
    for (std::int32_t frame = 0; frame < blockFrames; ++frame) {
        const auto index = static_cast<std::size_t>(target + frame - clipStart - blockFrames) * 2;
        wrongInputLeft[frame] = scale * payload->samples[index];
        wrongInputRight[frame] = scale * payload->samples[index + 1];
    }
    dsp::m5::Glue wrongGlue;
    ASSERT_TRUE(wrongGlue.prepare({.enabled = true}));
    wrongGlue.process(wrongInputLeft.data(), wrongInputRight.data(), wrongLeft.data(),
                      wrongRight.data(), blockFrames);
    float wrongMaxAbs = 0.0F;
    for (std::int32_t frame = 0; frame < blockFrames; ++frame) {
        wrongMaxAbs =
            std::max(wrongMaxAbs, std::max(std::abs(pcm[2 * frame] - wrongLeft[frame]),
                                           std::abs(pcm[2 * frame + 1] - wrongRight[frame])));
    }
    std::cout << "W05 stopped-seek witness: wrongOffsetMaxAbs=" << wrongMaxAbs << '\n';
    EXPECT_GT(wrongMaxAbs, 2e-6F);
}

// W06 — the same seek must render the same project interval for every supported
// callback partition. The exhaustive standalone partition sweep is covered by
// M5SignalPathTest.ActiveSignalPathIsPartitionInvariantAcrossSupportedBlocks.
TEST_F(AudioEngineM5Seek, PartitionInvarianceAfterRunningSeek) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    const std::vector<std::vector<std::int32_t>> schedules{
        {blockFrames, blockFrames},
        {32, 32, 32, 32},
        {17, 23, 45, 43},
    };
    std::vector<std::vector<float>> rendered;
    std::vector<std::vector<float>> primes;
    for (const auto &schedule : schedules) {
        // Re-establish the same pre-seek state for every partition.
        engine->stopTransport();
        ASSERT_TRUE(startAt());
        const auto primeA = block(blockFrames);
        const auto primeB = block(blockFrames);
        ASSERT_EQ(engine->playheadFrames(), firstSample + 2 * blockFrames);
        std::vector<float> prime(primeA.begin(), primeA.end());
        prime.insert(prime.end(), primeB.begin(), primeB.end());
        primes.push_back(std::move(prime));

        // Publish the seek; the first scheduled callback consumes it.
        engine->setPlayheadFrames(seekTarget);
        std::vector<float> pcm;
        for (const auto frames : schedule) {
            const auto chunk = block(frames);
            pcm.insert(pcm.end(), chunk.begin(), chunk.begin() + 2 * frames);
        }
        EXPECT_EQ(engine->playheadFrames(), seekTarget + 128);
        const auto status = engine->m5PreparationStatus();
        ASSERT_TRUE(status.blockResult);
        EXPECT_EQ(*status.blockResult, PathStatus::Ready);
        EXPECT_EQ(status.effectiveLatencySamples, 47);
        rendered.push_back(std::move(pcm));
    }

    // The same pre-seek prime precedes every partition.
    for (std::size_t i = 1; i < primes.size(); ++i) {
        float maxAbs = 0.0F;
        for (std::size_t s = 0; s < primes[0].size(); ++s)
            maxAbs = std::max(maxAbs, std::abs(primes[0][s] - primes[i][s]));
        EXPECT_LE(maxAbs, 2e-6F) << "prime partition " << i;
    }
    // Every partition renders the same project interval [seekTarget, seekTarget + 128).
    ASSERT_EQ(rendered[0].size(), 2u * 128u);
    for (std::size_t i = 1; i < rendered.size(); ++i) {
        float maxAbs = 0.0F;
        float peak = 0.0F;
        for (std::size_t s = 0; s < rendered[0].size(); ++s) {
            maxAbs = std::max(maxAbs, std::abs(rendered[0][s] - rendered[i][s]));
            peak = std::max(peak, std::abs(rendered[i][s]));
        }
        std::cout << "W06 partition witness: partition=" << i << " peak=" << peak
                  << " maxAbs=" << maxAbs << " final=" << seekTarget + 128 << '\n';
        EXPECT_LE(maxAbs, 2e-6F) << "partition " << i;
        EXPECT_GT(peak, 0.0F) << "partition " << i;
    }
}

// A12 — the production close path consumes a pending seek: the stopped software
// project coordinate is the published target and the seek is not replayed afterwards.
TEST_F(AudioEngineM5Seek, PendingSeekIsConsumedDuringCloseWithoutReplay) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    // Nonzero PCM establishes DSP/delay history before the seek is published.
    const auto primeA = block(blockFrames);
    const auto primeB = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), firstSample + 2 * blockFrames);
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    const auto primed = engine->m5PreparationStatus();
    ASSERT_TRUE(primed.blockResult);
    EXPECT_EQ(*primed.blockResult, PathStatus::Ready);
    const auto latency = primed.effectiveLatencySamples;
    EXPECT_EQ(latency, 47);

    // A running seek to a nonzero target is published and stays pending: no callback
    // consumes it before the transport stops.
    constexpr std::int64_t target = 220;
    deferSeekConsumption = true;
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(target);
    daw::test::afterRunningSeekPublication = nullptr;
    deferSeekConsumption = false;
    ASSERT_TRUE(publicationObserved);
    EXPECT_EQ(publishedTarget, target);
    EXPECT_EQ(engine->playheadFrames(), target); // the pending target is visible
    ASSERT_TRUE(engine->isTransportActive());

    // The actual production stop/close path consumes the pending seek.
    engine->stopTransport();
    EXPECT_FALSE(engine->isTransportActive());
    EXPECT_EQ(engine->playheadFrames(), target); // stopped software coordinate == target

    // Pending-seek probe: a stopped seek never touches a pending seek, so a visible
    // new coordinate proves that the close already consumed the pending seek.
    constexpr std::int64_t probe = 380;
    engine->setPlayheadFrames(probe);
    EXPECT_EQ(engine->playheadFrames(), probe);
    // Restore the coordinate the close published for the restart.
    engine->setPlayheadFrames(target);
    EXPECT_EQ(engine->playheadFrames(), target);

    // Restart through the existing stopped-boundary activation path.
    ASSERT_TRUE(engine->startTransport());
    const auto activated = engine->m5PreparationStatus();
    ASSERT_TRUE(activated.active); // fully resident resources, no fallback latch
    EXPECT_EQ(activated.declaredLatencySamples, latency);
    ASSERT_EQ(engine->playheadFrames(), target);

    const auto first = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), target + blockFrames);
    const auto continuation = block(blockFrames);
    ASSERT_EQ(engine->playheadFrames(), target + 2 * blockFrames);

    // The M5 path stayed live and the graph was reset at the restart boundary: the
    // stopped seek's independent FX reset is preserved, so no pre-stop history remains.
    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.blockResult);
    EXPECT_EQ(*status.blockResult, PathStatus::Ready);
    EXPECT_EQ(status.declaredLatencySamples, latency);
    EXPECT_EQ(status.effectiveLatencySamples, latency);

    const auto reference = buildReference(target);
    ASSERT_TRUE(reference);
    const auto firstComparison =
        compareBlocks(first, reference->first, "closed-seek-first-block", latency);
    const auto continuationComparison =
        compareBlocks(continuation, reference->second, "closed-seek-continuation", latency);
    std::cout << "A12 close witness: target=" << target << " stoppedCoordinate=" << target
              << " firstStart=" << target << " firstEnd=" << target + blockFrames
              << " continuationEnd=" << target + 2 * blockFrames
              << " comparedFrames=" << 2 * blockFrames << " comparedSamples=" << 4 * blockFrames
              << " declaredLatency=" << status.declaredLatencySamples
              << " effectiveLatency=" << status.effectiveLatencySamples
              << " peak=" << std::max(firstComparison.peak, continuationComparison.peak)
              << " firstMaxAbs=" << firstComparison.maxAbs
              << " continuationMaxAbs=" << continuationComparison.maxAbs
              << " nonFinite=" << firstComparison.nonFinite + continuationComparison.nonFinite
              << '\n';
}

// A16 — the callback that consumes a running seek and resets the M5 graph must not
// allocate or free. The existing global new/delete interposition is reused.
TEST_F(AudioEngineM5Seek, SeekCallbackDoesNotAllocateOrFreeCppObjects) {
    ASSERT_TRUE(engine->setM5Configuration(configuration(true), version));
    ASSERT_TRUE(prepareWindow(*engine, directory.path() / "m5"));
    ASSERT_TRUE(startAt());
    ASSERT_TRUE(engine->m5PreparationStatus().active);

    // Nonzero primed DSP history (the resident clips carry the position-dependent PCM).
    const auto primeA = block(blockFrames);
    const auto primeB = block(blockFrames);
    EXPECT_GT(std::max(peakOf(primeA), peakOf(primeB)), 0.0F);
    const auto stream = Streams::output;

    // A pending nonzero seek is published outside the measured callback interval.
    deferSeekConsumption = true;
    daw::test::afterRunningSeekPublication = &AudioEngineM5Seek::processPublishedSeekBlock;
    engine->setPlayheadFrames(seekTarget);
    daw::test::afterRunningSeekPublication = nullptr;
    deferSeekConsumption = false;
    ASSERT_TRUE(publicationObserved);
    EXPECT_EQ(publishedTarget, seekTarget);
    ASSERT_EQ(engine->playheadFrames(), seekTarget);

    Block firstPcm{};
    Block secondPcm{};
    std::size_t callbacks = 0;
    std::int64_t firstCoordinate = 0;
    std::int64_t secondCoordinate = 0;
    const auto counts = dsp::test::measureCppAllocations([&] {
        // The first callback consumes the seek and resets the M5 graph.
        stream->callback->onAudioReady(stream.get(), firstPcm.data(), blockFrames);
        firstCoordinate = engine->playheadFrames();
        ++callbacks;
        // A subsequent callback after the seek.
        stream->callback->onAudioReady(stream.get(), secondPcm.data(), blockFrames);
        secondCoordinate = engine->playheadFrames();
        ++callbacks;
    });
    EXPECT_EQ(counts[0], 0U);
    EXPECT_EQ(counts[1], 0U);
    EXPECT_EQ(callbacks, 2u);
    EXPECT_EQ(firstCoordinate, seekTarget + blockFrames);
    EXPECT_EQ(secondCoordinate, seekTarget + 2 * blockFrames);
    EXPECT_EQ(engine->playheadFrames(), secondCoordinate);

    const auto status = engine->m5PreparationStatus();
    ASSERT_TRUE(status.blockResult);
    EXPECT_EQ(*status.blockResult, PathStatus::Ready);
    EXPECT_EQ(status.effectiveLatencySamples, 47);
    float peak = 0.0F;
    std::size_t nonFinite = 0;
    for (const Block &pcm : {firstPcm, secondPcm}) {
        for (float value : pcm) {
            if (!std::isfinite(value))
                ++nonFinite;
            peak = std::max(peak, std::abs(value));
        }
    }
    std::cout << "A16 seek RT witness: allocations=" << counts[0] << " frees=" << counts[1]
              << " callbacks=" << callbacks << " comparedFrames=" << 2 * blockFrames
              << " comparedSamples=" << 4 * blockFrames << " firstCoordinate=" << firstCoordinate
              << " finalCoordinate=" << secondCoordinate
              << " effectiveLatency=" << status.effectiveLatencySamples << " peak=" << peak
              << " nonFinite=" << nonFinite << '\n';
    EXPECT_EQ(nonFinite, 0u);
    EXPECT_GT(peak, 0.0F);
}

TEST_F(AudioEngineM5StoppedBoundary, DestructionRevokesCallbacksOwnedByOldStream) {
    ASSERT_NO_FATAL_FAILURE(startActive());
    const auto stream = Streams::output;
    engine.reset();
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
    Block late;
    late.fill(1);
    EXPECT_EQ(stream->callback->onAudioReady(stream.get(), late.data(), 64),
              oboe::DataCallbackResult::Stop);
    EXPECT_EQ(late, Block{});
    stream->errorCallbackOwner->onErrorAfterClose(stream.get(), oboe::Result::ErrorDisconnected);
}

TEST_F(AudioEngineM5Lifecycle, SourceMutationCancelsInFlightWorkBeforePump) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    engine->clearTrackClips(0);
    engine->clearTrackClips(1);
    EXPECT_TRUE(cancellation->load());
    EXPECT_FALSE(source.expired());
    EXPECT_FALSE(captures[0].pcm.expired());
    EXPECT_FALSE(engine->m5PreparationStatus().ready);
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    EXPECT_FALSE(source.expired()); // The coordinator has not consumed the stop barrier.
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Stale);
    EXPECT_TRUE(source.expired());
    EXPECT_TRUE(captures[0].pcm.expired());
}

TEST_F(AudioEngineM5Lifecycle, ReadyLeavesLiveM4Unchanged) {
    ASSERT_TRUE(engine->startTransport());
    const auto baseline = m4Block();
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Rendering);
    EXPECT_EQ(m4Block(), baseline);
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    const auto status = engine->advanceM5Preparation();
    ASSERT_EQ(status.state, State::Ready);
    ASSERT_TRUE(status.ready);
    EXPECT_EQ(status.ready->identity, captures[0].identity);
    EXPECT_EQ(status.ready->generation, captures[0].generation);
    EXPECT_EQ(status.ready->completedStreams, 1u);
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_EQ(m4Block(), baseline);
    engine->setMetronomeGain(0.5F);
    engine->setTrackMixParams(0, 1.0F, 0.0F, false, false);
    EXPECT_TRUE(engine->m5PreparationStatus().ready);
    EXPECT_TRUE(engine->cancelM5Preparation());
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Cancelled);
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
}

TEST_F(AudioEngineM5Lifecycle, InvalidAndForeignProvenanceCannotAdmit) {
    const auto context = engine->m5ProjectContext().value();
    const auto id = snapshotIdentity(*engine);
    const auto submitAs = [&](const auto &identity, std::string_view project, std::uint64_t session,
                              std::uint64_t epoch, std::optional<std::size_t> vocal) {
        return engine->submitM5Preparation(identity, project, session, epoch, dsp::m5::M5PcmStream,
                                           vocal, directory.path() / "m5");
    };
    const auto otherEngine = std::make_unique<daw::AudioEngine>();
    ASSERT_TRUE(commitM5Project(*otherEngine));
    EXPECT_EQ(submitAs(id, "A", context.sessionGeneration,
                       otherEngine->m5ProjectContext()->engineEpoch, 1),
              Result::Invalid);
    EXPECT_EQ(submitAs(id, "B", context.sessionGeneration, context.engineEpoch, 1),
              Result::Invalid);
    EXPECT_EQ(submitAs(id, "A", context.sessionGeneration + 1, context.engineEpoch, 1),
              Result::Invalid);
    EXPECT_EQ(submitAs(id, "A", context.sessionGeneration, context.engineEpoch, std::nullopt),
              Result::Invalid);
    engine->beginM5ResourceUpdate();
    EXPECT_EQ(submitAs(id, "A", context.sessionGeneration, context.engineEpoch, 1),
              Result::Invalid);
    engine->finishM5ResourceUpdate(false, false);
    EXPECT_EQ(submitAs(id, "A", context.sessionGeneration, context.engineEpoch, 1),
              Result::Invalid);
    EXPECT_TRUE(captures.empty());
    EXPECT_FALSE(engine->advanceM5Preparation().ready);
}

TEST_F(AudioEngineM5Lifecycle, ReadyWaitsForEveryRequiredStream) {
    using namespace dsp::m5;
    auto id = snapshotIdentity(*engine);
    id.endSample = id.startSample + 4096;
    id.modulation = 1;
    heldStream = M5RenderStream::Modulation;
    holdCompletion = true;
    const auto streams = M5PcmStream | M5ModulationStream;
    ASSERT_EQ(submitWithIdentity(id, engine->m5ProjectContext().value(), {}, {}, streams),
              Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    delivery.entered.acquire();
    const auto partial = engine->advanceM5Preparation();
    EXPECT_EQ(partial.state, State::Rendering);
    EXPECT_FALSE(partial.ready);
    delivery.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    const auto complete = engine->advanceM5Preparation();
    ASSERT_TRUE(complete.ready);
    EXPECT_EQ(complete.state, State::Ready);
    EXPECT_EQ(complete.ready->completedStreams, 2u);
    EXPECT_EQ(complete.ready->requiredStreams, streams);
}

TEST_F(AudioEngineM5Lifecycle, SourceSettingsReplacementAndCloseCancelPendingPreparation) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    for (int mutation = 0; mutation < 4; ++mutation) {
        ASSERT_EQ(submit(), Result::Accepted); // This request is in the worker's pending slot.
        const auto pending = captures.back();
        EXPECT_FALSE(pending.pcm.expired());
        switch (mutation) {
        case 0:
            EXPECT_TRUE(engine->updateTrackClip(0, 1, 11, 0, 64));
            break;
        case 1:
            engine->setTrackMixParams(0, 0.75F, 0.0F, false, false);
            break;
        case 2:
            ASSERT_TRUE(commitM5Project(*engine, "B", kProjectGeneration + 1));
            break;
        case 3:
            engine->closeM5ProjectContext();
            break;
        }
        EXPECT_TRUE(stopped(pending)); // The running first item hasn't been released.
        EXPECT_EQ(engine->advanceM5Preparation().state, State::Stale);
        EXPECT_TRUE(pending.pcm.expired());
    }
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    EXPECT_FALSE(engine->advanceM5Preparation().ready);
    EXPECT_TRUE(captures[0].pcm.expired());
}

TEST_F(AudioEngineM5Lifecycle, ReplacementsBoundPendingAndActiveSnapshotRetention) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    for (int i = 0; i < 12; ++i) {
        ASSERT_EQ(submit(), Result::Accepted);
        const auto &latest = captures.back();
        const auto &previous = captures[captures.size() - 2];
        EXPECT_GT(latest.identity.request, previous.identity.request);
        EXPECT_GT(latest.generation, previous.generation);
        EXPECT_FALSE(latest.pcm.expired());
        EXPECT_EQ(std::count_if(captures.begin(), captures.end(),
                                [](const auto &item) { return !item.pcm.expired(); }),
                  2);
    }
    EXPECT_TRUE(cancellation->load());
    before.resume.release();
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto ready = engine->advanceM5Preparation().ready;
    ASSERT_TRUE(ready);
    EXPECT_EQ(ready->identity, captures.back().identity);
    const auto unchanged = engine->advanceM5Preparation().ready;
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged->identity, ready->identity);
    for (const auto &capture : captures)
        EXPECT_TRUE(capture.pcm.expired());
    EXPECT_EQ(maxPinnedGenerations, 2u);
}

TEST_F(AudioEngineM5Lifecycle, PublicationFirstThenMutationInvalidatesReady) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    daw::test::insideM5PublicationLock = pausePublication;
    daw::AudioEngine::M5PreparationStatus atPublication;
    std::thread publisher([&] { atPublication = engine->advanceM5Preparation(); });
    publication.entered.acquire(); // Freshness checked; publisher still owns controlMutex_.
    std::binary_semaphore mutatorStarted(0);
    std::thread mutator([&] {
        mutatorStarted.release();
        engine->setTrackRole(0, dsp::TrackRole::Other);
    });
    mutatorStarted.acquire();
    publication.resume.release();
    publisher.join();
    mutator.join();
    daw::test::insideM5PublicationLock = nullptr;
    ASSERT_TRUE(atPublication.ready);
    EXPECT_EQ(atPublication.ready->identity, captures[0].identity);
    EXPECT_FALSE(engine->m5PreparationStatus().ready);
    EXPECT_FALSE(engine->advanceM5Preparation().ready);
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
}

TEST_F(AudioEngineM5Lifecycle, MutationFirstRejectsQueuedReadyAtPublicationBoundary) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    daw::test::beforeM5PublicationLock = pausePublication;
    daw::AudioEngine::M5PreparationStatus afterMutation;
    std::thread publisher([&] { afterMutation = engine->advanceM5Preparation(); });
    publication.entered.acquire();
    EXPECT_FALSE(std::filesystem::is_empty(directory.path() / "m5"));
    engine->clearTrackClips(0);
    engine->clearTrackClips(1);
    EXPECT_FALSE(source.expired());
    publication.resume.release();
    publisher.join();
    daw::test::beforeM5PublicationLock = nullptr;
    EXPECT_FALSE(afterMutation.ready);
    EXPECT_EQ(afterMutation.state, State::Stale);
    EXPECT_TRUE(source.expired());
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
}

TEST_F(AudioEngineM5Lifecycle, PreparationFailureAndResourceLimitPreserveM4) {
    ASSERT_TRUE(engine->startTransport());
    const auto baseline = m4Block();
    const auto notDirectory = directory.path() / "file";
    ASSERT_EQ(submit({}, notDirectory), Result::Accepted);
    before.entered.acquire();
    ASSERT_NO_FATAL_FAILURE(blockAdmittedCacheRoot(notDirectory));
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto failed = engine->advanceM5Preparation();
    EXPECT_EQ(failed.state, State::Failed);
    EXPECT_FALSE(failed.ready);
    EXPECT_TRUE(captures.back().pcm.expired());
    EXPECT_EQ(m4Block(), baseline);

    dsp::m5::M5RenderBudget tight;
    tight.workerTemp = 1;
    ASSERT_EQ(submit(tight), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures.back()));
    const auto limited = engine->advanceM5Preparation();
    EXPECT_EQ(limited.state, State::ResourceLimited);
    EXPECT_FALSE(limited.ready);
    EXPECT_TRUE(captures.back().pcm.expired());
    EXPECT_EQ(m4Block(), baseline);
}

TEST_F(AudioEngineM5Lifecycle, LateReadyCannotReplaceNewReadyOrFailure) {
    const auto notDirectory = directory.path() / "file";
    for (const auto expected : {State::Ready, State::Failed}) {
        holdCompletion = true;
        ASSERT_EQ(submit(), Result::Accepted);
        before.entered.acquire();
        before.resume.release();
        delivery.entered.acquire(); // Old render is finalized, not yet enqueued.
        ASSERT_EQ(submit({}, expected == State::Failed ? notDirectory : std::filesystem::path{}),
                  Result::Accepted);
        delivery.resume.release();
        before.entered.acquire();
        if (expected == State::Failed) {
            ASSERT_NO_FATAL_FAILURE(blockAdmittedCacheRoot(notDirectory));
        }
        before.resume.release();
        ASSERT_TRUE(stopped(captures.back()));
        // The one worker delivers old then new, both after the replacement was admitted.
        const auto result = engine->advanceM5Preparation();
        EXPECT_EQ(result.state, expected);
        if (expected == State::Ready) {
            ASSERT_TRUE(result.ready);
            EXPECT_EQ(result.ready->identity, captures.back().identity);
        } else {
            EXPECT_FALSE(result.ready);
        }
        EXPECT_EQ(engine->advanceM5Preparation().state, expected);
        EXPECT_TRUE(captures[captures.size() - 2].pcm.expired());
    }
}

TEST_F(AudioEngineM5Lifecycle, LateReadyCannotReplaceAdmissionResourceLimited) {
    holdCompletion = true;
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    delivery.entered.acquire();
    auto large = snapshotIdentity(*engine);
    large.endSample = 150'000'000; // Over the disk reservation cap; never rendered.
    EXPECT_EQ(submitWithIdentity(large, engine->m5ProjectContext().value(), {}, {}),
              Result::ResourceLimited);
    EXPECT_EQ(engine->m5PreparationStatus().state, State::ResourceLimited);
    delivery.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    const auto result = engine->advanceM5Preparation();
    EXPECT_EQ(result.state, State::ResourceLimited);
    EXPECT_FALSE(result.ready);
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_TRUE(captures[1].pcm.expired());
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
}

TEST_F(AudioEngineM5Lifecycle, ShutdownWaitsForActiveAndDropsPendingSnapshots) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    ASSERT_EQ(submit(), Result::Accepted);
    daw::test::afterM5ShutdownInvalidation = signalShutdownInvalidated;
    std::atomic_bool destroyed = false;
    std::thread shutdown([&] {
        engine.reset();
        destroyed.store(true);
    });
    shutdownInvalidated.acquire();
    EXPECT_TRUE(cancellation->load());
    EXPECT_FALSE(destroyed.load());
    EXPECT_FALSE(captures[0].pcm.expired());
    EXPECT_FALSE(source.expired());
    before.resume.release();
    shutdown.join();
    EXPECT_TRUE(destroyed.load());
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_TRUE(captures[1].pcm.expired());
    EXPECT_TRUE(source.expired());
    EXPECT_FALSE(before.entered.try_acquire());
}

TEST_F(AudioEngineM5Lifecycle, ShutdownCancelsCurrentActiveAndJoins) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    EXPECT_FALSE(cancellation->load());
    daw::test::afterM5ShutdownInvalidation = signalShutdownInvalidated;
    std::thread shutdown([&] { engine.reset(); });
    shutdownInvalidated.acquire();
    EXPECT_TRUE(cancellation->load());
    EXPECT_FALSE(captures[0].pcm.expired());
    before.resume.release();
    shutdown.join();
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_TRUE(source.expired());
}

TEST_F(AudioEngineM5Lifecycle, ExplicitCancellationRetainsActiveSnapshotUntilAcknowledged) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    EXPECT_TRUE(engine->cancelM5Preparation());
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Cancelled);
    EXPECT_TRUE(cancellation->load());
    EXPECT_FALSE(captures[0].pcm.expired());
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Cancelled);
    EXPECT_TRUE(captures[0].pcm.expired());
}

TEST_F(AudioEngineM5Lifecycle, ExplicitCancellationRemovesPendingWithoutStartingIt) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    ASSERT_EQ(submit(), Result::Accepted);
    EXPECT_TRUE(engine->cancelM5Preparation());
    EXPECT_TRUE(stopped(captures[1]));
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Cancelled);
    EXPECT_TRUE(captures[1].pcm.expired());
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    EXPECT_FALSE(before.entered.try_acquire());
}

TEST_F(AudioEngineM5Lifecycle, ResourceUpdateGateRevokesCurrentEvenWhenContextIsRestored) {
    const auto context = engine->m5ProjectContext().value();
    const auto identity = snapshotIdentity(*engine);
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    engine->beginM5ResourceUpdate();
    EXPECT_TRUE(cancellation->load());
    EXPECT_EQ(submitWithIdentity(identity, context, {}, {}), Result::Invalid);
    engine->finishM5ResourceUpdate(true, false);
    ASSERT_TRUE(engine->m5ProjectContext());
    EXPECT_EQ(engine->m5ProjectContext()->sourceRevision, context.sourceRevision);
    EXPECT_EQ(engine->m5ProjectContext()->settingsRevision, context.settingsRevision);
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Stale);
    EXPECT_TRUE(captures[0].pcm.expired());
    ASSERT_EQ(submitWithIdentity(identity, context, {}, {}), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures[1]));
    EXPECT_TRUE(engine->advanceM5Preparation().ready);
}

TEST_F(AudioEngineM5Lifecycle, InvalidReplacementLeavesReadyCurrent) {
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    ASSERT_TRUE(engine->advanceM5Preparation().ready);
    auto identity = snapshotIdentity(*engine);
    ++identity.sourceRevision;
    EXPECT_EQ(submitWithIdentity(identity, engine->m5ProjectContext().value(), {}, {}),
              Result::Invalid);
    const auto status = engine->advanceM5Preparation();
    ASSERT_TRUE(status.ready);
    EXPECT_EQ(status.ready->identity, captures[0].identity);
    EXPECT_EQ(captures.size(), 1u);
}

TEST_F(AudioEngineM5Lifecycle, CloseRevokesReadyAndReclaimsDerivedFiles) {
    const auto context = engine->m5ProjectContext().value();
    const auto identity = snapshotIdentity(*engine);
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    before.resume.release();
    ASSERT_TRUE(stopped(captures[0]));
    ASSERT_TRUE(engine->advanceM5Preparation().ready);
    engine->closeM5ProjectContext();
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Stale);
    EXPECT_FALSE(engine->m5PreparationStatus().ready);
    EXPECT_EQ(submitWithIdentity(identity, context, {}, {}), Result::Invalid);
    EXPECT_FALSE(engine->advanceM5Preparation().ready);
    EXPECT_TRUE(std::filesystem::is_empty(directory.path() / "m5"));
}

TEST_F(AudioEngineM5Lifecycle, ExplicitShutdownRejectsRequestsAndKeepsM4Running) {
    ASSERT_TRUE(engine->startTransport());
    const auto baseline = m4Block();
    ASSERT_EQ(submit(), Result::Accepted);
    before.entered.acquire();
    daw::test::afterM5ShutdownInvalidation = signalShutdownInvalidated;
    std::thread shutdown([&] { engine->shutdownM5Preparation(); });
    shutdownInvalidated.acquire();
    EXPECT_EQ(engine->m5PreparationStatus().state, State::Shutdown);
    EXPECT_TRUE(cancellation->load());
    EXPECT_FALSE(captures[0].pcm.expired());
    before.resume.release();
    shutdown.join();
    engine->shutdownM5Preparation();
    EXPECT_EQ(submit(), Result::Shutdown);
    EXPECT_EQ(engine->advanceM5Preparation().state, State::Shutdown);
    EXPECT_FALSE(engine->m5PreparationStatus().ready);
    EXPECT_TRUE(captures[0].pcm.expired());
    EXPECT_EQ(m4Block(), baseline);
}

TEST_F(AudioEngineRecording, PreparedImportPublishesWithoutReopeningTheWav) {
    const auto source = makeClip(48000);
    const auto payload = daw::AudioEngine::decodeClip(source);
    ASSERT_TRUE(payload);
    const auto original = directory.path() / "retained-original.wav";
    std::filesystem::rename(source, original);
    EXPECT_FALSE(daw::AudioEngine::decodeClip(source));
    for (std::size_t index = 0; index < daw::AudioEngine::kMaxClipsPerTrack; ++index) {
        ASSERT_TRUE(engine->addPreparedClip(0, index + 1, payload, index * 64, 0, 64));
    }
    EXPECT_FALSE(engine->addPreparedClip(0, 100, payload, 0, 1584, 64));
    EXPECT_FALSE(engine->addPreparedClip(-1, 100, payload, 0, 0, 64));
    ASSERT_TRUE(engine->startTransport());
    std::array<float, 128> out{};
    Streams::output->process(out.data(), 64);
    EXPECT_NEAR(out.front(), .125F * std::sqrt(.5F), 2e-6F);
    EXPECT_TRUE(std::filesystem::exists(original));
}

TEST_F(AudioEngineRecording, ExportSnapshotSurvivesLiveEditsAndEngineDestruction) {
    const auto input = makeClip(48000);
    const auto output = (directory.path() / "snapshot.wav").string();
    std::array<dsp::MixdownTrackSpec, 1> clips{};
    auto &clip = clips.front();
    clip.wavPath = input;
    clip.trackIndex = 0;
    clip.role = dsp::TrackRole::Vocal;
    clip.lengthFrames = 128;
    clip.params.gain = 0.8F;
    clip.params.pan = -0.25F;
    clip.eq.enabled = true;
    clip.eq.lowGainDb = 4.0F;
    const std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8F, .3F, -12, 0};
    constexpr float masterGain = 0.6F;
    ASSERT_TRUE(engine->applyStylePreset(band, {}, reverb, true, false, 2, false));
    engine->setStyleIntensity(1.4F);
    engine->setTrackRole(0, clip.role);
    engine->setTrackMixParams(0, clip.params.gain, clip.params.pan, false, false);
    engine->setTrackEqParams(0, clip.eq);
    engine->setMasterGain(masterGain);
    ASSERT_TRUE(engine->addTrackClip(0, 1, input, 0, 0, clip.lengthFrames));
    ASSERT_TRUE(engine->startTransport());
    std::array<float, 256> live{}, offline{};
    Streams::output->process(live.data(), 128);

    const auto style = engine->exportStyle();
    dsp::SmartReverbParams smart{};
    style.apply(clips, smart);
    EXPECT_EQ(clips.front().dynamicEqBandCount, 1U);
    EXPECT_FLOAT_EQ(style.intensity, 1.4F);
    EXPECT_FALSE(style.bypass);
    std::binary_semaphore reading(0), proceed(0);
    dsp::MixdownResult rendered;
    std::jthread worker([&] {
        dsp::test::beforeNextPcmRead = [&] {
            reading.release();
            proceed.acquire();
        };
        rendered = dsp::exportMixToWav(clips, output, dsp::WavFormat::Float32, masterGain, 1024, {},
                                       smart.masterReverb, {}, smart, style.intensity, style.bypass,
                                       48000);
    });
    if (reading.try_acquire_for(std::chrono::seconds(5))) {
        // The worker already opened the source. Unlink cannot revoke its open reader.
        std::error_code error;
        EXPECT_TRUE(std::filesystem::remove(input, error));
        EXPECT_NE(engine->masterPeaks()[0], 0.0F);
        engine->setTrackMixParams(0, 0.0F, 1.0F, true, false);
        engine->setTrackEqParams(0, {});
        engine->setMasterGain(0.0F);
        engine->setStyleIntensity(0.0F);
        engine->setStyleBypass(true);
        EXPECT_TRUE(engine->applyStylePreset({}, {}, reverb, false, false, 2, false));
        engine.reset();
    } else {
        ADD_FAILURE() << "Renderer did not reach its read gate";
    }
    proceed.release();
    worker.join();
    ASSERT_TRUE(rendered.ok) << rendered.error;
    dsp::WavReader wav;
    ASSERT_TRUE(wav.open(output));
    ASSERT_EQ(wav.readFrames(offline.data(), 128), 128U);
    float maxAbsError = 0.0F;
    for (std::size_t i = 0; i < live.size(); ++i)
        maxAbsError = std::max(maxAbsError, std::abs(live[i] - offline[i]));
    RecordProperty("maxAbsErrorTimes1e9", std::to_string(static_cast<double>(maxAbsError) * 1e9));
    EXPECT_LE(maxAbsError, 2e-6F);
}

TEST(JniValidation, RejectsMismatchedRequiredAndOptionalArrayLengths) {
    using daw::jni::validArrayShape;
    constexpr std::size_t maxClips = dsp::kMaxTracks * daw::AudioEngine::kMaxClipsPerTrack;
    EXPECT_TRUE(validArrayShape(3, maxClips, std::array{3, 3, 3}));
    EXPECT_FALSE(validArrayShape(3, maxClips, std::array{3, 2, 3}));
    EXPECT_FALSE(validArrayShape(3, maxClips, std::array{3, -1, 3}));
    EXPECT_FALSE(validArrayShape(-1, maxClips, std::array{-1}));
    EXPECT_FALSE(
        validArrayShape(maxClips + 1, maxClips, std::array{static_cast<int>(maxClips) + 1}));
}

TEST(JniValidation, ChecksIndexEnumsNumericsFrameOverflowAndRate) {
    using namespace daw::jni;
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    EXPECT_FALSE(validTrack(-1));
    EXPECT_FALSE(validTrack(dsp::kMaxTracks));
    EXPECT_TRUE(validTrack(dsp::kMaxTracks - 1));
    EXPECT_FALSE(validRole(-1));
    EXPECT_FALSE(validRole(7));
    EXPECT_TRUE(validRole(6));
    EXPECT_FALSE(allFinite(std::numeric_limits<float>::quiet_NaN(), 1.0F));
    EXPECT_FALSE(allFinite(1.0F, std::numeric_limits<double>::infinity()));
    EXPECT_TRUE(validGeometry(max - 1, max - 1, 1));
    EXPECT_FALSE(validGeometry(max - 1, 0, 2));
    EXPECT_FALSE(validGeometry(0, max - 1, 2));
    EXPECT_FALSE(validGeometry(0, 0, -1));
    EXPECT_TRUE(validWavRate(48000, 6));
    EXPECT_FALSE(validWavRate(0, 6));
    EXPECT_FALSE(validWavRate(-48000, 6));
    EXPECT_FALSE(validWavRate(std::numeric_limits<std::uint32_t>::max(), 6));
}

TEST_F(AudioEngineRecording, ReferenceRestartAndMetronomeSeekRenderDeterministically) {
    engine->playReferenceTone(440.0F, 100);
    std::array<float, 128> tone{}, restarted{};
    Streams::output->process(tone.data(), 64);
    engine->playReferenceTone(440.0F, 100);
    Streams::output->process(restarted.data(), 64);
    EXPECT_EQ(restarted, tone);
    EXPECT_GT(tone[2], 0.0F);
    engine->playReferenceTone(0.0F, 0);
    Streams::output->process(restarted.data(), 64);
    EXPECT_EQ(restarted, (std::array<float, 128>{}));

    engine->setMetronomeEnabled(true);
    ASSERT_TRUE(record(0));
    std::array<float, 128> click{};
    Streams::output->process(click.data(), 64);
    EXPECT_NE(click, (std::array<float, 128>{}));
    for (int i = 0; i < 20; ++i) {
        engine->setPlayheadFrames(12000);
        Streams::output->process(restarted.data(), 64);
        EXPECT_EQ(restarted, (std::array<float, 128>{}));
        engine->rewindTransport();
        Streams::output->process(restarted.data(), 64);
        EXPECT_EQ(restarted, click);
    }
    engine->playReferenceTone(880.0F, 100);
    Streams::output->process(restarted.data(), 64);
    capture(64);
    engine->stopRecording();
    dsp::WavReader wav;
    ASSERT_TRUE(wav.open((directory.path() / "take.wav").string()));
    std::array<float, 64> captured{};
    ASSERT_EQ(wav.readFrames(captured.data(), captured.size()), captured.size());
    for (const auto sample : captured)
        EXPECT_NEAR(sample, 0.25F, 2e-6F);
}

TEST_F(AudioEngineRecording, OutputFailureInvalidatesTelemetryAndIgnoresRetiredStream) {
    ASSERT_TRUE(engine->addTrackClip(0, 42, makeClip(48000), 0, 0, 0));
    ASSERT_TRUE(engine->startTransport());
    const auto retired = Streams::output;
    std::array<float, 128> pcm{};
    retired->process(pcm.data(), 64);
    EXPECT_GT(engine->masterPeaks()[0], 0.0F);
    EXPECT_GT(engine->trackPeaks()[0], 0.0F);
    dsp::ReductionFrame frame{};
    ASSERT_TRUE(engine->readTrackReductionFrame(0, engine->trackTelemetryGeneration(0), frame));
    engine->onErrorAfterClose(retired.get(), oboe::Result::ErrorDisconnected);
    EXPECT_TRUE(engine->hasOutputStreamError());
    EXPECT_FALSE(engine->isTransportActive());
    EXPECT_EQ(engine->masterPeaks()[0], 0.0F);
    EXPECT_EQ(engine->trackPeaks()[0], 0.0F);
    EXPECT_FALSE(engine->readTrackReductionFrame(0, engine->trackTelemetryGeneration(0), frame));
    EXPECT_FALSE(engine->readKeysReductionFrame(frame));
    ASSERT_TRUE(engine->startTransport());
    Streams::output->process(pcm.data(), 64);
    engine->onErrorAfterClose(retired.get(), oboe::Result::ErrorDisconnected);
    EXPECT_FALSE(engine->hasOutputStreamError());
    EXPECT_TRUE(engine->isTransportActive());
    EXPECT_GT(engine->masterPeaks()[0], 0.0F);
    EXPECT_GT(engine->trackPeaks()[0], 0.0F);
    engine->stopTransport();
    EXPECT_EQ(engine->masterPeaks()[0], 0.0F);
}

TEST_F(AudioEngineRecording, ConcurrentToneCommandsKeepFrequencyAndDurationTogether) {
    using Block = std::array<float, 256>;
    auto render = [&] {
        Block block{};
        Streams::output->process(block.data(), 128);
        return block;
    };
    engine->playReferenceTone(440.0F, 1);
    const auto a = render();
    engine->playReferenceTone(1200.0F, 2);
    const auto b = render();
    ASSERT_NE(a, b);
    EXPECT_NE(a[2], 0.0F);
    EXPECT_EQ(a[96], 0.0F);
    EXPECT_NE(b[96], 0.0F);
    EXPECT_EQ(b[192], 0.0F);
    std::atomic<bool> run{true};
    std::thread control([&] {
        while (run.load()) {
            engine->playReferenceTone(440.0F, 1);
            engine->playReferenceTone(1200.0F, 2);
            engine->playReferenceTone(0.0F, 0);
        }
    });
    for (int i = 0; i < 4096; ++i) {
        const auto pcm = render();
        EXPECT_TRUE(pcm == a || pcm == b || pcm == Block{});
    }
    run.store(false);
    control.join();
}

TEST_F(AudioEngineRecording, RetireAndStopWhileOutputBlockIsAboutToPublish) {
    const auto path = makeClip(48000);
    ASSERT_TRUE(engine->addTrackClip(0, 42, path, 0, 0, 0));
    ASSERT_TRUE(engine->startTransport());
    const auto stream = Streams::output;
    const auto ownerA = engine->trackTelemetryGeneration(0);
    std::array<float, 128> pcm{};
    daw::test::beforeOutputTelemetry = pauseTelemetry;
    std::thread oldBlock([&] { stream->process(pcm.data(), 64); });
    telemetryEntered.acquire();
    engine->retireTrack(0);
    const bool added = engine->addTrackClip(0, 43, path, 0, 1584, 1584);
    const auto ownerB = engine->trackTelemetryGeneration(0);
    resumeTelemetry.release();
    oldBlock.join();
    daw::test::beforeOutputTelemetry = nullptr;

    ASSERT_TRUE(added);
    ASSERT_NE(ownerA, ownerB);
    dsp::ReductionFrame frame{};
    EXPECT_FALSE(engine->readTrackReductionFrame(0, ownerA, frame));
    EXPECT_FALSE(engine->readTrackReductionFrame(0, ownerB, frame));
    EXPECT_EQ(engine->trackPeaks()[0], 0.0F);
    stream->process(pcm.data(), 64);
    EXPECT_TRUE(engine->readTrackReductionFrame(0, ownerB, frame));
    EXPECT_GT(engine->trackPeaks()[0], 0.0F);

    daw::test::beforeOutputTelemetry = pauseTelemetry;
    std::thread lastBlock([&] { stream->process(pcm.data(), 64); });
    telemetryEntered.acquire();
    std::thread stop([&] { engine->stopTransport(); });
    while (engine->isTransportActive())
        std::this_thread::yield();
    resumeTelemetry.release();
    lastBlock.join();
    stop.join();
    EXPECT_EQ(engine->masterPeaks()[0], 0.0F);
    EXPECT_EQ(engine->trackPeaks()[0], 0.0F);
    EXPECT_FALSE(engine->readTrackReductionFrame(0, ownerB, frame));
}

TEST_F(AudioEngineRecording, OutputXRunsComeFromTheDeviceNotTimelineSilence) {
    EXPECT_EQ(engine->outputXRunCount(), -1);
    ASSERT_TRUE(engine->startTransport());
    std::array<float, 128> pcm{};
    Streams::output->process(pcm.data(), 64);
    EXPECT_EQ(engine->outputXRunCount(), 0);
    ASSERT_TRUE(engine->addTrackClip(0, 42, makeClip(48000), 1024, 0, 0));
    Streams::output->process(pcm.data(), 64);
    EXPECT_EQ(engine->outputXRunCount(), 0);
    Streams::output->xruns = 1;
    EXPECT_EQ(engine->outputXRunCount(), 1);
    Streams::output->xruns.reset();
    EXPECT_EQ(engine->outputXRunCount(), -1);
}

TEST_F(AudioEngineRecording, DisconnectRejectsTakeWithCapturedAudio) {
    ASSERT_TRUE(record(0));
    capture(64);
    // Wait for one written block, so disconnect is tested with a partial WAV.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (engine->recordedFrames() == 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    ASSERT_EQ(engine->recordedFrames(), 64);
    engine->onErrorBeforeClose(Streams::input.get(), oboe::Result::ErrorDisconnected);
    engine->stopRecording();
    expectFailure("disconnected", 64, 64);
}

TEST_F(AudioEngineRecording, DisconnectBeforeCaptureKeepsFirstErrorAndAllowsNextTake) {
    dsp::test::beforeWavFlush = failIo;
    ASSERT_TRUE(record(0));
    const auto retiredInput = Streams::input;
    engine->onErrorBeforeClose(retiredInput.get(), oboe::Result::ErrorDisconnected);
    engine->stopRecording();
    expectFailure("disconnected", 0, 0);
    dsp::test::beforeWavFlush = nullptr;
    ASSERT_TRUE(record(0));
    engine->onErrorBeforeClose(retiredInput.get(), oboe::Result::ErrorDisconnected);
    capture(64);
    engine->stopRecording();
    EXPECT_TRUE(engine->recordingError().empty());
    EXPECT_EQ(engine->recordedFrames(), 64);
}

TEST_F(AudioEngineRecording, ShortCaptureWriteRejectsTakeAndCountsLostFrames) {
    dsp::test::beforeWavWrite = [](std::ostream &) {
        writeEntered.release();
        resumeWrite.acquire();
    };
    ASSERT_TRUE(record(0));
    capture(64);
    if (!writeEntered.try_acquire_for(std::chrono::seconds(2))) {
        resumeWrite.release();
        FAIL() << "Writer did not consume the first block";
    }
    constexpr int capacity = 1 << 20;
    capture(capacity + 16);
    resumeWrite.release();
    engine->stopRecording();
    expectFailure("overflow", capacity + 64, 64, 16);
}

TEST_F(AudioEngineRecording, WriteFailureRejectsTake) {
    dsp::test::beforeWavWrite = failIo;
    ASSERT_TRUE(record(0));
    capture(4096);
    engine->stopRecording();
    expectFailure("could not write", 4096, 0);
}

TEST_F(AudioEngineRecording, CloseFailureRejectsTake) {
    dsp::test::beforeWavFlush = failIo;
    ASSERT_TRUE(record(0));
    capture(64);
    engine->stopRecording();
    expectFailure("finalize WAV", 64, 64);
}

TEST_F(AudioEngineRecording, OpenFailureDoesNotTouchExistingWav) {
    const auto existing = makeClip(48000);
    const auto size = std::filesystem::file_size(existing);
    EXPECT_FALSE(recordAt(existing));
    EXPECT_NE(engine->recordingError().find("open a new WAV"), std::string::npos);
    EXPECT_EQ(std::filesystem::file_size(existing), size);
    EXPECT_FALSE(recordAt(directory.path() / "missing" / "take.wav"));
    EXPECT_NE(engine->recordingError().find("open a new WAV"), std::string::npos);
}

TEST_F(AudioEngineRecording, CleanupFailureIsReportedAndDoesNotAcceptTake) {
    const auto path = directory.path() / "take.wav";
    auto ownedWav = path;
    ownedWav += ".original";
    ASSERT_TRUE(record(0));
    // Simulate a directory entry that can no longer be removed by the engine.
    std::filesystem::rename(path, ownedWav);
    std::filesystem::create_directory(path);
    std::ofstream(path / "keep") << "unrelated";
    engine->stopRecording();
    EXPECT_NE(engine->recordingError().find("no audio"), std::string::npos);
    EXPECT_NE(engine->recordingError().find("could not remove failed WAV"), std::string::npos);
    EXPECT_TRUE(std::filesystem::exists(path / "keep"));
}

TEST_F(AudioEngineRecording, StopDrainsOnlyInputToProjectRatePcm24) {
    ASSERT_TRUE(engine->addTrackClip(0, 42, makeClip(48000), 0, 0, 3168));
    engine->setMetronomeEnabled(true);
    ASSERT_TRUE(engine->startTransport());
    ASSERT_TRUE(record(0));
    std::array<float, 128> output{};
    Streams::output->process(output.data(), 64);
    EXPECT_NE(output.front(), 0);
    capture(65);
    engine->stopRecording();
    EXPECT_TRUE(engine->recordingError().empty());
    EXPECT_EQ(engine->acceptedCaptureFrames(), 65);
    EXPECT_EQ(engine->recordedFrames(), 65);
    EXPECT_EQ(engine->lostCaptureFrames(), 0);
    const auto path = directory.path() / "take.wav";
    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(path));
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.totalFrames(), 65U);
    EXPECT_EQ(reader.channels(), 1U);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Pcm24);
    EXPECT_EQ(std::filesystem::file_size(path), 240U);
    std::array<float, 65> pcm{};
    ASSERT_EQ(reader.readFrames(pcm.data(), pcm.size()), pcm.size());
    for (const float sample : pcm)
        EXPECT_FLOAT_EQ(sample, 0.25F);
    const auto payload = daw::AudioEngine::decodeClip(path.string());
    ASSERT_TRUE(payload);
    EXPECT_EQ(payload->totalFrames, pcm.size());
    EXPECT_TRUE(std::ranges::equal(payload->samples, pcm));
}

TEST_F(AudioEngineRecording, EmptyTakeIsRejected) {
    ASSERT_TRUE(record(0));
    engine->stopRecording();
    expectFailure("no audio", 0, 0);
}

TEST_F(AudioEngineRecording, IncompatibleLiveClipPreservesExistingClip) {
    ASSERT_TRUE(engine->addTrackClip(0, 42, makeClip(48000), 0, 0, 3168));
    ASSERT_TRUE(engine->startTransport());
    EXPECT_FALSE(engine->addTrackClip(0, 42, makeClip(44100), 0, 0, 3168));
    EXPECT_FALSE(engine->addTrackClip(0, 43, makeClip(44100), 0, 0, 3168));
    std::array<float, 128> block{};
    Streams::output->process(block.data(), 64);
    EXPECT_NEAR(block.front(), 0.125 / std::sqrt(2.0), 1e-5);
    EXPECT_EQ(engine->playheadFrames(), 64);
}

TEST_F(AudioEngineRecording, ActualInputRateMismatchLeavesPlaybackRunning) {
    ASSERT_TRUE(engine->startTransport());
    const auto output = Streams::output;
    std::array<float, 256> block{};
    output->process(block.data(), 128);
    Streams::actualInputRate = 44100;
    EXPECT_FALSE(record(0));
    EXPECT_TRUE(output->started);
    EXPECT_EQ(Streams::output, output);
    EXPECT_EQ(engine->playheadFrames(), 128);
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "take.wav"));
}

TEST_F(AudioEngineRecording, ActualOutputRateMismatchRejectsMonitorAndPlayback) {
    Streams::actualOutputRate = 44100;
    engine->setPlayheadFrames(1234);
    EXPECT_FALSE(record(1000));
    EXPECT_FALSE(Streams::output->started);
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "take.wav"));
    EXPECT_EQ(engine->playheadFrames(), 1234);
    EXPECT_FALSE(engine->startTransport());
    EXPECT_EQ(engine->playheadFrames(), 1234);
}

TEST_F(AudioEngineRecording, OutputTimestampAloneIsNeverAutomaticCalibration) {
    ASSERT_TRUE(record(1000));
    Streams::output->timestamp = oboe::AudioStream::Timestamp{0, 1};
    engine->setManualLatencyOffsetMs(1.0F);
    EXPECT_DOUBLE_EQ(engine->estimatedLatencyMs(), 1.0);
    EXPECT_FALSE(engine->autoLatencyAvailable());
    EXPECT_EQ(engine->totalLatencyOffsetFrames(), 48);
}

TEST_F(AudioEngineRecording, PlacesFirstCapturedFrameAndFreezesPlacementAtStop) {
    engine->setPlayheadFrames(2000);
    ASSERT_TRUE(engine->startTransport());
    std::array<float, 256 * 2> block{};
    Streams::output->process(block.data(), 256);
    ASSERT_TRUE(record(416));
    Streams::output->process(block.data(), 128);
    Streams::input->process(block.data(), 64);
    timespec now{};
    ASSERT_EQ(clock_gettime(CLOCK_MONOTONIC, &now), 0);
    const auto t = static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec - 20'000'000;
    Streams::input->timestamp = oboe::AudioStream::Timestamp{0, t + 2'000'000};
    Streams::output->timestamp = oboe::AudioStream::Timestamp{0, t};
    engine->setManualLatencyOffsetMs(1);
    EXPECT_GT(engine->estimatedLatencyMs(), 0);
    EXPECT_TRUE(engine->autoLatencyAvailable());
    EXPECT_EQ(engine->autoLatencyOffsetFrames(), 288);
    EXPECT_EQ(engine->recordingClipStartFrame(), 2048);
    engine->stopRecording();
    EXPECT_FALSE(engine->autoLatencyAvailable());
    EXPECT_EQ(engine->recordingClipStartFrame(), 2048);
    EXPECT_EQ(engine->recordedFrames(), 64);

    ASSERT_TRUE(recordAt(directory.path() / "second.wav"));
    Streams::output->process(block.data(), 128);
    Streams::input->process(block.data(), 64);
    EXPECT_DOUBLE_EQ(engine->estimatedLatencyMs(), 1.0);
    EXPECT_FALSE(engine->autoLatencyAvailable());
    EXPECT_EQ(engine->recordingClipStartFrame(), 2464);
}

TEST_F(AudioEngineRecording, StoppedRecordAndRewindUseSeparateClockGenerations) {
    ASSERT_TRUE(record(100));
    EXPECT_EQ(engine->playheadFrames(), 100);
    std::array<float, 256 * 2> block{};
    Streams::output->process(block.data(), 256);
    Streams::input->process(block.data(), 64);
    timespec now{};
    ASSERT_EQ(clock_gettime(CLOCK_MONOTONIC, &now), 0);
    const auto t = static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec - 20'000'000;
    Streams::input->timestamp = oboe::AudioStream::Timestamp{0, t + 5'000'000};
    Streams::output->timestamp = oboe::AudioStream::Timestamp{0, t};
    engine->setManualLatencyOffsetMs(-1);
    EXPECT_LT(engine->estimatedLatencyMs(), 0);
    EXPECT_EQ(engine->recordingClipStartFrame(), 388);
    engine->rewindTransport();
    EXPECT_FALSE(engine->autoLatencyAvailable());
    Streams::output->process(block.data(), 128);
    EXPECT_EQ(engine->playheadFrames(), 128);
    EXPECT_DOUBLE_EQ(engine->estimatedLatencyMs(), -1.0);
    EXPECT_EQ(engine->recordingClipStartFrame(), 148);
}

TEST_F(AudioEngineRecording, RouteChangeAndDisconnectClearLiveCalibration) {
    ASSERT_TRUE(record(1000));
    std::array<float, 192 * 2> block{};
    Streams::output->process(block.data(), 192);
    Streams::input->process(block.data(), 192);
    timespec now{};
    ASSERT_EQ(clock_gettime(CLOCK_MONOTONIC, &now), 0);
    const auto t = static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec - 20'000'000;
    Streams::input->timestamp = oboe::AudioStream::Timestamp{0, t + 2'000'000};
    Streams::output->timestamp = oboe::AudioStream::Timestamp{0, t};
    EXPECT_DOUBLE_EQ(engine->estimatedLatencyMs(), -2.0);
    EXPECT_TRUE(engine->autoLatencyAvailable());
    EXPECT_EQ(engine->recordingClipStartFrame(), 1096);
    Streams::output->device = 2;
    EXPECT_DOUBLE_EQ(engine->estimatedLatencyMs(), 0.0);
    EXPECT_FALSE(engine->autoLatencyAvailable());
    EXPECT_EQ(engine->recordingClipStartFrame(), 1000);
    engine->onErrorAfterClose(Streams::input.get(), oboe::Result::OK);
    EXPECT_FALSE(engine->autoLatencyAvailable());
}
} // namespace
