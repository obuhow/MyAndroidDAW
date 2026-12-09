#include "dsp/WavImporter.h"

#include "dsp/Resampler.h"
#include "dsp/WavFile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

namespace dsp {

namespace {

constexpr std::size_t kReadChunkFrames = 65536;

std::uint16_t ReadU16Le(const std::uint8_t *b) noexcept {
    return static_cast<std::uint16_t>(b[0]) | static_cast<std::uint16_t>(b[1] << 8);
}

std::uint32_t ReadU32Le(const std::uint8_t *b) noexcept {
    return static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) |
           (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
}

bool HasFourCc(const std::uint8_t *b, const char (&id)[5]) noexcept {
    return std::memcmp(b, id, 4) == 0;
}

WavImportError classifyHeader(const std::filesystem::path &srcPath) {
    std::ifstream file(srcPath, std::ios::binary);
    if (!file) {
        return WavImportError::FileNotFound;
    }
    file.seekg(0, std::ios::end);
    const std::streamoff fileSize = file.tellg();
    if (fileSize < 12) {
        return WavImportError::BadHeader;
    }
    file.seekg(0, std::ios::beg);

    std::vector<std::uint8_t> head(12);
    file.read(reinterpret_cast<char *>(head.data()), 12);
    if (!file || !HasFourCc(head.data(), "RIFF") || !HasFourCc(head.data() + 8, "WAVE")) {
        return WavImportError::BadHeader;
    }

    const std::uint32_t riffSize = ReadU32Le(head.data() + 4);
    const std::uint64_t riffEnd = 8ULL + riffSize;
    if (riffEnd < 12 || riffEnd > static_cast<std::uint64_t>(fileSize)) {
        return WavImportError::BadHeader;
    }

    bool foundFmt = false;
    bool foundData = false;
    std::uint16_t channels = 0;
    std::uint16_t audioFormat = 0;
    std::uint16_t bitsPerSample = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t blockAlign = 0;
    std::uint64_t dataBytes = 0;

    std::uint64_t pos = 12;
    while (pos + 8 <= riffEnd) {
        file.seekg(static_cast<std::streamoff>(pos), std::ios::beg);
        std::array<std::uint8_t, 8> chunkHeader{};
        file.read(reinterpret_cast<char *>(chunkHeader.data()), 8);
        if (!file) {
            return WavImportError::BadHeader;
        }
        const std::uint64_t chunkSize = ReadU32Le(chunkHeader.data() + 4);
        const std::uint64_t payload = pos + 8;
        const std::uint64_t padded = chunkSize + (chunkSize & 1ULL);
        if (payload + chunkSize > riffEnd) {
            return WavImportError::BadHeader;
        }

        if (HasFourCc(chunkHeader.data(), "fmt ")) {
            if (chunkSize < 16) {
                return WavImportError::BadHeader;
            }
            file.seekg(static_cast<std::streamoff>(payload), std::ios::beg);
            std::array<std::uint8_t, 16> fmt{};
            file.read(reinterpret_cast<char *>(fmt.data()), 16);
            if (!file) {
                return WavImportError::BadHeader;
            }
            audioFormat = ReadU16Le(fmt.data());
            channels = ReadU16Le(fmt.data() + 2);
            sampleRate = ReadU32Le(fmt.data() + 4);
            const std::uint32_t byteRate = ReadU32Le(fmt.data() + 8);
            blockAlign = ReadU16Le(fmt.data() + 12);
            bitsPerSample = ReadU16Le(fmt.data() + 14);

            if (channels == 0 || sampleRate == 0) {
                return WavImportError::BadHeader;
            }
            foundFmt = true;
            (void)byteRate;
        } else if (HasFourCc(chunkHeader.data(), "data")) {
            if (!foundData) {
                dataBytes = chunkSize;
                foundData = true;
            }
        }

        pos = payload + padded;
        if (foundFmt && foundData) {
            break;
        }
    }

    if (!foundFmt || !foundData) {
        return WavImportError::BadHeader;
    }

    if (channels > 2) {
        return WavImportError::TooManyChannels;
    }

    const bool supportedFormat =
        (audioFormat == 1 && (bitsPerSample == 16 || bitsPerSample == 24)) ||
        (audioFormat == 3 && bitsPerSample == 32);
    if (!supportedFormat) {
        return WavImportError::UnsupportedFormat;
    }

    // blockAlign check
    std::uint8_t bytesPerSample = 0;
    if (bitsPerSample == 16) {
        bytesPerSample = 2;
    } else if (bitsPerSample == 24) {
        bytesPerSample = 3;
    } else {
        bytesPerSample = 4;
    }
    if (blockAlign != static_cast<std::uint16_t>(channels * bytesPerSample)) {
        return WavImportError::BadHeader;
    }

    const std::uint64_t blockAlign64 = blockAlign;
    if (blockAlign64 == 0 || dataBytes % blockAlign64 != 0) {
        return WavImportError::BadHeader;
    }
    if (dataBytes / blockAlign64 == 0) {
        return WavImportError::NoFrames;
    }

    return WavImportError::Ok;
}

} // namespace

WavImportResult importAndNormalize(const std::filesystem::path &srcPath,
                                   const std::filesystem::path &dstPath,
                                   std::uint32_t targetSampleRate) {
    WavImportResult result;

    std::error_code ec;
    if (!std::filesystem::exists(srcPath, ec) || ec) {
        result.errorCode = WavImportError::FileNotFound;
        return result;
    }

    // Предварительная классификация заголовка, чтобы отличать
    // TooManyChannels / UnsupportedFormat / NoFrames / BadHeader.
    const WavImportError preliminary = classifyHeader(srcPath);
    if (preliminary != WavImportError::Ok) {
        result.errorCode = preliminary;
        return result;
    }

    dsp::WavReader reader;
    if (!reader.open(srcPath)) {
        result.errorCode = WavImportError::BadHeader;
        return result;
    }

    const std::uint16_t channels = reader.channels();
    if (channels != 1 && channels != 2) {
        reader.close();
        result.errorCode = WavImportError::TooManyChannels;
        return result;
    }

    const WavFormat format = reader.format();
    if (format != WavFormat::Pcm16 && format != WavFormat::Pcm24 && format != WavFormat::Float32) {
        reader.close();
        result.errorCode = WavImportError::UnsupportedFormat;
        return result;
    }

    const std::size_t totalFrames = reader.totalFrames();
    if (totalFrames == 0) {
        reader.close();
        result.errorCode = WavImportError::NoFrames;
        return result;
    }

    const std::uint32_t srcRate = reader.sampleRate();
    if (targetSampleRate == 0 ||
        targetSampleRate > std::numeric_limits<std::uint32_t>::max() / (3U * channels)) {
        result.errorCode = WavImportError::UnsupportedFormat;
        return result;
    }

    // Read all input frames.
    std::vector<float> input;
    input.reserve(totalFrames * channels);
    std::vector<float> chunk(kReadChunkFrames * channels);
    std::size_t readTotal = 0;
    bool readOk = true;
    while (readTotal < totalFrames) {
        const std::size_t toRead = std::min(kReadChunkFrames, totalFrames - readTotal);
        const std::size_t got = reader.readFrames(chunk.data(), toRead);
        if (got == 0) {
            readOk = false;
            break;
        }
        input.insert(input.end(), chunk.begin(), chunk.begin() + got * channels);
        readTotal += got;
        if (got < toRead) {
            readOk = false;
            break;
        }
    }
    reader.close();

    if (!readOk || input.size() != totalFrames * channels) {
        result.errorCode = WavImportError::BadHeader;
        return result;
    }

    // Output frame count.
    dsp::Resampler resampler;
    std::int64_t outFrames = 0;
    if (srcRate == targetSampleRate) {
        outFrames = static_cast<std::int64_t>(totalFrames);
    } else {
        resampler.prepare(srcRate, targetSampleRate, channels);
        outFrames = resampler.outputFramesFor(static_cast<std::int64_t>(totalFrames));
    }

    if (outFrames <= 0) {
        result.errorCode = WavImportError::NoFrames;
        return result;
    }

    // Limits.
    const std::int64_t durationFramesThreshold =
        static_cast<std::int64_t>(kWavImportMaxDurationSeconds) *
        static_cast<std::int64_t>(targetSampleRate);
    const std::size_t ramBytes = static_cast<std::size_t>(outFrames) * channels * sizeof(float);
    const bool durationOk = (outFrames <= durationFramesThreshold);
    const bool ramOk = (ramBytes <= kWavImportMaxRamBytes);
    if (!(durationOk || ramOk)) {
        result.errorCode = WavImportError::TooLong;
        return result;
    }

    // Best-effort free space check.
    std::error_code spaceEc;
    const std::filesystem::path checkPath =
        dstPath.has_parent_path() ? dstPath.parent_path() : std::filesystem::current_path();
    const auto spaceInfo = std::filesystem::space(checkPath, spaceEc);
    if (!spaceEc) {
        const std::uint64_t expectedBytes =
            44ULL + static_cast<std::uint64_t>(outFrames) * channels * 3ULL;
        if (spaceInfo.available < static_cast<std::uintmax_t>(expectedBytes * 12ULL / 10ULL)) {
            result.errorCode = WavImportError::NotEnoughSpace;
            return result;
        }
    }
    // best-effort, юнит-тестом не покрывается

    // Resample if needed.
    std::vector<float> output;
    if (srcRate == targetSampleRate) {
        output = std::move(input);
    } else {
        output.assign(static_cast<std::size_t>(outFrames) * channels, 0.0F);
        const std::int64_t written = resampler.process(
            input.data(), static_cast<std::int64_t>(totalFrames), output.data(), outFrames);
        if (written != outFrames) {
            result.errorCode = WavImportError::WriteError;
            return result;
        }
    }

    // Atomic write.
    const std::filesystem::path tmpPath = dstPath.string() + ".tmp";
    std::error_code removeEc;
    std::filesystem::remove(tmpPath, removeEc);

    bool writeOk = true;
    {
        dsp::WavWriter writer;
        if (!writer.open(tmpPath, targetSampleRate, channels, WavFormat::Pcm24)) {
            writeOk = false;
        } else {
            if (!writer.writeFrames(output.data(), static_cast<std::size_t>(outFrames))) {
                writeOk = false;
            }
            if (!writer.close()) {
                writeOk = false;
            }
        }
    }

    if (!writeOk) {
        std::filesystem::remove(tmpPath, removeEc);
        result.errorCode = WavImportError::WriteError;
        return result;
    }

    std::error_code renameEc;
    std::filesystem::rename(tmpPath, dstPath, renameEc);
    if (renameEc) {
        std::filesystem::remove(tmpPath, removeEc);
        result.errorCode = WavImportError::WriteError;
        return result;
    }

    result.ok = true;
    result.sampleRate = targetSampleRate;
    result.channels = channels;
    result.frames = outFrames;
    result.errorCode = WavImportError::Ok;
    return result;
}

} // namespace dsp
