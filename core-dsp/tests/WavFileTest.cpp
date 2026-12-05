#include "dsp/WavFile.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

namespace {

class TemporaryWavFile {
  public:
    TemporaryWavFile() {
        static std::atomic<std::uint64_t> nextId{0};
        path_ = std::filesystem::temp_directory_path() /
                ("android_daw_wav_" + std::to_string(nextId.fetch_add(1)) + ".wav");
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    ~TemporaryWavFile() {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    const std::filesystem::path &path() const noexcept { return path_; }

  private:
    std::filesystem::path path_;
};

void AppendFourCc(std::vector<std::uint8_t> &bytes, const char (&id)[5]) {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes.push_back(static_cast<std::uint8_t>(id[i]));
    }
}

void AppendU16Le(std::vector<std::uint8_t> &bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

void AppendU32Le(std::vector<std::uint8_t> &bytes, std::uint32_t value) {
    for (unsigned int shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

void StoreU32Le(std::vector<std::uint8_t> &bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned int shift = 0; shift < 32; shift += 8) {
        bytes[offset + shift / 8] = static_cast<std::uint8_t>((value >> shift) & 0xFFU);
    }
}

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input),
                                     std::istreambuf_iterator<char>());
}

void VerifyFloat32RoundTrip(std::uint16_t channels) {
    TemporaryWavFile temporaryFile;
    const std::vector<float> samples{-1.0F, -0.75F, 0.125F, 0.0F, 0.25F, 0.5F, 0.999F, 1.0F};
    ASSERT_EQ(samples.size() % channels, 0U);
    const std::size_t frames = samples.size() / channels;

    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(temporaryFile.path(), 48000, channels, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(samples.data(), frames));
    ASSERT_TRUE(writer.close());

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.channels(), channels);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Float32);
    EXPECT_EQ(reader.totalFrames(), frames);

    std::vector<float> decoded(samples.size());
    EXPECT_EQ(reader.readFrames(decoded.data(), frames), frames);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        EXPECT_FLOAT_EQ(decoded[i], samples[i]);
    }
    EXPECT_EQ(reader.readFrames(decoded.data(), 1), 0U);
}

void VerifyPcm24RoundTrip(std::uint16_t channels) {
    TemporaryWavFile temporaryFile;
    const std::vector<float> samples{-2.0F,  -1.0F,   -0.5F, -0.000001F, 0.0F, 0.000001F,
                                     0.125F, -0.125F, 0.5F,  0.999999F,  1.0F, 1.5F};
    ASSERT_EQ(samples.size() % channels, 0U);
    const std::size_t frames = samples.size() / channels;

    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(temporaryFile.path(), 48000, channels, dsp::WavFormat::Pcm24));
    ASSERT_TRUE(writer.writeFrames(samples.data(), frames));
    ASSERT_TRUE(writer.close());

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.channels(), channels);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Pcm24);
    EXPECT_EQ(reader.totalFrames(), frames);

    std::vector<float> decoded(samples.size());
    EXPECT_EQ(reader.readFrames(decoded.data(), frames), frames);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const float clamped = std::clamp(samples[i], -1.0F, 1.0F);
        EXPECT_NEAR(decoded[i], clamped, 1e-6F) << "sample index " << i;
    }
}

TEST(WavFileTest, Float32RoundTripsMonoAt48kHz) { VerifyFloat32RoundTrip(1); }

TEST(WavFileTest, Float32RoundTripsStereoAt48kHz) { VerifyFloat32RoundTrip(2); }

TEST(WavFileTest, Pcm24RoundTripsMonoAt48kHzWithClipping) { VerifyPcm24RoundTrip(1); }

TEST(WavFileTest, Pcm24RoundTripsStereoAt48kHzWithClipping) { VerifyPcm24RoundTrip(2); }

TEST(WavFileTest, Pcm24WritesSignedLittleEndianBoundarySamplesAndPaddedDataChunk) {
    TemporaryWavFile temporaryFile;
    const std::array<float, 3> samples{-1.0F, 0.0F, 1.0F};

    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(temporaryFile.path(), 48000, 1, dsp::WavFormat::Pcm24));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size()));
    ASSERT_TRUE(writer.close());

    const auto bytes = ReadFileBytes(temporaryFile.path());
    ASSERT_EQ(bytes.size(), 54U); // 44-byte header + 9 data bytes + RIFF pad byte.
    EXPECT_EQ(bytes[4], 46U);     // RIFF chunk size = 36 + 9 + 1.
    EXPECT_EQ(bytes[40], 9U);     // data chunk size excludes its pad byte.
    EXPECT_EQ(bytes[44], 0U);
    EXPECT_EQ(bytes[45], 0U);
    EXPECT_EQ(bytes[46], 0x80U); // -8388608
    EXPECT_EQ(bytes[47], 0U);
    EXPECT_EQ(bytes[48], 0U);
    EXPECT_EQ(bytes[49], 0U);
    EXPECT_EQ(bytes[50], 0xFFU);
    EXPECT_EQ(bytes[51], 0xFFU);
    EXPECT_EQ(bytes[52], 0x7FU); // +8388607
    EXPECT_EQ(bytes[53], 0U);

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.totalFrames(), 3U);
    std::array<float, 3> decoded{};
    EXPECT_EQ(reader.readFrames(decoded.data(), decoded.size()), decoded.size());
    EXPECT_FLOAT_EQ(decoded[0], -1.0F);
    EXPECT_FLOAT_EQ(decoded[1], 0.0F);
    EXPECT_NEAR(decoded[2], 1.0F, 1e-6F);
}

TEST(WavFileTest, ReaderSkipsUnknownOddSizedJunkAndFactChunks) {
    TemporaryWavFile temporaryFile;
    std::vector<std::uint8_t> bytes;
    AppendFourCc(bytes, "RIFF");
    AppendU32Le(bytes, 0); // Patched after all chunks are appended.
    AppendFourCc(bytes, "WAVE");

    AppendFourCc(bytes, "JUNK");
    AppendU32Le(bytes, 3);
    bytes.insert(bytes.end(), {0x11U, 0x22U, 0x33U, 0U}); // odd payload plus pad

    AppendFourCc(bytes, "fmt ");
    AppendU32Le(bytes, 16);
    AppendU16Le(bytes, 3); // IEEE float
    AppendU16Le(bytes, 1);
    AppendU32Le(bytes, 48000);
    AppendU32Le(bytes, 192000);
    AppendU16Le(bytes, 4);
    AppendU16Le(bytes, 32);

    AppendFourCc(bytes, "fact");
    AppendU32Le(bytes, 4);
    AppendU32Le(bytes, 1);

    AppendFourCc(bytes, "data");
    AppendU32Le(bytes, 4);
    AppendU32Le(bytes, std::bit_cast<std::uint32_t>(0.375F));
    StoreU32Le(bytes, 4, static_cast<std::uint32_t>(bytes.size() - 8));

    {
        std::ofstream output(temporaryFile.path(), std::ios::binary);
        ASSERT_TRUE(output.good());
        output.write(reinterpret_cast<const char *>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.totalFrames(), 1U);
    float sample = 0.0F;
    EXPECT_EQ(reader.readFrames(&sample, 1), 1U);
    EXPECT_FLOAT_EQ(sample, 0.375F);
}

TEST(WavFileTest, SeekFrameReadsFromRequestedPosition) {
    TemporaryWavFile temporaryFile;
    const std::array<float, 10> samples{-0.5F, 0.5F,  -0.4F, 0.4F,  -0.3F,
                                        0.3F,  -0.2F, 0.2F,  -0.1F, 0.1F};

    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(temporaryFile.path(), 44100, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(samples.data(), 5));
    ASSERT_TRUE(writer.close());

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    ASSERT_TRUE(reader.seekFrame(2));
    std::array<float, 4> decoded{};
    EXPECT_EQ(reader.readFrames(decoded.data(), 2), 2U);
    for (std::size_t i = 0; i < decoded.size(); ++i) {
        EXPECT_FLOAT_EQ(decoded[i], samples[4 + i]);
    }
    EXPECT_TRUE(reader.seekFrame(5));
    EXPECT_EQ(reader.readFrames(decoded.data(), 1), 0U);
    EXPECT_FALSE(reader.seekFrame(6));
}

TEST(WavFileTest, ReaderRejectsMissingAndCorruptFiles) {
    TemporaryWavFile missing;
    dsp::WavReader reader;
    EXPECT_FALSE(reader.open(missing.path()));

    TemporaryWavFile corrupt;
    {
        std::ofstream output(corrupt.path(), std::ios::binary);
        ASSERT_TRUE(output.good());
        output.write("not a wave", 10);
        ASSERT_TRUE(output.good());
    }
    EXPECT_FALSE(reader.open(corrupt.path()));
}

void VerifyPcm16RoundTrip(std::uint16_t channels) {
    TemporaryWavFile temporaryFile;
    const std::vector<float> samples{-1.0F, -0.75F, 0.125F, 0.0F, 0.25F, 0.5F, 0.999F, 1.0F};
    ASSERT_EQ(samples.size() % channels, 0U);
    const std::size_t frames = samples.size() / channels;

    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(temporaryFile.path(), 48000, channels, dsp::WavFormat::Pcm16));
    ASSERT_TRUE(writer.writeFrames(samples.data(), frames));
    ASSERT_TRUE(writer.close());

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.channels(), channels);
    EXPECT_EQ(reader.format(), dsp::WavFormat::Pcm16);
    EXPECT_EQ(reader.totalFrames(), frames);

    std::vector<float> decoded(samples.size());
    EXPECT_EQ(reader.readFrames(decoded.data(), frames), frames);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const float clamped = std::clamp(samples[i], -1.0F, 1.0F);
        EXPECT_NEAR(decoded[i], clamped, 1.0F / 32768.0F + 1e-6F) << "sample index " << i;
    }
}

TEST(WavFileTest, Pcm16RoundTripsMonoAt48kHz) { VerifyPcm16RoundTrip(1); }

TEST(WavFileTest, Pcm16RoundTripsStereoAt48kHz) { VerifyPcm16RoundTrip(2); }

TEST(WavFileTest, Pcm16BoundarySamplesAndClipping) {
    TemporaryWavFile temporaryFile;
    const std::array<float, 4> samples{-1.5F, -1.0F, 1.0F, 1.5F};

    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(temporaryFile.path(), 48000, 1, dsp::WavFormat::Pcm16));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size()));
    ASSERT_TRUE(writer.close());

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.totalFrames(), samples.size());

    std::vector<float> decoded(samples.size());
    EXPECT_EQ(reader.readFrames(decoded.data(), samples.size()), samples.size());
    EXPECT_NEAR(decoded[0], -1.0F, 1e-6F);
    EXPECT_NEAR(decoded[1], -1.0F, 1e-6F);
    EXPECT_NEAR(decoded[2], 1.0F, 1.0F / 32768.0F);
    EXPECT_NEAR(decoded[3], 1.0F, 1.0F / 32768.0F);
}

TEST(WavFileTest, Pcm16ReaderSkipsUnknownChunk) {
    TemporaryWavFile temporaryFile;
    std::vector<std::uint8_t> bytes;
    AppendFourCc(bytes, "RIFF");
    AppendU32Le(bytes, 0);
    AppendFourCc(bytes, "WAVE");

    AppendFourCc(bytes, "JUNK");
    AppendU32Le(bytes, 3);
    bytes.insert(bytes.end(), {0x11U, 0x22U, 0x33U, 0U});

    AppendFourCc(bytes, "fmt ");
    AppendU32Le(bytes, 16);
    AppendU16Le(bytes, 1); // PCM
    AppendU16Le(bytes, 1);
    AppendU32Le(bytes, 48000);
    AppendU32Le(bytes, 96000);
    AppendU16Le(bytes, 2);
    AppendU16Le(bytes, 16);

    AppendFourCc(bytes, "data");
    AppendU32Le(bytes, 2);
    AppendU16Le(bytes, static_cast<std::uint16_t>(0.375F * 32768.0F));
    StoreU32Le(bytes, 4, static_cast<std::uint32_t>(bytes.size() - 8));

    {
        std::ofstream output(temporaryFile.path(), std::ios::binary);
        ASSERT_TRUE(output.good());
        output.write(reinterpret_cast<const char *>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(temporaryFile.path()));
    EXPECT_EQ(reader.totalFrames(), 1U);
    float sample = 0.0F;
    EXPECT_EQ(reader.readFrames(&sample, 1), 1U);
    EXPECT_NEAR(sample, 0.375F, 1.0F / 32768.0F + 1e-6F);
}

TEST(WavFileTest, WriterRejectsUnsupportedParametersAndHandlesEmptyWrite) {
    TemporaryWavFile temporaryFile;
    dsp::WavWriter writer;
    EXPECT_FALSE(writer.open(temporaryFile.path(), 0, 1, dsp::WavFormat::Float32));
    EXPECT_FALSE(writer.open(temporaryFile.path(), 48000, 3, dsp::WavFormat::Float32));
    EXPECT_FALSE(writer.open(temporaryFile.path(), 48000, 1, static_cast<dsp::WavFormat>(99)));
    ASSERT_TRUE(writer.open(temporaryFile.path(), 96000, 1, dsp::WavFormat::Float32));
    EXPECT_TRUE(writer.writeFrames(nullptr, 0));
    EXPECT_FALSE(writer.writeFrames(nullptr, 1));
    EXPECT_TRUE(writer.close());
}

} // namespace
