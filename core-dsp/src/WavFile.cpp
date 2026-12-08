#include "dsp/WavFile.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ios>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>

#ifdef CORE_DSP_TEST_WAV_READ_HOOK
#include <functional>
#include <utility>
#endif

namespace dsp {
#ifdef CORE_DSP_TEST_WAV_WRITE_HOOK
namespace test {
void (*beforeWavWrite)(std::ostream &) = nullptr;
void (*beforeWavFlush)(std::ostream &) = nullptr;
} // namespace test
#endif
#ifdef CORE_DSP_TEST_WAV_READ_HOOK
namespace test {
thread_local std::function<void()> beforeNextPcmRead;
} // namespace test
#endif

namespace {

constexpr std::uint64_t kRiffHeaderBytes = 44;
constexpr std::uint64_t kMaximumRiffSize = std::numeric_limits<std::uint32_t>::max();
constexpr std::int32_t kPcm24Minimum = -8'388'608;
constexpr std::int32_t kPcm24Maximum = 8'388'607;
constexpr std::int16_t kPcm16Minimum = -32768;
constexpr std::int16_t kPcm16Maximum = 32767;

static_assert(sizeof(float) == sizeof(std::uint32_t));
static_assert(std::numeric_limits<float>::is_iec559,
              "Float32 WAV requires IEEE-754 single-precision float");

std::uint16_t ReadU16Le(const std::uint8_t *bytes) noexcept {
    return static_cast<std::uint16_t>(bytes[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[1]) << 8U);
}

std::uint32_t ReadU32Le(const std::uint8_t *bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

void StoreU16Le(std::uint8_t *bytes, std::uint16_t value) noexcept {
    bytes[0] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void StoreU32Le(std::uint8_t *bytes, std::uint32_t value) noexcept {
    for (unsigned int shift = 0; shift < 32; shift += 8) {
        bytes[shift / 8] = static_cast<std::uint8_t>((value >> shift) & 0xFFU);
    }
}

bool ReadExact(std::istream &input, std::uint8_t *destination, std::size_t byteCount) {
    if (byteCount > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        return false;
    }
    input.read(reinterpret_cast<char *>(destination), static_cast<std::streamsize>(byteCount));
    return input.gcount() == static_cast<std::streamsize>(byteCount);
}

bool HasFourCc(const std::uint8_t *bytes, const char (&fourCc)[5]) noexcept {
    return std::memcmp(bytes, fourCc, 4) == 0;
}

std::uint16_t BitsPerSampleFor(WavFormat format) noexcept {
    switch (format) {
    case WavFormat::Pcm16:
        return 16;
    case WavFormat::Pcm24:
        return 24;
    case WavFormat::Float32:
        return 32;
    }
    return 0;
}

std::uint16_t AudioFormatCode(WavFormat format) noexcept {
    switch (format) {
    case WavFormat::Pcm16:
        return 1;
    case WavFormat::Pcm24:
        return 1;
    case WavFormat::Float32:
        return 3;
    }
    return 0;
}

std::uint8_t BytesPerSample(WavFormat format) noexcept {
    switch (format) {
    case WavFormat::Pcm16:
        return 2;
    case WavFormat::Pcm24:
        return 3;
    case WavFormat::Float32:
        return 4;
    }
    return 0;
}

float ClampNormalizedSample(float sample) noexcept {
    if (std::isnan(sample)) {
        return 0.0F;
    }
    return std::clamp(sample, -1.0F, 1.0F);
}

std::int32_t QuantizePcm24(float sample) noexcept {
    if (std::isnan(sample)) {
        sample = 0.0F;
    }
    sample = std::clamp(sample, -1.0F, 1.0F);
    if (sample <= -1.0F) {
        return kPcm24Minimum;
    }
    if (sample >= 1.0F) {
        return kPcm24Maximum;
    }

    const double scale = sample < 0.0F ? 8'388'608.0 : 8'388'607.0;
    return static_cast<std::int32_t>(std::llround(static_cast<double>(sample) * scale));
}

std::int16_t QuantizePcm16(float sample) noexcept {
    if (std::isnan(sample)) {
        sample = 0.0F;
    }
    sample = std::clamp(sample, -1.0F, 1.0F);
    const long long value = std::llround(static_cast<double>(sample) * 32768.0);
    if (value < kPcm16Minimum) {
        return kPcm16Minimum;
    }
    if (value > kPcm16Maximum) {
        return kPcm16Maximum;
    }
    return static_cast<std::int16_t>(value);
}

float DecodePcm24(const std::uint8_t *bytes) noexcept {
    const std::uint32_t raw = static_cast<std::uint32_t>(bytes[0]) |
                              (static_cast<std::uint32_t>(bytes[1]) << 8U) |
                              (static_cast<std::uint32_t>(bytes[2]) << 16U);
    std::int32_t value = static_cast<std::int32_t>(raw);
    if ((raw & 0x800000U) != 0) {
        value -= 0x1000000;
    }
    return static_cast<float>(value) / 8'388'608.0F;
}

float DecodePcm16(const std::uint8_t *bytes) noexcept {
    const std::int16_t value = static_cast<std::int16_t>(ReadU16Le(bytes));
    return static_cast<float>(value) / 32768.0F;
}

bool WriteU32Le(std::ostream &output, std::uint32_t value) {
    std::array<std::uint8_t, 4> bytes{};
    StoreU32Le(bytes.data(), value);
    output.write(reinterpret_cast<const char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(output);
}

} // namespace

WavWriter::~WavWriter() { (void)close(); }

bool WavWriter::open(const std::filesystem::path &path, std::uint32_t sampleRate,
                     std::uint16_t channels, WavFormat format) {
    if (file_.is_open() && !close()) {
        return false;
    }
    file_.clear();
    sampleRate_ = 0;
    channels_ = 0;
    bitsPerSample_ = 0;
    blockAlign_ = 0;
    dataBytesWritten_ = 0;
    failed_ = false;

    const std::uint16_t bitsPerSample = BitsPerSampleFor(format);
    const std::uint8_t bytesPerSample = BytesPerSample(format);
    if (sampleRate == 0 || (channels != 1 && channels != 2) || bitsPerSample == 0 ||
        bytesPerSample == 0) {
        return false;
    }

    const std::uint16_t blockAlign = static_cast<std::uint16_t>(channels * bytesPerSample);
    const std::uint64_t byteRate = static_cast<std::uint64_t>(sampleRate) * blockAlign;
    if (byteRate > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    sampleRate_ = sampleRate;
    channels_ = channels;
    bitsPerSample_ = bitsPerSample;
    blockAlign_ = blockAlign;
    format_ = format;

    file_.open(path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!file_.is_open() || !writePlaceholderHeader()) {
        failed_ = true;
        if (file_.is_open()) {
            file_.close();
        }
        file_.clear();
        return false;
    }
    return true;
}

bool WavWriter::writePlaceholderHeader() {
    std::array<std::uint8_t, kRiffHeaderBytes> header{};
    std::memcpy(header.data(), "RIFF", 4);
    StoreU32Le(header.data() + 4, 36);
    std::memcpy(header.data() + 8, "WAVE", 4);
    std::memcpy(header.data() + 12, "fmt ", 4);
    StoreU32Le(header.data() + 16, 16);
    StoreU16Le(header.data() + 20, AudioFormatCode(format_));
    StoreU16Le(header.data() + 22, channels_);
    StoreU32Le(header.data() + 24, sampleRate_);
    const std::uint64_t byteRate = static_cast<std::uint64_t>(sampleRate_) * blockAlign_;
    StoreU32Le(header.data() + 28, static_cast<std::uint32_t>(byteRate));
    StoreU16Le(header.data() + 32, blockAlign_);
    StoreU16Le(header.data() + 34, bitsPerSample_);
    std::memcpy(header.data() + 36, "data", 4);
    StoreU32Le(header.data() + 40, 0);

    file_.write(reinterpret_cast<const char *>(header.data()),
                static_cast<std::streamsize>(header.size()));
    return static_cast<bool>(file_);
}

bool WavWriter::writeFrames(const float *interleavedData, std::size_t numFrames) {
#ifdef CORE_DSP_TEST_WAV_WRITE_HOOK
    if (test::beforeWavWrite)
        test::beforeWavWrite(file_);
#endif
    if (!file_.is_open() || failed_) {
        return false;
    }
    if (numFrames == 0) {
        return true;
    }
    if (interleavedData == nullptr ||
        numFrames > std::numeric_limits<std::size_t>::max() / blockAlign_) {
        return false;
    }

    const std::size_t byteCount = numFrames * blockAlign_;
    if (byteCount > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()) ||
        byteCount > std::numeric_limits<std::uint64_t>::max() - dataBytesWritten_) {
        return false;
    }
    const std::uint64_t newDataBytes = dataBytesWritten_ + byteCount;
    const std::uint64_t riffSize = 36 + newDataBytes + (newDataBytes & 1U);
    if (newDataBytes > kMaximumRiffSize || riffSize > kMaximumRiffSize ||
        44 + newDataBytes >
            static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return false;
    }

    const std::size_t sampleCount = numFrames * channels_;
    const std::uint8_t bytesPerSample = BytesPerSample(format_);
    std::vector<std::uint8_t> encoded;
    try {
        encoded.resize(byteCount);
    } catch (const std::bad_alloc &) {
        return false;
    } catch (const std::length_error &) {
        return false;
    }

    for (std::size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
        const float sample = interleavedData[sampleIndex];
        std::uint8_t *destination = encoded.data() + sampleIndex * bytesPerSample;
        if (format_ == WavFormat::Pcm16) {
            const std::uint16_t value = static_cast<std::uint16_t>(QuantizePcm16(sample));
            StoreU16Le(destination, value);
        } else if (format_ == WavFormat::Pcm24) {
            const std::uint32_t value =
                static_cast<std::uint32_t>(QuantizePcm24(sample)) & 0x00FFFFFFU;
            destination[0] = static_cast<std::uint8_t>(value & 0xFFU);
            destination[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
            destination[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
        } else {
            StoreU32Le(destination, std::bit_cast<std::uint32_t>(sample));
        }
    }

    file_.write(reinterpret_cast<const char *>(encoded.data()),
                static_cast<std::streamsize>(encoded.size()));
    if (!file_) {
        failed_ = true;
        return false;
    }
    dataBytesWritten_ = newDataBytes;
    return true;
}

bool WavWriter::close() {
    if (!file_.is_open()) {
        return !failed_;
    }

    bool success = !failed_;
    const std::uint64_t riffSize = 36 + dataBytesWritten_ + (dataBytesWritten_ & 1U);
    if (dataBytesWritten_ > kMaximumRiffSize || riffSize > kMaximumRiffSize) {
        success = false;
    } else {
        if ((dataBytesWritten_ & 1U) != 0) {
            file_.clear();
            const auto padOffset =
                static_cast<std::streamoff>(kRiffHeaderBytes + dataBytesWritten_);
            file_.seekp(padOffset, std::ios::beg);
            const char pad = 0;
            file_.write(&pad, 1);
            if (!file_) {
                success = false;
            }
        }

        file_.clear();
        file_.seekp(4, std::ios::beg);
        const bool wroteRiffSize = WriteU32Le(file_, static_cast<std::uint32_t>(riffSize));
        file_.seekp(40, std::ios::beg);
        const bool wroteDataSize = WriteU32Le(file_, static_cast<std::uint32_t>(dataBytesWritten_));
#ifdef CORE_DSP_TEST_WAV_WRITE_HOOK
        if (test::beforeWavFlush)
            test::beforeWavFlush(file_);
#endif
        file_.flush();
        if (!wroteRiffSize || !wroteDataSize || !file_) {
            success = false;
        }
    }

    file_.close();
    if (file_.fail() || failed_) {
        success = false;
    }
    failed_ = !success;
    return success;
}

bool WavReader::open(const std::filesystem::path &path) {
    if (file_.is_open()) {
        file_.close();
    }
    file_.clear();
    resetMetadata();

    std::error_code fileSizeError;
    const std::uintmax_t fileSize = std::filesystem::file_size(path, fileSizeError);
    if (fileSizeError || fileSize < 12 ||
        fileSize > static_cast<std::uintmax_t>(std::numeric_limits<std::streamoff>::max())) {
        return false;
    }

    file_.open(path, std::ios::binary | std::ios::in);
    if (!file_.is_open()) {
        return false;
    }

    const auto failOpen = [this]() {
        if (file_.is_open()) {
            file_.close();
        }
        file_.clear();
        resetMetadata();
        return false;
    };

    std::array<std::uint8_t, 12> riffHeader{};
    if (!ReadExact(file_, riffHeader.data(), riffHeader.size()) ||
        !HasFourCc(riffHeader.data(), "RIFF") || !HasFourCc(riffHeader.data() + 8, "WAVE")) {
        return failOpen();
    }

    const std::uint64_t riffEnd =
        8ULL + static_cast<std::uint64_t>(ReadU32Le(riffHeader.data() + 4));
    if (riffEnd < 12 || riffEnd > fileSize) {
        return failOpen();
    }

    bool foundFormat = false;
    bool foundData = false;
    std::uint32_t parsedSampleRate = 0;
    std::uint16_t parsedChannels = 0;
    std::uint16_t parsedBitsPerSample = 0;
    std::uint16_t parsedBlockAlign = 0;
    WavFormat parsedFormat = WavFormat::Pcm24;
    std::uint64_t parsedDataOffset = 0;
    std::uint64_t parsedDataBytes = 0;
    std::uint64_t chunkPosition = 12;

    while (chunkPosition <= riffEnd && riffEnd - chunkPosition >= 8) {
        if (chunkPosition >
            static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            return failOpen();
        }
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(chunkPosition), std::ios::beg);
        std::array<std::uint8_t, 8> chunkHeader{};
        if (!file_ || !ReadExact(file_, chunkHeader.data(), chunkHeader.size())) {
            return failOpen();
        }

        const std::uint64_t chunkSize = ReadU32Le(chunkHeader.data() + 4);
        const std::uint64_t payloadOffset = chunkPosition + 8;
        const std::uint64_t paddedChunkSize = chunkSize + (chunkSize & 1U);
        if (payloadOffset > riffEnd || paddedChunkSize > riffEnd - payloadOffset) {
            return failOpen();
        }

        if (HasFourCc(chunkHeader.data(), "fmt ")) {
            if (chunkSize < 16 || payloadOffset > static_cast<std::uint64_t>(
                                                      std::numeric_limits<std::streamoff>::max())) {
                return failOpen();
            }
            file_.clear();
            file_.seekg(static_cast<std::streamoff>(payloadOffset), std::ios::beg);
            std::array<std::uint8_t, 16> formatChunk{};
            if (!file_ || !ReadExact(file_, formatChunk.data(), formatChunk.size())) {
                return failOpen();
            }

            const std::uint16_t audioFormat = ReadU16Le(formatChunk.data());
            const std::uint16_t channels = ReadU16Le(formatChunk.data() + 2);
            const std::uint32_t sampleRate = ReadU32Le(formatChunk.data() + 4);
            const std::uint32_t byteRate = ReadU32Le(formatChunk.data() + 8);
            const std::uint16_t blockAlign = ReadU16Le(formatChunk.data() + 12);
            const std::uint16_t bitsPerSample = ReadU16Le(formatChunk.data() + 14);

            WavFormat format;
            if (audioFormat == 1 && bitsPerSample == 16) {
                format = WavFormat::Pcm16;
            } else if (audioFormat == 1 && bitsPerSample == 24) {
                format = WavFormat::Pcm24;
            } else if (audioFormat == 3 && bitsPerSample == 32) {
                format = WavFormat::Float32;
            } else {
                return failOpen();
            }
            if ((channels != 1 && channels != 2) || sampleRate == 0) {
                return failOpen();
            }

            const std::uint16_t expectedBlockAlign =
                static_cast<std::uint16_t>(channels * BytesPerSample(format));
            const std::uint64_t expectedByteRate =
                static_cast<std::uint64_t>(sampleRate) * expectedBlockAlign;
            if (blockAlign != expectedBlockAlign ||
                expectedByteRate > std::numeric_limits<std::uint32_t>::max() ||
                byteRate != expectedByteRate) {
                return failOpen();
            }

            parsedSampleRate = sampleRate;
            parsedChannels = channels;
            parsedBitsPerSample = bitsPerSample;
            parsedBlockAlign = blockAlign;
            parsedFormat = format;
            foundFormat = true;
        } else if (HasFourCc(chunkHeader.data(), "data")) {
            if (!foundData) {
                parsedDataOffset = payloadOffset;
                parsedDataBytes = chunkSize;
                foundData = true;
            }
        }

        chunkPosition = payloadOffset + paddedChunkSize;
        if (foundFormat && foundData) {
            break;
        }
    }

    if (!foundFormat || !foundData || parsedBlockAlign == 0 ||
        parsedDataBytes % parsedBlockAlign != 0) {
        return failOpen();
    }

    const std::uint64_t parsedFrames = parsedDataBytes / parsedBlockAlign;
    if (parsedFrames > std::numeric_limits<std::size_t>::max() ||
        parsedDataOffset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return failOpen();
    }

    file_.clear();
    file_.seekg(static_cast<std::streamoff>(parsedDataOffset), std::ios::beg);
    if (!file_) {
        return failOpen();
    }

    sampleRate_ = parsedSampleRate;
    channels_ = parsedChannels;
    bitsPerSample_ = parsedBitsPerSample;
    blockAlign_ = parsedBlockAlign;
    format_ = parsedFormat;
    dataOffset_ = parsedDataOffset;
    dataBytes_ = parsedDataBytes;
    totalFrames_ = static_cast<std::size_t>(parsedFrames);
    currentFrame_ = 0;
    readFailed_ = false;
    return true;
}

void WavReader::close() noexcept {
    if (file_.is_open()) {
        file_.close();
    }
    file_.clear();
    resetMetadata();
}

void WavReader::resetMetadata() noexcept {
    sampleRate_ = 0;
    channels_ = 0;
    bitsPerSample_ = 0;
    blockAlign_ = 0;
    format_ = WavFormat::Pcm24;
    dataOffset_ = 0;
    dataBytes_ = 0;
    totalFrames_ = 0;
    currentFrame_ = 0;
    readFailed_ = false;
}

std::size_t WavReader::readFrames(float *interleavedDest, std::size_t maxFrames) {
    if (!file_.is_open() || readFailed_ || interleavedDest == nullptr || maxFrames == 0 ||
        currentFrame_ >= totalFrames_ || blockAlign_ == 0) {
        return 0;
    }

    const std::size_t framesToRead = std::min(maxFrames, totalFrames_ - currentFrame_);
    if (framesToRead > std::numeric_limits<std::size_t>::max() / blockAlign_) {
        return 0;
    }
    const std::size_t byteCount = framesToRead * blockAlign_;
    if (byteCount > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        return 0;
    }

    std::vector<std::uint8_t> encoded;
    try {
        encoded.resize(byteCount);
    } catch (const std::bad_alloc &) {
        return 0;
    } catch (const std::length_error &) {
        return 0;
    }

#ifdef CORE_DSP_TEST_WAV_READ_HOOK
    if (auto hook = std::exchange(test::beforeNextPcmRead, {})) {
        hook();
    }
#endif
    file_.read(reinterpret_cast<char *>(encoded.data()), static_cast<std::streamsize>(byteCount));
    const std::streamsize bytesRead = file_.gcount();
    if (bytesRead < 0) {
        readFailed_ = true;
        return 0;
    }
    const std::size_t completeFrames = static_cast<std::size_t>(bytesRead) / blockAlign_;
    if (static_cast<std::size_t>(bytesRead) != byteCount) {
        readFailed_ = true;
    }

    const std::size_t sampleCount = completeFrames * channels_;
    const std::uint8_t bytesPerSample = BytesPerSample(format_);
    for (std::size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
        const std::uint8_t *sampleBytes = encoded.data() + sampleIndex * bytesPerSample;
        float sample = 0.0F;
        if (format_ == WavFormat::Pcm16) {
            sample = DecodePcm16(sampleBytes);
        } else if (format_ == WavFormat::Pcm24) {
            sample = DecodePcm24(sampleBytes);
        } else {
            sample = std::bit_cast<float>(ReadU32Le(sampleBytes));
        }
        interleavedDest[sampleIndex] = ClampNormalizedSample(sample);
    }

    currentFrame_ += completeFrames;
    return completeFrames;
}

bool WavReader::seekFrame(std::size_t frameIndex) {
    if (!file_.is_open() || frameIndex > totalFrames_ || blockAlign_ == 0) {
        return false;
    }

    const std::uint64_t byteOffset =
        dataOffset_ + static_cast<std::uint64_t>(frameIndex) * blockAlign_;
    if (byteOffset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return false;
    }

    file_.clear();
    file_.seekg(static_cast<std::streamoff>(byteOffset), std::ios::beg);
    if (!file_) {
        readFailed_ = true;
        return false;
    }

    currentFrame_ = frameIndex;
    readFailed_ = false;
    return true;
}

} // namespace dsp
