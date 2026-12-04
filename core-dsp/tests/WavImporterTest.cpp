#include "dsp/WavImporter.h"
#include "dsp/WavFile.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

namespace {

class TemporaryPath {
  public:
    explicit TemporaryPath(const std::string &suffix) {
        static std::atomic<std::uint64_t> nextId{0};
        path_ = std::filesystem::temp_directory_path() /
                ("android_daw_import_" + std::to_string(nextId.fetch_add(1)) + suffix);
        std::error_code error;
        std::filesystem::remove(path_, error);
        std::filesystem::remove(std::filesystem::path(path_.string() + ".tmp"), error);
    }
    ~TemporaryPath() {
        std::error_code error;
        std::filesystem::remove(path_, error);
        std::filesystem::remove(std::filesystem::path(path_.string() + ".tmp"), error);
    }
    const std::filesystem::path &path() const noexcept { return path_; }

  private:
    std::filesystem::path path_;
};

void WriteWav(const std::filesystem::path &path, std::uint32_t sampleRate, std::uint16_t channels,
              dsp::WavFormat format, const std::vector<float> &samples) {
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(path, sampleRate, channels, format));
    ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size() / channels));
    ASSERT_TRUE(writer.close());
}

std::vector<float> ReadAll(const std::filesystem::path &path) {
    dsp::WavReader reader;
    if (!reader.open(path)) {
        return {};
    }
    std::vector<float> out(reader.totalFrames() * reader.channels());
    reader.readFrames(out.data(), reader.totalFrames());
    reader.close();
    return out;
}

void AppendFourCc(std::vector<std::uint8_t> &bytes, const char (&id)[5]) {
    for (int i = 0; i < 4; ++i) {
        bytes.push_back(static_cast<std::uint8_t>(id[i]));
    }
}

void AppendU16(std::vector<std::uint8_t> &bytes, std::uint16_t v) {
    bytes.push_back(v & 0xFF);
    bytes.push_back((v >> 8) & 0xFF);
}

void AppendU32(std::vector<std::uint8_t> &bytes, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        bytes.push_back((v >> (8 * i)) & 0xFF);
    }
}

void WriteRawWav(const std::filesystem::path &path, std::uint16_t audioFormat,
                 std::uint16_t channels, std::uint32_t sampleRate, std::uint16_t bitsPerSample,
                 const std::vector<std::uint8_t> &payload) {
    const std::uint16_t bytesPerSample = bitsPerSample / 8;
    const std::uint16_t blockAlign = channels * bytesPerSample;
    std::vector<std::uint8_t> bytes;
    AppendFourCc(bytes, "RIFF");
    AppendU32(bytes, 0);
    AppendFourCc(bytes, "WAVE");
    AppendFourCc(bytes, "fmt ");
    AppendU32(bytes, 16);
    AppendU16(bytes, audioFormat);
    AppendU16(bytes, channels);
    AppendU32(bytes, sampleRate);
    AppendU32(bytes, sampleRate * blockAlign);
    AppendU16(bytes, blockAlign);
    AppendU16(bytes, bitsPerSample);
    AppendFourCc(bytes, "data");
    AppendU32(bytes, static_cast<std::uint32_t>(payload.size()));
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    const std::uint32_t riffSize = static_cast<std::uint32_t>(bytes.size() - 8);
    bytes[4] = riffSize & 0xFF;
    bytes[5] = (riffSize >> 8) & 0xFF;
    bytes[6] = (riffSize >> 16) & 0xFF;
    bytes[7] = (riffSize >> 24) & 0xFF;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

} // namespace

TEST(WavImporterTest, ImportsPcm16MonoAndResamples) {
    TemporaryPath src(".wav");
    TemporaryPath dst(".wav");
    const std::vector<float> samples(44100, 0.25F);
    WriteWav(src.path(), 44100, 1, dsp::WavFormat::Pcm16, samples);

    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::Ok);
    EXPECT_EQ(result.sampleRate, 48000U);
    EXPECT_EQ(result.channels, 1U);
    EXPECT_EQ(result.frames, 48000);

    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(dst.path()));
    EXPECT_EQ(reader.format(), dsp::WavFormat::Pcm24);
    EXPECT_EQ(reader.sampleRate(), 48000U);
    EXPECT_EQ(reader.channels(), 1U);
    EXPECT_EQ(reader.totalFrames(), 48000U);
}

TEST(WavImporterTest, ImportsPcm24StereoSameRateBitExact) {
    TemporaryPath src(".wav");
    TemporaryPath dst(".wav");
    std::vector<float> samples;
    for (std::size_t i = 0; i < 200; ++i) {
        samples.push_back(0.1F * static_cast<float>(i % 7));
        samples.push_back(-0.2F * static_cast<float>(i % 5));
    }
    WriteWav(src.path(), 48000, 2, dsp::WavFormat::Pcm24, samples);

    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.frames, 200);

    const auto srcSamples = ReadAll(src.path());
    const auto dstSamples = ReadAll(dst.path());
    ASSERT_EQ(srcSamples.size(), dstSamples.size());
    for (std::size_t i = 0; i < srcSamples.size(); ++i) {
        EXPECT_FLOAT_EQ(srcSamples[i], dstSamples[i]);
    }
}

TEST(WavImporterTest, ImportsFloat32) {
    TemporaryPath src(".wav");
    TemporaryPath dst(".wav");
    std::vector<float> samples(1000, 0.5F);
    WriteWav(src.path(), 44100, 1, dsp::WavFormat::Float32, samples);

    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 44100);
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.frames, 1000);
    EXPECT_EQ(ReadAll(dst.path()).size(), 1000U);
}

TEST(WavImporterTest, Resamples44kTo48k) {
    TemporaryPath src(".wav");
    TemporaryPath dst(".wav");
    std::vector<float> samples(44100, 0.0F);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5F * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 1000.0 *
                                                        static_cast<double>(i) / 44100.0));
    }
    WriteWav(src.path(), 44100, 1, dsp::WavFormat::Pcm24, samples);

    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.frames, 48000);
}

TEST(WavImporterTest, TooManyChannelsReturnsError) {
    TemporaryPath src(".wav");
    std::vector<std::uint8_t> payload(6, 0);
    WriteRawWav(src.path(), 1, 3, 48000, 16, payload);
    TemporaryPath dst(".wav");
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::TooManyChannels);
}

TEST(WavImporterTest, BadHeaderReturnsError) {
    TemporaryPath src(".wav");
    {
        std::ofstream out(src.path(), std::ios::binary);
        out.write("not a wave", 10);
    }
    TemporaryPath dst(".wav");
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::BadHeader);
}

TEST(WavImporterTest, EmptyFileReturnsBadHeader) {
    TemporaryPath src(".wav");
    {
        std::ofstream out(src.path(), std::ios::binary);
    }
    TemporaryPath dst(".wav");
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::BadHeader);
}

TEST(WavImporterTest, NoFramesReturnsError) {
    TemporaryPath src(".wav");
    WriteRawWav(src.path(), 1, 1, 48000, 16, {});
    TemporaryPath dst(".wav");
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::NoFrames);
}

TEST(WavImporterTest, UnsupportedFormatReturnsError) {
    TemporaryPath src(".wav");
    std::vector<std::uint8_t> payload(2, 0);
    WriteRawWav(src.path(), 2, 1, 48000, 16, payload);
    TemporaryPath dst(".wav");
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::UnsupportedFormat);
}

TEST(WavImporterTest, FileNotFoundReturnsError) {
    TemporaryPath dst(".wav");
    const auto result =
        dsp::importAndNormalize(std::filesystem::path("/no/such/file.wav"), dst.path(), 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::FileNotFound);
}

TEST(WavImporterTest, AtomicWriteRemovesTmpOnSuccess) {
    TemporaryPath src(".wav");
    TemporaryPath dst(".wav");
    std::vector<float> samples(100, 0.25F);
    WriteWav(src.path(), 48000, 1, dsp::WavFormat::Pcm16, samples);
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 48000);
    ASSERT_TRUE(result.ok);
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(dst.path().string() + ".tmp")));
}

TEST(WavImporterTest, AtomicWriteNoTmpLeftOnBadDstDir) {
    TemporaryPath src(".wav");
    std::vector<float> samples(100, 0.25F);
    WriteWav(src.path(), 48000, 1, dsp::WavFormat::Pcm16, samples);
    const std::filesystem::path badDst = std::filesystem::path("/proc/cannot/write.wav");
    const auto result = dsp::importAndNormalize(src.path(), badDst, 48000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::WriteError);
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(badDst.string() + ".tmp")));
}

TEST(WavImporterTest, TooLongReturnsError) {
    TemporaryPath src(".wav");
    TemporaryPath dst(".wav");
    std::vector<float> samples(4200, 0.1F);
    WriteWav(src.path(), 1, 1, dsp::WavFormat::Pcm24, samples);
    const auto result = dsp::importAndNormalize(src.path(), dst.path(), 32000);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.errorCode, dsp::WavImportError::TooLong);
}
