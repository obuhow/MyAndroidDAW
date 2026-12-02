#include "dsp/OfflineMixdown.h"
#include "dsp/WavFile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

class TemporaryWavFile {
public:
    TemporaryWavFile() {
        static std::atomic<std::uint64_t> nextId{0};
        path_ = std::filesystem::temp_directory_path() /
                ("android_daw_mixdown_" + std::to_string(nextId.fetch_add(1)) + ".wav");
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    ~TemporaryWavFile() {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    const std::filesystem::path& path() const noexcept { return path_; }
    std::string pathString() const { return path_.string(); }

private:
    std::filesystem::path path_;
};

void writeMonoWav(const std::filesystem::path& path, std::uint32_t sampleRate,
                  const std::vector<float>& samples, dsp::WavFormat format) {
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(path, sampleRate, 1, format));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size()));
    ASSERT_TRUE(writer.close());
}

void writeStereoWav(const std::filesystem::path& path, std::uint32_t sampleRate,
                    const std::vector<float>& samples, dsp::WavFormat format) {
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(path, sampleRate, 2, format));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size() / 2));
    ASSERT_TRUE(writer.close());
}

std::vector<float> readWavAllFrames(const std::filesystem::path& path) {
    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(path));
    std::vector<float> result(reader.totalFrames() * reader.channels());
    const std::size_t framesRead = reader.readFrames(result.data(), reader.totalFrames());
    EXPECT_EQ(framesRead, reader.totalFrames());
    return result;
}

void assertFramesNear(const std::vector<float>& expected, const std::vector<float>& actual,
                      float eps = 1e-4f) {
    ASSERT_EQ(expected.size(), actual.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_NEAR(expected[i], actual[i], eps) << "at frame " << i;
    }
}

} // namespace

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

    // Track 1 at 44100 Hz
    writeMonoWav(track1.path(), 44100, {0.5f, -0.5f}, dsp::WavFormat::Float32);
    // Track 2 at 48000 Hz
    writeMonoWav(track2.path(), 48000, {0.25f, -0.25f}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}},
        {track2.pathString(), {1.0f, 0.0f, false, false}}
    };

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

    // Track 1: mono, 4 frames at 48000 Hz
    std::vector<float> monoSamples = {0.5f, -0.25f, 0.125f, -0.125f};
    writeMonoWav(track1.path(), 48000, monoSamples, dsp::WavFormat::Pcm24);

    // Track 2: stereo, 6 frames at 48000 Hz (longer)
    std::vector<float> stereoSamples = {
        0.25f, 0.25f,   // Frame 0: L, R
        -0.125f, -0.125f, // Frame 1
        0.0625f, 0.0625f, // Frame 2
        -0.03125f, -0.03125f, // Frame 3
        0.015625f, 0.015625f, // Frame 4 (extra)
        -0.0078125f, -0.0078125f // Frame 5 (extra)
    };
    writeStereoWav(track2.path(), 48000, stereoSamples, dsp::WavFormat::Pcm24);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}},  // Mono center
        {track2.pathString(), {1.0f, 0.0f, false, false}}   // Stereo center
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Pcm24, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 6U);  // Longest track length
    EXPECT_GT(result.peakLinear, 0.0f);

    // Read back and verify
    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 12U);  // 6 frames * 2 channels

    // Verify output is stereo
    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(output.path()));
    EXPECT_EQ(reader.channels(), 2U);
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Pcm24);
    EXPECT_EQ(reader.totalFrames(), 6U);

    // Verify expected values (first 4 frames have both tracks, last 2 only track 2)
    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);  // ~0.7071

    // Frame 0: mono 0.5 + stereo (0.25, 0.25) -> L: (0.5+0.25)*0.7071, R: (0.5+0.25)*0.7071
    // Wait: mono at center pan: L += 0.5 * 0.7071, R += 0.5 * 0.7071
    // stereo at center pan: L += 0.25 * 0.7071, R += 0.25 * 0.7071
    // Total L = (0.5 + 0.25) * 0.7071, Total R = (0.5 + 0.25) * 0.7071
    const float frame0Expected = (0.5f + 0.25f) * centerGain;
    assertFramesNear(std::vector<float>{frame0Expected, frame0Expected},
                     std::vector<float>{outputSamples[0], outputSamples[1]});

    // Frame 3 (last frame of mono track): mono -0.125 + stereo (-0.03125, -0.03125)
    const float frame3Expected = (-0.125f + -0.03125f) * centerGain;
    assertFramesNear(std::vector<float>{frame3Expected, frame3Expected},
                     std::vector<float>{outputSamples[6], outputSamples[7]});

    // Frame 4 (only stereo): stereo (0.015625, 0.015625)
    const float frame4Expected = 0.015625f * centerGain;
    assertFramesNear(std::vector<float>{frame4Expected, frame4Expected},
                     std::vector<float>{outputSamples[8], outputSamples[9]});

    // Frame 5 (only stereo): stereo (-0.0078125, -0.0078125)
    const float frame5Expected = -0.0078125f * centerGain;
    assertFramesNear(std::vector<float>{frame5Expected, frame5Expected},
                     std::vector<float>{outputSamples[10], outputSamples[11]});
}

TEST(OfflineMixdownTest, MonoPlusStereoDifferentLengthsFloat32) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    // Track 1: mono, 4 frames at 48000 Hz
    std::vector<float> monoSamples = {0.5f, -0.25f, 0.125f, -0.125f};
    writeMonoWav(track1.path(), 48000, monoSamples, dsp::WavFormat::Float32);

    // Track 2: stereo, 6 frames at 48000 Hz (longer)
    std::vector<float> stereoSamples = {
        0.25f, 0.25f,
        -0.125f, -0.125f,
        0.0625f, 0.0625f,
        -0.03125f, -0.03125f,
        0.015625f, 0.015625f,
        -0.0078125f, -0.0078125f
    };
    writeStereoWav(track2.path(), 48000, stereoSamples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}},
        {track2.pathString(), {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 6U);
    EXPECT_GT(result.peakLinear, 0.0f);

    // Read back and verify
    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 12U);

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(output.path()));
    EXPECT_EQ(reader.channels(), 2U);
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Float32);
    EXPECT_EQ(reader.totalFrames(), 6U);
}

TEST(OfflineMixdownTest, WithGainAndPan) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    // Track 1: mono at 0.5, gain 2.0, pan left
    std::vector<float> monoSamples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, monoSamples, dsp::WavFormat::Float32);

    // Track 2: mono at 0.5, gain 1.0, pan right
    writeMonoWav(track2.path(), 48000, monoSamples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {2.0f, -1.0f, false, false}},  // Gain 2, pan left
        {track2.pathString(), {1.0f, 1.0f, false, false}}   // Gain 1, pan right
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 2U);

    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 4U);

    // Track 1 pan left: L = 0.5 * 2.0 * 1.0 = 1.0, R = 0
    // Track 2 pan right: L = 0, R = 0.5 * 1.0 * 1.0 = 0.5
    assertFramesNear(std::vector<float>{1.0f, 0.0f, 1.0f, 0.0f},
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

    // Track 1: solo
    // Track 2: muted
    // Track 3: normal
    // Expected: only track 1 plays (solo overrides mute)
    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, true}},   // solo
        {track2.pathString(), {1.0f, 0.0f, true, false}},   // muted
        {track3.pathString(), {1.0f, 0.0f, false, false}}   // normal
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.framesWritten, 2U);

    auto outputSamples = readWavAllFrames(output.path());
    EXPECT_EQ(outputSamples.size(), 4U);

    // Only track 1 (solo) should be heard, at center pan
    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const float expected = 0.5f * centerGain;
    assertFramesNear(std::vector<float>{expected, expected, expected, expected},
                     outputSamples);
}

TEST(OfflineMixdownTest, MasterGainApplied) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {1.0f, 1.0f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 0.5f, 2);

    EXPECT_TRUE(result.ok) << result.error;

    auto outputSamples = readWavAllFrames(output.path());
    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    const float expected = 1.0f * centerGain * 0.5f;
    assertFramesNear(std::vector<float>{expected, expected, expected, expected},
                     outputSamples);
}

TEST(OfflineMixdownTest, PeakLinearReported) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    // Signal with known peak
    std::vector<float> samples = {0.5f, -0.75f, 0.25f, -1.0f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_TRUE(result.ok) << result.error;
    // Peak should be 1.0 * centerGain = ~0.7071
    const float centerGain = std::cos(3.14159265358979323846f / 4.0f);
    EXPECT_NEAR(centerGain, result.peakLinear, 1e-3f);
}

TEST(OfflineMixdownTest, NonExistentInputFileReturnsError) {
    TemporaryWavFile output;

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {"/nonexistent/path/track.wav", {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Pcm24);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, InvalidBlockSizeReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 0);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, InvalidMasterGainReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile output;

    std::vector<float> samples = {0.5f, 0.5f};
    writeMonoWav(track1.path(), 48000, samples, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, -1.0f, 2);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(OfflineMixdownTest, AllTracksEmptyReturnsError) {
    TemporaryWavFile track1;
    TemporaryWavFile track2;
    TemporaryWavFile output;

    // Empty files (0 frames)
    writeMonoWav(track1.path(), 48000, {}, dsp::WavFormat::Float32);
    writeMonoWav(track2.path(), 48000, {}, dsp::WavFormat::Float32);

    std::vector<dsp::MixdownTrackSpec> tracks = {
        {track1.pathString(), {1.0f, 0.0f, false, false}},
        {track2.pathString(), {1.0f, 0.0f, false, false}}
    };

    auto result = dsp::exportMixToWav(tracks, output.pathString(), dsp::WavFormat::Float32, 1.0f, 2);

    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
    EXPECT_NE(result.error.find("empty"), std::string::npos);
}