#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace dsp {

enum class WavImportError : std::int32_t {
    Ok = 0,
    FileNotFound = 1,
    BadHeader = 2,
    NoFrames = 3,
    TooManyChannels = 4,
    UnsupportedFormat = 5,
    WriteError = 6,
    NotEnoughSpace = 7,
    TooLong = 8,
};

struct WavImportResult {
    bool ok = false;
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    std::int64_t frames = 0;
    std::string error;
    WavImportError errorCode = WavImportError::Ok;
};

// Лимиты импорта (для тестов/проверок).
inline constexpr std::int64_t kWavImportMaxDurationSeconds = 3600;
inline constexpr std::size_t kWavImportMaxRamBytes = 512ULL * 1024ULL * 1024ULL;

WavImportResult importAndNormalize(const std::filesystem::path &srcPath,
                                   const std::filesystem::path &dstPath,
                                   std::uint32_t targetSampleRate);

} // namespace dsp