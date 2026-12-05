#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>

namespace dsp {

enum class WavFormat : std::uint16_t {
    Pcm24 = 1,
    Pcm16 = 2,
    Float32 = 3,
};

class WavWriter final {
  public:
    WavWriter() = default;
    ~WavWriter();

    WavWriter(const WavWriter &) = delete;
    WavWriter &operator=(const WavWriter &) = delete;
    WavWriter(WavWriter &&) = delete;
    WavWriter &operator=(WavWriter &&) = delete;

    bool open(const std::filesystem::path &path, std::uint32_t sampleRate, std::uint16_t channels,
              WavFormat format);
    bool writeFrames(const float *interleavedData, std::size_t numFrames);
    bool close();

  private:
    bool writePlaceholderHeader();

    std::fstream file_;
    std::uint32_t sampleRate_ = 0;
    std::uint16_t channels_ = 0;
    std::uint16_t bitsPerSample_ = 0;
    std::uint16_t blockAlign_ = 0;
    WavFormat format_ = WavFormat::Pcm24;
    std::uint64_t dataBytesWritten_ = 0;
    bool failed_ = false;
};

class WavReader final {
  public:
    WavReader() = default;
    ~WavReader() = default;

    WavReader(const WavReader &) = delete;
    WavReader &operator=(const WavReader &) = delete;
    WavReader(WavReader &&) = delete;
    WavReader &operator=(WavReader &&) = delete;

    bool open(const std::filesystem::path &path);
    void close() noexcept;
    std::size_t readFrames(float *interleavedDest, std::size_t maxFrames);
    bool seekFrame(std::size_t frameIndex);

    [[nodiscard]] std::uint32_t sampleRate() const noexcept { return sampleRate_; }
    [[nodiscard]] std::uint16_t channels() const noexcept { return channels_; }
    [[nodiscard]] WavFormat format() const noexcept { return format_; }
    [[nodiscard]] std::size_t totalFrames() const noexcept { return totalFrames_; }

  private:
    void resetMetadata() noexcept;

    std::ifstream file_;
    std::uint32_t sampleRate_ = 0;
    std::uint16_t channels_ = 0;
    std::uint16_t bitsPerSample_ = 0;
    std::uint16_t blockAlign_ = 0;
    WavFormat format_ = WavFormat::Pcm24;
    std::uint64_t dataOffset_ = 0;
    std::uint64_t dataBytes_ = 0;
    std::size_t totalFrames_ = 0;
    std::size_t currentFrame_ = 0;
    bool readFailed_ = false;
};

} // namespace dsp
