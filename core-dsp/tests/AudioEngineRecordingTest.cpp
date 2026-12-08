#include "AudioEngine.h"
#include "TemporaryPath.h"
#include "dsp/WavFile.h"

#include <oboe/AudioStreamBuilder.h>

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <memory>

namespace {
using Streams = oboe::AudioStreamBuilder;

class AudioEngineRecording : public testing::Test {
  protected:
    void SetUp() override {
        Streams::actualInputRate = 0;
        Streams::actualOutputRate = 0;
        engine = std::make_unique<daw::AudioEngine>();
    }

    void TearDown() override {
        engine.reset();
        Streams::input.reset();
        Streams::output.reset();
    }

    bool record(std::int64_t requestedFrame) {
        return engine->startRecording((directory.path() / "take.wav").string(),
                                      dsp::InputSource::MonoIn1, 1, 0, false, 1, requestedFrame);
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

    ASSERT_TRUE(record(0));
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
