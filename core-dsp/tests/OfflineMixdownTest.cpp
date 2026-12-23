#include "dsp/OfflineMixdown.h"
#include "TemporaryPath.h"
#include "dsp/StereoReverb.h"
#include "dsp/WavFile.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace dsp::test {
extern thread_local std::function<void()> beforeNextPcmRead;
}

constexpr float kPi = 3.14159265358979323846f;

namespace {

class TemporaryWavFile {
  public:
    TemporaryWavFile() : directory_("android_daw_mixdown"), path_(directory_.path() / "file.wav") {}

    const std::filesystem::path &path() const noexcept { return path_; }
    std::string pathString() const { return path_.string(); }

  private:
    dsp::test::UniqueTempDirectory directory_;
    std::filesystem::path path_;
};

void writeMonoWav(const std::filesystem::path &path, std::uint32_t sampleRate,
                  const std::vector<float> &samples, dsp::WavFormat format) {
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(path, sampleRate, 1, format));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size()));
    ASSERT_TRUE(writer.close());
}

void writeStereoWav(const std::filesystem::path &path, std::uint32_t sampleRate,
                    const std::vector<float> &samples, dsp::WavFormat format) {
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(path, sampleRate, 2, format));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size() / 2));
    ASSERT_TRUE(writer.close());
}

std::vector<float> readWavAllFrames(const std::filesystem::path &path) {
    dsp::WavReader reader;
    if (!reader.open(path)) {
        return {};
    }
    std::vector<float> result(reader.totalFrames() * reader.channels());
    const std::size_t framesRead = reader.readFrames(result.data(), reader.totalFrames());
    if (framesRead != reader.totalFrames()) {
        return {};
    }
    return result;
}

void assertFramesNear(const std::vector<float> &expected, const std::vector<float> &actual,
                      float eps = 1e-4f) {
    ASSERT_EQ(expected.size(), actual.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_NEAR(expected[i], actual[i], eps) << "at frame " << i;
    }
}

float peakOfVector(const std::vector<float> &data) {
    float peak = 0.0f;
    for (const float s : data) {
        peak = std::max(peak, std::abs(s));
    }
    return peak;
}

std::string readFileBytes(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

} // namespace

TEST(OfflineMixdownTest, ExportFailsOnUnexpectedShortRead) {
    TemporaryWavFile input;
    TemporaryWavFile output;
    constexpr std::size_t blockSize = 4096;
    constexpr std::size_t inputFrames = 2 * blockSize;
    constexpr std::size_t availableFrames = blockSize + 1;
    const std::vector<float> samples(inputFrames * 2, 0.25f);
    ASSERT_NO_FATAL_FAILURE(writeStereoWav(input.path(), 48000, samples, dsp::WavFormat::Float32));

    dsp::MixdownTrackSpec track{input.pathString(), {}};
    // Truncate after open has validated the header, without a scheduling race.
    dsp::test::beforeNextPcmRead = [&] {
        std::filesystem::resize_file(input.path(), 44 + availableFrames * 2 * sizeof(float));
    };
    const auto result = dsp::exportMixToWav(std::span(&track, 1), output.pathString(),
                                            dsp::WavFormat::Float32, 1.0f, blockSize);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("read 1 of 4096 requested frames after writing 4096"),
              std::string::npos);
    EXPECT_EQ(result.framesWritten, 0u);
    EXPECT_FALSE(std::filesystem::exists(output.path()));
    if (result.ok) {
        const auto rendered = readWavAllFrames(output.path());
        ASSERT_EQ(rendered.size(), samples.size());
        ADD_FAILURE() << "Published " << result.framesWritten << " frames after reading only "
                      << availableFrames
                      << "; last available sample = " << rendered[(availableFrames - 1) * 2]
                      << ", first missing sample = " << rendered[availableFrames * 2];
    }
}

TEST(OfflineMixdownTest, M5RangeStartingAfterSnapshotIsRejectedBeforeResourceLookup) {
    TemporaryWavFile input;
    TemporaryWavFile output;
    const std::vector<float> samples(400, 0.25f);
    ASSERT_NO_FATAL_FAILURE(writeMonoWav(input.path(), 48000, samples, dsp::WavFormat::Float32));
    const dsp::MixdownTrackSpec track{input.pathString(), {}};
    dsp::M5ExportSnapshot snapshot;
    snapshot.valid = true;
    snapshot.generation = 1;
    snapshot.identity.project = snapshot.identity.sourceRevision = snapshot.identity.request = 1;
    snapshot.identity.endSample = snapshot.endSample = 100;
    snapshot.config.enabled = true;
    const auto result =
        dsp::exportMixToWav(std::span(&track, 1), output.pathString(), dsp::WavFormat::Float32,
                            1.0f, 64, {}, {}, {false, 200, 300}, {}, 1.0f, false, 48000, &snapshot);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "M5 preparation does not cover the export range");
    EXPECT_EQ(result.requested, dsp::ExportProcessing::M5);
    EXPECT_EQ(result.effective, dsp::ExportProcessing::None);
    EXPECT_EQ(result.fallbackReason, dsp::m5::M5PathStatus::Missing);
    EXPECT_FALSE(std::filesystem::exists(output.path()));
}

TEST(OfflineMixdownTest, VoiceProfileExportRequiresMatchingPreparedDecisionTimeline) {
    TemporaryWavFile input;
    TemporaryWavFile output;
    const std::vector<float> samples(400, 0.25f);
    ASSERT_NO_FATAL_FAILURE(writeMonoWav(input.path(), 48000, samples, dsp::WavFormat::Float32));
    const dsp::MixdownTrackSpec track{input.pathString(), {}};
    dsp::M5ExportSnapshot snapshot;
    snapshot.valid = true;
    snapshot.generation = 1;
    snapshot.identity.project = snapshot.identity.sourceRevision = snapshot.identity.request = 1;
    snapshot.identity.endSample = snapshot.endSample = 400;
    snapshot.identity.sampleRate = 48000;
    snapshot.config.enabled = true;
    snapshot.config.voiceProfile.enabled = true;
    auto result =
        dsp::exportMixToWav(std::span(&track, 1), output.pathString(), dsp::WavFormat::Float32,
                            1.0f, 64, {}, {}, {}, {}, 1.0f, false, 48000, &snapshot);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "M5 export resources are unavailable");

    snapshot.voiceDecisions = std::make_shared<const dsp::m5::VoiceProfileDecisionTimeline>();
    result = dsp::exportMixToWav(std::span(&track, 1), output.pathString(), dsp::WavFormat::Float32,
                                 1.0f, 64, {}, {}, {}, {}, 1.0f, false, 48000, &snapshot);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "M5 export resources are unavailable");
}

TEST(OfflineMixdownTest, M5PdcKeepsBothRangeBoundaryImpulses) {
    TemporaryWavFile input;
    TemporaryWavFile cache;
    TemporaryWavFile output;
    constexpr std::int64_t begin = 613;
    constexpr std::int64_t count = 91;
    constexpr auto end = begin + count;
    std::vector<float> samples(2 * (end + 1), 0.0F);
    samples[2 * (begin - 1)] = samples[2 * end] = 0.75F;
    samples[2 * begin] = samples[2 * begin + 1] = 0.5F;
    samples[2 * (end - 1)] = samples[2 * (end - 1) + 1] = -0.25F;
    ASSERT_NO_FATAL_FAILURE(writeStereoWav(input.path(), 48000, samples, dsp::WavFormat::Float32));
    dsp::MixdownTrackSpec track{input.pathString(), {}};
    dsp::M5ExportSnapshot snapshot;
    snapshot.valid = true;
    snapshot.generation = 1;
    snapshot.identity.project = snapshot.identity.sourceRevision = snapshot.identity.request = 1;
    snapshot.identity.endSample = snapshot.endSample = end;
    snapshot.config.enabled = true;
    snapshot.config.requireModulation = snapshot.config.requireHarmonic = false;
    snapshot.config.glue = {.enabled = true, .mix = 0.0};
    auto store = dsp::m5::M5PcmStore::create(cache.path(), {snapshot.identity, 1, 2, 64, 0, end});
    ASSERT_TRUE(store.append(std::vector<float>(2 * end)));
    ASSERT_TRUE(store.finalize());
    snapshot.bass = std::make_shared<const dsp::m5::M5PcmStore>(std::move(store));

    for (int latency : {0, 47, 59}) {
        SCOPED_TRACE(latency);
        snapshot.config.microDetune.enabled = latency == 59;
        for (std::size_t block : {13u, 47u, 257u}) {
            SCOPED_TRACE(block);
            const auto result = dsp::exportMixToWav(
                std::span(&track, 1), output.pathString(), dsp::WavFormat::Float32, 1.0F, block, {},
                {}, {false, begin, end}, {}, 1.0F, false, 48000, latency ? &snapshot : nullptr);
            ASSERT_TRUE(result.ok) << result.error;
            ASSERT_EQ(result.framesWritten, count);
            const auto audio = readWavAllFrames(output.path());
            ASSERT_EQ(audio.size(), 2 * count);
            for (std::size_t frame = 0; frame < count; ++frame) {
                const auto inputSample = frame == 0 ? 0.5F : frame == count - 1 ? -0.25F : 0.0F;
                const auto expected = inputSample * std::sqrt(0.5F);
                EXPECT_FLOAT_EQ(audio[2 * frame], expected) << frame;
                EXPECT_FLOAT_EQ(audio[2 * frame + 1], expected) << frame;
            }
        }
    }

    track.lengthFrames = end;
    snapshot.config.microDetune.enabled = true;
    const auto clamped = dsp::exportMixToWav(
        std::span(&track, 1), output.pathString(), dsp::WavFormat::Float32, 1.0F, 47, {}, {},
        {false, begin, end + 1000}, {}, 1.0F, false, 48000, &snapshot);
    ASSERT_TRUE(clamped.ok) << clamped.error;
    EXPECT_EQ(clamped.effective, dsp::ExportProcessing::M5);
    EXPECT_EQ(clamped.framesWritten, count);
    track.lengthFrames = 0;

    track.reverbSend = 1.0F;
    dsp::SmartReverbParams reverb;
    reverb.enabled = true;
    for (bool withDetune : {false, true}) {
        snapshot.config.microDetune.enabled = withDetune;
        const auto result = dsp::exportMixToWav(
            std::span(&track, 1), output.pathString(), dsp::WavFormat::Float32, 1.0F, 13, {}, {},
            {false, begin, end}, reverb, 1.0F, false, 48000, &snapshot);
        ASSERT_TRUE(result.ok) << result.error;
        ASSERT_GT(result.framesWritten, count);
        EXPECT_LE(result.framesWritten, count + 3 * 48000);
        const auto audio = readWavAllFrames(output.path());
        EXPECT_FLOAT_EQ(audio[0], 0.5F * std::sqrt(0.5F));
        EXPECT_FLOAT_EQ(audio[2 * (count - 1)], -0.25F * std::sqrt(0.5F));
        EXPECT_TRUE(std::any_of(audio.begin() + 2 * count, audio.end(),
                                [](float sample) { return std::abs(sample) > 0.000251188643F; }));
    }
}

TEST(OfflineMixdownTest, M5ExportValidatesHalfOpenWindowAndLeavesExistingDestination) {
    TemporaryWavFile input;
    TemporaryWavFile output;
    const std::vector<float> samples(400, 0.25f);
    ASSERT_NO_FATAL_FAILURE(writeMonoWav(input.path(), 48000, samples, dsp::WavFormat::Float32));
    ASSERT_NO_FATAL_FAILURE(writeMonoWav(output.path(), 48000, samples, dsp::WavFormat::Float32));
    const auto original = readFileBytes(output.path());
    const dsp::MixdownTrackSpec track{input.pathString(), {}};
    dsp::M5ExportSnapshot snapshot;
    snapshot.valid = true;
    snapshot.generation = 1;
    snapshot.identity.project = snapshot.identity.sourceRevision = snapshot.identity.request = 1;
    snapshot.identity.startSample = snapshot.startSample = 20;
    snapshot.identity.endSample = snapshot.endSample = 100;
    snapshot.config.enabled = true;
    using Reason = dsp::m5::M5PathStatus;
    struct Case {
        dsp::ExportRange range;
        Reason reason;
    };
    const std::array cases{
        Case{{false, 19, 99}, Reason::Missing},  Case{{false, 20, 100}, Reason::Missing},
        Case{{false, 99, 100}, Reason::Missing}, Case{{false, 100, 101}, Reason::Missing},
        Case{{false, 20, 101}, Reason::Missing}, Case{{false, 20, INT64_MAX}, Reason::Missing},
        Case{{true, 0, 0}, Reason::Missing},     Case{{false, 20, 20}, Reason::Invalid},
        Case{{false, 20, -1}, Reason::Invalid},  Case{{false, -1, 100}, Reason::Invalid},
        Case{{false, 400, 0}, Reason::Invalid}};
    for (const auto &scenario : cases) {
        SCOPED_TRACE(scenario.range.startFrame);
        const auto result = dsp::exportMixToWav(std::span(&track, 1), output.pathString(),
                                                dsp::WavFormat::Float32, 1.0f, 64, {}, {},
                                                scenario.range, {}, 1.0f, false, 48000, &snapshot);
        EXPECT_FALSE(result.ok);
        EXPECT_EQ(result.effective, dsp::ExportProcessing::None);
        EXPECT_EQ(result.fallbackReason, scenario.reason);
        EXPECT_EQ(readFileBytes(output.path()), original);
    }
}

TEST(OfflineMixdownTest, FailedExportPreservesExistingDestination) {
    TemporaryWavFile input;
    TemporaryWavFile output;
    constexpr std::size_t blockSize = 4096;
    constexpr std::size_t inputFrames = 2 * blockSize;
    constexpr auto inputFormat = dsp::WavFormat::Float32;
    const auto outputDirectory = output.path().parent_path();
    const std::array<dsp::MixdownTrackSpec, 1> tracks{{{input.pathString(), {}}}};

    std::vector<float> samples(inputFrames * 2, 0.25f);
    std::fill(samples.begin() + blockSize * 2, samples.end(), -0.5f);
    for (const auto format : {dsp::WavFormat::Float32, dsp::WavFormat::Pcm24}) {
        SCOPED_TRACE(static_cast<int>(format));
        ASSERT_NO_FATAL_FAILURE(writeStereoWav(output.path(), 44100, {0.75f, -0.75f}, format));
        const auto oldBytes = readFileBytes(output.path());
        ASSERT_FALSE(oldBytes.empty());
        ASSERT_NO_FATAL_FAILURE(writeStereoWav(input.path(), 48000, samples, inputFormat));

        dsp::test::beforeNextPcmRead = [&] {
            std::filesystem::resize_file(input.path(), 44 + (blockSize + 1) * 2 * sizeof(float));
        };
        const auto failed =
            dsp::exportMixToWav(tracks, output.pathString(), format, 1.0f, blockSize);
        EXPECT_FALSE(failed.ok);
        EXPECT_NE(failed.error.find("read 1 of 4096 requested frames after writing 4096"),
                  std::string::npos);
        EXPECT_EQ(failed.framesWritten, 0u);
        EXPECT_EQ(readFileBytes(output.path()), oldBytes);
        EXPECT_EQ(std::distance(std::filesystem::directory_iterator(outputDirectory),
                                std::filesystem::directory_iterator{}),
                  1);

        ASSERT_NO_FATAL_FAILURE(writeStereoWav(input.path(), 48000, samples, inputFormat));
        const auto replaced =
            dsp::exportMixToWav(tracks, output.pathString(), format, 1.0f, blockSize);
        ASSERT_TRUE(replaced.ok) << replaced.error;
        EXPECT_EQ(replaced.framesWritten, inputFrames);
        dsp::WavReader reader;
        ASSERT_TRUE(reader.open(output.path()));
        EXPECT_EQ(reader.sampleRate(), 48000u);
        EXPECT_EQ(reader.channels(), 2u);
        EXPECT_EQ(reader.format(), format);
        EXPECT_EQ(reader.totalFrames(), inputFrames);
        std::vector<float> rendered(samples.size());
        ASSERT_EQ(reader.readFrames(rendered.data(), inputFrames), inputFrames);
        std::vector<float> expected(samples.size(), 0.176776695f);
        std::fill(expected.begin() + blockSize * 2, expected.end(), -0.353553391f);
        assertFramesNear(expected, rendered, 2e-7f);
        EXPECT_EQ(std::distance(std::filesystem::directory_iterator(outputDirectory),
                                std::filesystem::directory_iterator{}),
                  1);
    }
}

TEST(OfflineMixdownTest, CancelledExportStopsBetweenBlocksAndPreservesDestination) {
    TemporaryWavFile input;
    TemporaryWavFile output;
    constexpr auto format = dsp::WavFormat::Float32;
    const std::vector<float> samples(128, 0.25F);
    ASSERT_NO_FATAL_FAILURE(writeMonoWav(input.path(), 48000, samples, format));
    ASSERT_NO_FATAL_FAILURE(writeMonoWav(output.path(), 48000, {0.75F}, format));
    const auto original = readFileBytes(output.path());
    const dsp::MixdownTrackSpec track{input.pathString(), {}};
    std::atomic_bool cancelled{false};
    dsp::test::beforeNextPcmRead = [&] { cancelled.store(true); };

    const auto result =
        dsp::exportMixToWav(std::span(&track, 1), output.pathString(), format, 1.0F, 64, {}, {}, {},
                            {}, 1.0F, false, 48000, nullptr, &cancelled);

    EXPECT_TRUE(cancelled.load());
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "Export cancelled");
    EXPECT_EQ(result.framesWritten, 0U);
    EXPECT_EQ(readFileBytes(output.path()), original);
}

TEST(OfflineMixdownTest, EmptyTrackListReturnsError) {
    TemporaryWavFile output;
    std::vector<dsp::MixdownTrackSpec> tracks;

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Pcm24);

    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.framesWritten, 0U);
    EXPECT_EQ(result.peakLinear, 0.0f);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, SampleRateMismatchReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 44100, {0.5f, -0.5f}, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, {0.25f, -0.25f}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}},
                                                 {track2.pathString(), {1.0f, 0.0f, false, false}}};

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Pcm24);

    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.framesWritten, 0U);
    EXPECT_FALSE(result.error.empty());
    EXPECT_NE(result.error.find("Sample rate mismatch"), std::string::npos);
}

TEST(OfflineMixdownTest, MonoPlusStereoDifferentLengthsPcm24) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    std::vector<float> monoSamples = {0.5f, -0.25f, 0.125f, -0.125f};
    writeMonoWav(track1.path(), 48000, monoSamples, dsp::WavFormat::Pcm24);

    std::vector<float> stereoSamples = {0.25f,     0.25f,     -0.125f,     -0.125f,
                                        0.0625f,   0.0625f,   -0.03125f,   -0.03125f,
                                        0.015625f, 0.015625f, -0.0078125f, -0.0078125f};
    writeStereoWav(track2.path(), 48000, stereoSamples, dsp::WavFormat::Pcm24);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}},
                                                 {track2.pathString(), {1.0f, 0.0f, false, false}}};

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Pcm24, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 6U);
    EXPECT_GT(result.peakLinear, 0.0f);

    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 12U);

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(output.path()));
    EXPECT_EQ(reader.channels(), 2U);
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Pcm24);
    EXPECT_EQ(reader.totalFrames(), 6U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);

    const float frame0Expected = (0.5f + 0.25f) * centerGain;
    assertFramesNear(std::vector<float>{frame0Expected, frame0Expected},
                     std::vector<float>{outputSamples[0], outputSamples[1]});

    const float frame3Expected = (-0.125f + -0.03125f) * centerGain;
    assertFramesNear(std::vector<float>{frame3Expected, frame3Expected},
                     std::vector<float>{outputSamples[6], outputSamples[7]});

    const float frame4Expected = 0.015625f * centerGain;
    assertFramesNear(std::vector<float>{frame4Expected, frame4Expected},
                     std::vector<float>{outputSamples[8], outputSamples[9]});

    const float frame5Expected = -0.0078125f * centerGain;
    assertFramesNear(std::vector<float>{frame5Expected, frame5Expected},
                     std::vector<float>{outputSamples[10], outputSamples[11]});
}

TEST(OfflineMixdownTest, MonoPlusStereoDifferentLengthsFloat32) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    std::vector<float> monoSamples = {0.5f, -0.25f, 0.125f, -0.125f};
    writeMonoWav(track1.path(), 48000, monoSamples, dsp::WavFormat::Float32);

    std::vector<float> stereoSamples = {0.25f,     0.25f,     -0.125f,     -0.125f,
                                        0.0625f,   0.0625f,   -0.03125f,   -0.03125f,
                                        0.015625f, 0.015625f, -0.0078125f, -0.0078125f};
    writeStereoWav(track2.path(), 48000, stereoSamples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}},
                                                 {track2.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 6U);
    EXPECT_GT(result.peakLinear, 0.0f);

    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 12U);

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(output.path()));
    EXPECT_EQ(reader.channels(), 2U);
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Float32);
    EXPECT_EQ(reader.totalFrames(), 6U);
}

TEST(OfflineMixdownTest, TrackStartFrameOffsetsAudioAndAddsSilence) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 48000, {0.5f, 0.5f, 0.5f, 0.5f}, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, {0.25f, 0.25f, 0.25f, 0.25f}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}, 0},
        {track2.pathString(), {1.0f, 0.0f, false, false}, 2},
    };

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 6U);
    EXPECT_EQ(result.sampleRate, 48000U);

    auto outputSamples = readWavAllFrames(output.path());
    ASSERT_EQ(outputSamples.size(), 12U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const std::vector<float> expected = {
        0.5f * centerGain,  0.5f * centerGain,  0.5f * centerGain,  0.5f * centerGain,
        0.75f * centerGain, 0.75f * centerGain, 0.75f * centerGain, 0.75f * centerGain,
        0.25f * centerGain, 0.25f * centerGain, 0.25f * centerGain, 0.25f * centerGain,
    };
    assertFramesNear(expected, outputSamples);
}

TEST(OfflineMixdownTest, TrackBeyondItsStartFrameStaysSilent) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 48000, {0.25f, -0.25f}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}, 4},
    };

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 6U);

    auto outputSamples = readWavAllFrames(output.path());
    ASSERT_EQ(outputSamples.size(), 12U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        EXPECT_NEAR(outputSamples[frame * 2], 0.0f, 1e-6f);
        EXPECT_NEAR(outputSamples[frame * 2 + 1], 0.0f, 1e-6f);
    }
    EXPECT_NEAR(outputSamples[8], 0.25f * centerGain, 1e-4f);
    EXPECT_NEAR(outputSamples[9], 0.25f * centerGain, 1e-4f);
    EXPECT_NEAR(outputSamples[10], -0.25f * centerGain, 1e-4f);
    EXPECT_NEAR(outputSamples[11], -0.25f * centerGain, 1e-4f);
}

TEST(OfflineMixdownTest, WithGainAndPan) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    std::vector<float> monoSamples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, monoSamples, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, monoSamples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {2.0f, -1.0f, false, false}},
                                                 {track2.pathString(), {1.0f, 1.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 2U);

    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 4U);

    assertFramesNear(
        std::vector<float>{1.0f, 0.5f, 1.0f, 0.5f},
        std::vector<float>{outputSamples[0], outputSamples[1], outputSamples[2], outputSamples[3]});
}

TEST(OfflineMixdownTest, WithMuteAndSolo) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile track3;
    TemporaryWavFile output;

    std::vector<float> samples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, samples, dsp::WavFormat::Float32);
    writeMonoWav(track3.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, true}},
                                                 {track2.pathString(), {1.0f, 0.0f, true, false}},
                                                 {track3.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 2U);

    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 4U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const float expected = 0.5f * centerGain;
    assertFramesNear(std::vector<float>{expected, expected, expected, expected}, outputSamples);
}

TEST(OfflineMixdownTest, MasterGainApplied) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {1.0f, 1.0f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 0.5f, 2);

    EXPECT_TRUE(result.ok) << result.error;

    auto outputSamples = readWavAllFrames(output.path());
    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const float expected = 1.0f * centerGain * 0.5f;
    assertFramesNear(std::vector<float>{expected, expected, expected, expected}, outputSamples);
}

TEST(OfflineMixdownTest, PeakLinearReported) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {0.5f, -0.75f, 0.25f, -1.0f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    EXPECT_NEAR(centerGain, result.peakLinear, 1e-3f);
}

TEST(OfflineMixdownTest, NonExistentInputFileReturnsError) {
    TemporaryWavFile output;

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {"/nonexistent/path/track.wav", {1.0f, 0.0f, false, false}}};

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Pcm24);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, InvalidBlockSizeReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 0);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, InvalidMasterGainReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, -1.0f, 2);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, TrimStartAndLengthSelectTheFragment) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 48000, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f},
                 dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}, 0, 2, 3},
    };

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 3U);

    auto outputSamples = readWavAllFrames(output.path());
    ASSERT_EQ(outputSamples.size(), 6U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const std::vector<float> expected = {
        0.3f * centerGain, 0.3f * centerGain, 0.4f * centerGain,
        0.4f * centerGain, 0.5f * centerGain, 0.5f * centerGain,
    };
    assertFramesNear(expected, outputSamples);
}

TEST(OfflineMixdownTest, TrimStartAndLengthAreClampedToTheFile) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 48000, {0.25f, -0.25f}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}, 0, 1, 100},
    };

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 1U);

    auto outputSamples = readWavAllFrames(output.path());
    ASSERT_EQ(outputSamples.size(), 2U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    EXPECT_NEAR(outputSamples[0], -0.25f * centerGain, 1e-4f);
    EXPECT_NEAR(outputSamples[1], -0.25f * centerGain, 1e-4f);
}

TEST(OfflineMixdownTest, SplitFragmentsOfOneFileAreMixedOnTheTimeline) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 48000, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f},
                 dsp::WavFormat::Float32);

    // The two halves of a split clip: the same source file, different trim and timeline
    // offset.
    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}, 0, 0, 4},
        {track1.pathString(), {1.0f, 0.0f, false, false}, 4, 4, 4},
    };

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 8U);

    auto outputSamples = readWavAllFrames(output.path());
    ASSERT_EQ(outputSamples.size(), 16U);

    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const std::vector<float> expected = {
        0.1f * centerGain, 0.1f * centerGain, 0.2f * centerGain, 0.2f * centerGain,
        0.3f * centerGain, 0.3f * centerGain, 0.4f * centerGain, 0.4f * centerGain,
        0.5f * centerGain, 0.5f * centerGain, 0.6f * centerGain, 0.6f * centerGain,
        0.7f * centerGain, 0.7f * centerGain, 0.8f * centerGain, 0.8f * centerGain,
    };
    assertFramesNear(expected, outputSamples);
}

TEST(OfflineMixdownTest, AllTracksEmptyReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    writeMonoWav(track1.path(), 48000, {}, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, {}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {{track1.pathString(), {1.0f, 0.0f, false, false}},
                                                 {track2.pathString(), {1.0f, 0.0f, false, false}}};

    auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
    EXPECT_NE(result.error.find("empty"), std::string::npos);
}

// Spec 007: a mono track with an active ChannelEq HPF keeps its panorama (the
// EQ runs before the mixer pans the signal) and cuts the bass.
TEST(OfflineMixdownTest, ChannelEqHpfCutsBassInExport) {
    TemporaryWavFile track;
    TemporaryWavFile outputWithoutEq;
    TemporaryWavFile outputWithEq;

    std::vector<float> samples(48000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] =
            0.5f * std::sin(2.0 * 3.14159265358979323846 * 40.0 * static_cast<double>(i) / 48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec trackSpec;
    trackSpec.wavPath = track.pathString();
    trackSpec.params = {1.0f, 0.0f, false, false};

    dsp::MixdownTrackSpec eqSpec = trackSpec;
    eqSpec.eq.enabled = true;
    eqSpec.eq.hpfEnabled = true;
    eqSpec.eq.hpfFreqHz = 200.0f;

    std::vector<dsp::MixdownTrackSpec> tracksWithoutEq = {trackSpec};
    std::vector<dsp::MixdownTrackSpec> tracksWithEq = {eqSpec};

    auto plainResult = dsp::exportMixToWav(tracksWithoutEq, outputWithoutEq.pathString(),
                                           dsp::WavFormat::Float32, 1.0f, 1024);
    auto eqResult =
        dsp::exportMixToWav(tracksWithEq, outputWithEq.pathString(), dsp::WavFormat::Float32);

    EXPECT_TRUE(plainResult.ok) << plainResult.error;
    EXPECT_TRUE(eqResult.ok) << eqResult.error;
    ASSERT_EQ(plainResult.framesWritten, eqResult.framesWritten);

    auto plainSamples = readWavAllFrames(outputWithoutEq.path());
    auto eqSamples = readWavAllFrames(outputWithEq.path());
    ASSERT_EQ(plainSamples.size(), eqSamples.size());
    ASSERT_FALSE(plainSamples.empty());

    const auto rms = [](const std::vector<float> &data) {
        double sum = 0.0;
        for (const float sample : data) {
            sum += static_cast<double>(sample) * static_cast<double>(sample);
        }
        return std::sqrt(sum / static_cast<double>(data.size()));
    };

    // HPF @ 200 Hz attenuates the 40 Hz sine by well over 12 dB...
    EXPECT_LT(rms(eqSamples), rms(plainSamples) * 0.2512);

    // ...and the mono track stays perfectly centered: the EQ never distorts
    // the panorama because it runs before the mixer.
    for (std::size_t frame = 0; frame < eqSamples.size() / 2; ++frame) {
        EXPECT_EQ(eqSamples[2 * frame], eqSamples[2 * frame + 1]) << "at frame " << frame;
    }
}

// Spec 007: an EQ struct with disabled == false is a bit-exact no-op, so all
// pre-Spec-007 exports stay byte-identical.
TEST(OfflineMixdownTest, ChannelEqDisabledKeepsLegacyOutput) {
    TemporaryWavFile track;
    TemporaryWavFile outputLegacy;
    TemporaryWavFile outputEqStruct;

    std::vector<float> samples(6000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.4f * std::sin(2.0 * 3.14159265358979323846 * 220.0 * static_cast<double>(i) /
                                     48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec legacySpec;
    legacySpec.wavPath = track.pathString();
    legacySpec.params = {1.0f, 0.5f, false, false};

    dsp::MixdownTrackSpec eqSpec = legacySpec;
    eqSpec.eq.hpfEnabled = true;
    eqSpec.eq.hpfFreqHz = 100.0f;
    eqSpec.eq.lowGainDb = 6.0f;
    eqSpec.eq.midGainDb = -3.0f;
    eqSpec.eq.highGainDb = 4.0f;
    eqSpec.eq.enabled = false;

    std::vector<dsp::MixdownTrackSpec> legacyTracks = {legacySpec};
    std::vector<dsp::MixdownTrackSpec> eqTracks = {eqSpec};

    auto legacyResult = dsp::exportMixToWav(legacyTracks, outputLegacy.pathString(),
                                            dsp::WavFormat::Float32, 1.0f, 512);
    auto eqResult = dsp::exportMixToWav(eqTracks, outputEqStruct.pathString(),
                                        dsp::WavFormat::Float32, 1.0f, 512);

    EXPECT_TRUE(legacyResult.ok) << legacyResult.error;
    EXPECT_TRUE(eqResult.ok) << eqResult.error;

    EXPECT_EQ(readWavAllFrames(outputLegacy.path()), readWavAllFrames(outputEqStruct.path()));
}

// Spec 007: two loud tracks summed above full scale are capped by the master
// limiter before the final peak is reported and written.
TEST(OfflineMixdownTest, MasterLimiterCapsLoudMix) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile outputPlain;
    TemporaryWavFile outputLimited;

    std::vector<float> samples(24000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.9f * std::sin(2.0 * 3.14159265358979323846 * 220.0 * static_cast<double>(i) /
                                     48000.0);
    }
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec spec1;
    spec1.wavPath = track1.pathString();
    spec1.params = {1.0f, 0.0f, false, false};

    dsp::MixdownTrackSpec spec2 = spec1;
    spec2.wavPath = track2.pathString();

    std::vector<dsp::MixdownTrackSpec> tracks = {spec1, spec2};

    const auto plainResult =
        dsp::exportMixToWav(tracks, outputPlain.pathString(), dsp::WavFormat::Float32, 1.0f, 1024);
    EXPECT_TRUE(plainResult.ok) << plainResult.error;
    EXPECT_GT(plainResult.peakLinear, 1.0f);

    dsp::MasterLimiterParams limiterParams;
    limiterParams.enabled = true;
    limiterParams.ceilingDb = -0.3f;

    const auto limitedResult = dsp::exportMixToWav(
        tracks, outputLimited.pathString(), dsp::WavFormat::Float32, 1.0f, 1024, limiterParams);
    EXPECT_TRUE(limitedResult.ok) << limitedResult.error;

    const float ceiling = std::pow(10.0f, limiterParams.ceilingDb / 20.0f);
    EXPECT_LE(limitedResult.peakLinear, ceiling + 1e-5f);

    auto limitedSamples = readWavAllFrames(outputLimited.path());
    ASSERT_FALSE(limitedSamples.empty());
    for (const float sample : limitedSamples) {
        EXPECT_LE(std::abs(sample), ceiling + 1e-5f);
    }
}

// Spec 009: a post-fader send feeds the reverb and the wet return is added
// into the mix before the limiter.
TEST(OfflineMixdownTest, ReverbSendAddsWetTail) {
    TemporaryWavFile track;
    TemporaryWavFile outputDry;
    TemporaryWavFile outputWet;

    std::vector<float> samples(48000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec drySpec;
    drySpec.wavPath = track.pathString();
    drySpec.params = {1.0f, 0.0f, false, false};

    dsp::MixdownTrackSpec wetSpec = drySpec;
    wetSpec.reverbSend = 0.8f;

    dsp::ReverbParams reverbParams;
    reverbParams.enabled = true;
    reverbParams.roomSize = 0.6f;
    reverbParams.damping = 0.4f;
    reverbParams.width = 1.0f;
    reverbParams.returnGain = 1.0f;

    const auto dryResult =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({drySpec}),
                            outputDry.pathString(), dsp::WavFormat::Float32, 1.0f, 512);
    const auto wetResult = dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({wetSpec}),
                                               outputWet.pathString(), dsp::WavFormat::Float32,
                                               1.0f, 512, {}, reverbParams);

    EXPECT_TRUE(dryResult.ok) << dryResult.error;
    EXPECT_TRUE(wetResult.ok) << wetResult.error;

    // The tail extends past the last clip frame.
    EXPECT_GT(wetResult.framesWritten, dryResult.framesWritten);

    auto drySamples = readWavAllFrames(outputDry.path());
    auto wetSamples = readWavAllFrames(outputWet.path());
    ASSERT_GT(wetSamples.size(), drySamples.size());

    // The dry region must differ (wet is added) somewhere.
    bool differs = false;
    for (std::size_t i = 0; i < drySamples.size(); ++i) {
        if (std::abs(drySamples[i] - wetSamples[i]) > 1e-4f) {
            differs = true;
            break;
        }
    }
    EXPECT_TRUE(differs);

    // The tail region (past the dry end) decays away: its very end is quiet.
    const std::size_t wetFrames = wetResult.framesWritten;
    float tailPeak = 0.0f;
    for (std::size_t i = 2 * (wetFrames - 2400); i < wetSamples.size(); ++i) {
        tailPeak = std::max(tailPeak, std::abs(wetSamples[i]));
    }
    EXPECT_GT(tailPeak, 0.0f);
    EXPECT_LT(tailPeak, 0.05f);
}

// Spec 009: the tail terminates even with a large room, and never blows up.
TEST(OfflineMixdownTest, ReverbTailIsCappedAndDecays) {
    TemporaryWavFile track;
    TemporaryWavFile output;

    std::vector<float> samples(4800);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.9f * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 44100.0);
    }
    writeMonoWav(track.path(), 44100, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec spec;
    spec.wavPath = track.pathString();
    spec.params = {1.0f, 0.0f, false, false};
    spec.reverbSend = 1.0f;

    dsp::ReverbParams reverbParams;
    reverbParams.enabled = true;
    reverbParams.roomSize = 0.95f;
    reverbParams.damping = 0.0f;
    reverbParams.returnGain = 1.5f;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({spec}), output.pathString(),
                            dsp::WavFormat::Float32, 1.0f, 512, {}, reverbParams);
    EXPECT_TRUE(result.ok) << result.error;

    // +3.0 s cap on top of ~0.11 s of source audio.
    EXPECT_LE(result.framesWritten, 4800 + 3 * 44100);
    EXPECT_GT(result.framesWritten, 4800);

    auto outputSamples = readWavAllFrames(output.path());
    for (const float s : outputSamples) {
        EXPECT_TRUE(std::isfinite(s));
    }
}

// Spec 009: a disabled reverb (or all-zero sends) is bit-exact with the
// legacy Spec 008 export.
TEST(OfflineMixdownTest, ReverbDisabledKeepsLegacyOutput) {
    TemporaryWavFile track;
    TemporaryWavFile outputLegacy;
    TemporaryWavFile outputReverbStruct;

    std::vector<float> samples(6000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.4f * std::sin(2.0 * kPi * 220.0 * static_cast<double>(i) / 48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec legacySpec;
    legacySpec.wavPath = track.pathString();
    legacySpec.params = {1.0f, 0.3f, false, false};

    dsp::MixdownTrackSpec sendSpec = legacySpec;
    sendSpec.reverbSend = 0.9f;

    dsp::ReverbParams reverbParams; // enabled = false

    const auto legacyResult =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({legacySpec}),
                            outputLegacy.pathString(), dsp::WavFormat::Float32, 1.0f, 512);
    const auto reverbResult = dsp::exportMixToWav(
        std::span<const dsp::MixdownTrackSpec>({sendSpec}), outputReverbStruct.pathString(),
        dsp::WavFormat::Float32, 1.0f, 512, {}, reverbParams);

    EXPECT_TRUE(legacyResult.ok) << legacyResult.error;
    EXPECT_TRUE(reverbResult.ok) << reverbResult.error;
    EXPECT_EQ(legacyResult.framesWritten, reverbResult.framesWritten);

    EXPECT_EQ(readWavAllFrames(outputLegacy.path()), readWavAllFrames(outputReverbStruct.path()));
}

// Spec 009: a soloed / muted mix applies to the send too (post-fader).
TEST(OfflineMixdownTest, ReverbSendFollowsMuteAndSolo) {
    TemporaryWavFile track;
    TemporaryWavFile outputMutedOnly;
    TemporaryWavFile outputActive;
    TemporaryWavFile outputMixed;

    std::vector<float> samples(4800);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::ReverbParams reverbParams;
    reverbParams.enabled = true;

    dsp::MixdownTrackSpec mutedSpec;
    mutedSpec.wavPath = track.pathString();
    mutedSpec.params = {1.0f, 0.0f, true, false};
    mutedSpec.reverbSend = 1.0f;

    dsp::MixdownTrackSpec activeSpec = mutedSpec;
    activeSpec.params.muted = false;

    // Spec 013.1: the auto export range counts audible clips only, so a muted-only
    // project has nothing to export.
    const auto mutedResult = dsp::exportMixToWav(
        std::span<const dsp::MixdownTrackSpec>({mutedSpec}), outputMutedOnly.pathString(),
        dsp::WavFormat::Float32, 1.0f, 512, {}, reverbParams);
    EXPECT_FALSE(mutedResult.ok);
    EXPECT_NE(mutedResult.error.find("empty"), std::string::npos);

    const auto activeResult = dsp::exportMixToWav(
        std::span<const dsp::MixdownTrackSpec>({activeSpec}), outputActive.pathString(),
        dsp::WavFormat::Float32, 1.0f, 512, {}, reverbParams);
    EXPECT_TRUE(activeResult.ok) << activeResult.error;
    // The active track renders the reverb tail past the clip end.
    EXPECT_GT(activeResult.framesWritten, 4800U);

    // Mixed: the muted track with a send adds nothing, so the render is identical
    // to the single audible track (same length and same silent-before-start).
    const auto mixedResult = dsp::exportMixToWav(
        std::span<const dsp::MixdownTrackSpec>({activeSpec, mutedSpec}), outputMixed.pathString(),
        dsp::WavFormat::Float32, 1.0f, 512, {}, reverbParams);
    EXPECT_TRUE(mixedResult.ok) << mixedResult.error;
    EXPECT_EQ(mixedResult.framesWritten, activeResult.framesWritten);

    auto mixedSamples = readWavAllFrames(outputMixed.path());
    auto activeSamples = readWavAllFrames(outputActive.path());
    ASSERT_EQ(mixedSamples.size(), activeSamples.size());
    for (std::size_t i = 0; i < mixedSamples.size(); ++i) {
        EXPECT_NEAR(mixedSamples[i], activeSamples[i], 1e-5f) << "at frame " << i;
    }
}

// --- Spec 013.1: Export Range ----------------------------------------------------

TEST(OfflineMixdownTest, ExportRangeAutoSkipsMutedClips) {
    TemporaryWavFile shortTrack;
    TemporaryWavFile longTrack;
    TemporaryWavFile output;

    const std::vector<float> samples(96000, 0.25f);
    writeMonoWav(shortTrack.path(), 48000, {samples.begin(), samples.begin() + 48000},
                 dsp::WavFormat::Float32);
    writeMonoWav(longTrack.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec audible;
    audible.wavPath = shortTrack.pathString();
    audible.params = {1.0f, 0.0f, false, false};

    dsp::MixdownTrackSpec muted = audible;
    muted.wavPath = longTrack.pathString();
    muted.params.muted = true;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({audible, muted}),
                            output.pathString(), dsp::WavFormat::Float32);
    ASSERT_TRUE(result.ok) << result.error;
    // The muted clip no longer stretches the export: only the audible one counts.
    EXPECT_EQ(result.framesWritten, 48000U);
}

TEST(OfflineMixdownTest, ExportRangeAutoUsesSoloOnlyWhenAnySolo) {
    TemporaryWavFile soloTrack;
    TemporaryWavFile otherTrack;
    TemporaryWavFile output;

    const std::vector<float> samples(96000, 0.25f);
    writeMonoWav(soloTrack.path(), 48000, {samples.begin(), samples.begin() + 48000},
                 dsp::WavFormat::Float32);
    writeMonoWav(otherTrack.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec soloed;
    soloed.wavPath = soloTrack.pathString();
    soloed.params = {1.0f, 0.0f, false, true};

    dsp::MixdownTrackSpec unsoloed = soloed;
    unsoloed.wavPath = otherTrack.pathString();
    unsoloed.params.solo = false;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({soloed, unsoloed}),
                            output.pathString(), dsp::WavFormat::Float32);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 48000U);
}

TEST(OfflineMixdownTest, ExportRangeCustomWindowCutsAndShifts) {
    TemporaryWavFile track;
    TemporaryWavFile output;

    std::vector<float> samples(96000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec spec;
    spec.wavPath = track.pathString();
    spec.params = {1.0f, 0.0f, false, false};

    dsp::ExportRange range;
    range.autoRange = false;
    range.startFrame = 48000;
    range.endFrame = 96000;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({spec}), output.pathString(),
                            dsp::WavFormat::Float32, 1.0f, 1024, {}, {}, range);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 48000U);

    const auto rendered = readWavAllFrames(output.path());
    ASSERT_EQ(rendered.size(), 2 * 48000);
    // Output frame 0 is project frame 48000: audio starts immediately, the second
    // half of the source lands at the beginning of the window. Mono sources are
    // spread with the equal-power pan law (center gain = cos(pi/4)).
    const float centerGain = std::cos(kPi / 4.0f);
    EXPECT_NEAR(rendered[0], samples[48000] * centerGain, 1e-4f);
    EXPECT_NEAR(rendered[2], samples[48001] * centerGain, 1e-4f);
    EXPECT_NEAR(rendered[2 * 47999], samples[95999] * centerGain, 1e-4f);
}

TEST(OfflineMixdownTest, ExportRangeCustomCutsCrossingClip) {
    TemporaryWavFile track;
    TemporaryWavFile output;

    std::vector<float> samples(96000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.25f;
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec spec;
    spec.wavPath = track.pathString();
    spec.params = {1.0f, 0.0f, false, false};
    spec.startFrame = 24000;
    spec.lengthFrames = 72000;

    dsp::ExportRange range;
    range.autoRange = false;
    range.startFrame = 48000;
    range.endFrame = 72000;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({spec}), output.pathString(),
                            dsp::WavFormat::Float32, 1.0f, 1024, {}, {}, range);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 24000U);

    const auto rendered = readWavAllFrames(output.path());
    ASSERT_EQ(rendered.size(), 2 * 24000);
    // The window starts 24000 frames into the clip: its head is cut off.
    // Mono sources are spread with the equal-power pan law (center = cos(pi/4)).
    const float centerGain = std::cos(kPi / 4.0f);
    EXPECT_NEAR(rendered[0], samples[24000] * centerGain, 1e-4f);
    EXPECT_NEAR(rendered[2 * 23999], samples[47999] * centerGain, 1e-4f);
}

TEST(OfflineMixdownTest, ExportRangeCustomSkipsClipsOutsideTheWindow) {
    TemporaryWavFile early;
    TemporaryWavFile late;
    TemporaryWavFile output;

    std::vector<float> samples(24000, 0.25f);
    writeMonoWav(early.path(), 48000, samples, dsp::WavFormat::Float32);
    writeMonoWav(late.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec earlySpec;
    earlySpec.wavPath = early.pathString();
    earlySpec.params = {1.0f, 0.0f, false, false};

    dsp::MixdownTrackSpec lateSpec = earlySpec;
    lateSpec.wavPath = late.pathString();
    lateSpec.startFrame = 96000;

    dsp::ExportRange range;
    range.autoRange = false;
    range.startFrame = 48000;
    range.endFrame = 72000;

    const auto result = dsp::exportMixToWav(
        std::span<const dsp::MixdownTrackSpec>({earlySpec, lateSpec}), output.pathString(),
        dsp::WavFormat::Float32, 1.0f, 1024, {}, {}, range);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 24000U);

    const auto rendered = readWavAllFrames(output.path());
    ASSERT_EQ(rendered.size(), 2 * 24000);
    // Both clips are outside the window: the window renders as silence.
    EXPECT_LT(peakOfVector(rendered), 1e-6f);
}

TEST(OfflineMixdownTest, ExportRangeEmptyReturnsError) {
    TemporaryWavFile track;
    TemporaryWavFile output;

    std::vector<float> samples(48000, 0.25f);
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec spec;
    spec.wavPath = track.pathString();
    spec.params = {1.0f, 0.0f, false, false};

    dsp::ExportRange range;
    range.autoRange = false;
    range.startFrame = 48000;
    range.endFrame = 48000;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({spec}), output.pathString(),
                            dsp::WavFormat::Float32, 1.0f, 1024, {}, {}, range);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("range"), std::string::npos);
}

TEST(OfflineMixdownTest, ExportRangeCustomKeepsReverbTail) {
    TemporaryWavFile track;
    TemporaryWavFile output;

    std::vector<float> samples(48000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0);
    }
    writeMonoWav(track.path(), 48000, samples, dsp::WavFormat::Float32);

    dsp::MixdownTrackSpec spec;
    spec.wavPath = track.pathString();
    spec.params = {1.0f, 0.0f, false, false};
    spec.reverbSend = 1.0f;

    dsp::ReverbParams reverbParams;
    reverbParams.enabled = true;
    reverbParams.returnGain = 1.0f;

    dsp::ExportRange range;
    range.autoRange = false;
    range.startFrame = 0;
    range.endFrame = 48000;

    const auto result =
        dsp::exportMixToWav(std::span<const dsp::MixdownTrackSpec>({spec}), output.pathString(),
                            dsp::WavFormat::Float32, 1.0f, 512, {}, reverbParams, range);
    ASSERT_TRUE(result.ok) << result.error;
    // The tail is included in framesWritten but capped at +3 s.
    EXPECT_GT(result.framesWritten, 48000U);
    EXPECT_LE(result.framesWritten, 48000U + 3U * 48000U);
}
namespace {

constexpr std::size_t kStyleFrames = 4096;

std::vector<float> makeSine(float frequencyHz, float amplitude) {
    std::vector<float> samples(kStyleFrames);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] =
            amplitude * std::sin(2.0f * kPi * frequencyHz * static_cast<float>(i) / 48000.0f);
    }
    return samples;
}

dsp::DynamicBandConfig styleDynamicBand() {
    dsp::DynamicBandConfig band;
    band.frequencyHz = 1000.0f;
    band.q = 2.0f;
    band.thresholdDb = -60.0f;
    band.ratio = 4.0f;
    band.attackMs = 1.0f;
    band.releaseMs = 20.0f;
    band.depthDb = -12.0f;
    return band;
}

dsp::SidechainBandConfig styleUnmaskBand() {
    dsp::SidechainBandConfig band;
    band.frequencyHz = 1300.0f;
    band.q = 2.0f;
    band.thresholdDb = -60.0f;
    band.ratio = 4.0f;
    band.attackMs = 1.0f;
    band.releaseMs = 20.0f;
    band.maxReductionDb = -8.0f;
    return band;
}

dsp::MixdownTrackSpec styleTrackSpec(const std::string &path, dsp::TrackRole role) {
    dsp::MixdownTrackSpec spec;
    spec.wavPath = path;
    spec.params = {1.0f, 0.0f, false, false};
    spec.role = role;
    spec.eq.enabled = true;
    spec.eq.midGainDb = -12.0f;
    spec.eq.midFreqHz = 1000.0f;
    if (role == dsp::TrackRole::Vocal) {
        spec.dynamicEqBands[0] = styleDynamicBand();
        spec.dynamicEqBandCount = 1;
    } else if (role == dsp::TrackRole::Keys) {
        spec.unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
        spec.unmaskBands[0] = styleUnmaskBand();
        spec.unmaskBandCount = 1;
    }
    return spec;
}

dsp::SignalPathTrack styleSignalTrack(const std::vector<float> &samples, dsp::TrackRole role) {
    dsp::SignalPathTrack track{};
    track.data = samples.data();
    track.channels = 1;
    track.numFrames = samples.size();
    track.mix = {1.0f, 0.0f, false, false};
    track.role = role;
    track.eqActive = true;
    track.eq.enabled = true;
    track.eq.midGainDb = -12.0f;
    track.eq.midFreqHz = 1000.0f;
    if (role == dsp::TrackRole::Vocal) {
        track.dynamicEqBands[0] = styleDynamicBand();
        track.dynamicEqBandCount = 1;
    } else if (role == dsp::TrackRole::Keys) {
        track.unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
        track.unmaskBands[0] = styleUnmaskBand();
        track.unmaskBandCount = 1;
    }
    return track;
}

} // namespace

TEST(OfflineMixdownTest, LiveAndExportIdentical) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    // Both signals are deliberately above the Dynamic EQ and unmasking thresholds.
    const std::vector<float> vocal = makeSine(1000.0f, 0.5f);
    const std::vector<float> keys = makeSine(1300.0f, 0.5f);
    writeMonoWav(track1.path(), 48000, vocal, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, keys, dsp::WavFormat::Float32);

    const std::vector<dsp::MixdownTrackSpec> tracks = {
        styleTrackSpec(track1.pathString(), dsp::TrackRole::Vocal),
        styleTrackSpec(track2.pathString(), dsp::TrackRole::Keys),
    };

    const auto result =
        dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 1024);
    ASSERT_TRUE(result.ok) << result.error;

    const std::vector<float> exported = readWavAllFrames(output.path());
    ASSERT_EQ(exported.size(), 2 * kStyleFrames);

    const std::array<dsp::SignalPathTrack, 2> liveTracks = {
        styleSignalTrack(vocal, dsp::TrackRole::Vocal),
        styleSignalTrack(keys, dsp::TrackRole::Keys),
    };
    dsp::SignalPath signalPath;
    signalPath.prepare(48000.0);
    dsp::MasterLimiterParams limiter{};
    limiter.enabled = false;
    dsp::SmartReverbParams reverb{};
    reverb.enabled = false;
    reverb.reverb.enabled = false;

    std::vector<float> live(2 * kStyleFrames, 0.0f);
    constexpr std::size_t kLiveBlock = 256;
    for (std::size_t off = 0; off < kStyleFrames; off += kLiveBlock) {
        // Advance data pointers for this block.
        std::array<dsp::SignalPathTrack, 2> blockTracks = liveTracks;
        blockTracks[0].data = vocal.data() + off;
        blockTracks[1].data = keys.data() + off;
        blockTracks[0].numFrames = kLiveBlock;
        blockTracks[1].numFrames = kLiveBlock;
        signalPath.process(blockTracks, live.data() + 2 * off, kLiveBlock, 1.0f, limiter, reverb);
    }

    ASSERT_LT(signalPath.lastDynamicBandReductionDb(0), -0.5f);
    ASSERT_LT(signalPath.lastUnmaskBandReductionDb(0), -0.5f);
    ASSERT_EQ(live.size(), exported.size());
    for (std::size_t i = 0; i < live.size(); ++i) {
        EXPECT_NEAR(live[i], exported[i], 1e-4f) << "at sample " << i;
    }
}

TEST(OfflineMixdownTest, ExportWithStyleDiffersFromPlainExport) {
    TemporaryWavFile vocalFile;
    TemporaryWavFile keysFile;
    TemporaryWavFile plainOutput;
    TemporaryWavFile styleOutput;

    const std::vector<float> vocal = makeSine(1000.0f, 0.5f);
    const std::vector<float> keys = makeSine(1300.0f, 0.5f);
    writeMonoWav(vocalFile.path(), 48000, vocal, dsp::WavFormat::Float32);
    writeMonoWav(keysFile.path(), 48000, keys, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> plainTracks = {
        styleTrackSpec(vocalFile.pathString(), dsp::TrackRole::Vocal),
        styleTrackSpec(keysFile.pathString(), dsp::TrackRole::Keys),
    };
    plainTracks[0].dynamicEqBandCount = 0;
    plainTracks[1].unmaskMode = dsp::UnmaskingMode::Off;
    plainTracks[1].unmaskBandCount = 0;

    const std::vector<dsp::MixdownTrackSpec> styleTracks = {
        styleTrackSpec(vocalFile.pathString(), dsp::TrackRole::Vocal),
        styleTrackSpec(keysFile.pathString(), dsp::TrackRole::Keys),
    };

    ASSERT_TRUE(
        dsp::exportMixToWav(plainTracks, plainOutput.pathString(), dsp::WavFormat::Float32).ok);
    ASSERT_TRUE(
        dsp::exportMixToWav(styleTracks, styleOutput.pathString(), dsp::WavFormat::Float32).ok);

    const std::vector<float> plain = readWavAllFrames(plainOutput.path());
    const std::vector<float> styled = readWavAllFrames(styleOutput.path());
    ASSERT_EQ(plain.size(), styled.size());
    ASSERT_FALSE(plain.empty());

    float largestDifference = 0.0f;
    for (std::size_t i = 0; i < plain.size(); ++i) {
        largestDifference = std::max(largestDifference, std::abs(plain[i] - styled[i]));
    }
    EXPECT_GT(largestDifference, 0.01f);
}
