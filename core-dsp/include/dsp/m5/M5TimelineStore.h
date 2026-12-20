#pragma once

#include "dsp/m5/M5MemoryReservation.h"

#include "dsp/m5/HarmonicContext.h"
#include "dsp/m5/M5Control.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dsp::m5 {

enum class M5ReadStatus : std::uint8_t { Ready, Missing, Stale, Invalid, Neutral };

struct M5TimelineStoreConfig {
    std::uint64_t revision = 0;
    std::int32_t sampleRate = 48000;
    std::int32_t windowSize = 2048;
    std::int32_t hopSize = 512;
    std::int64_t sourceLength = 0;
    std::uint32_t algorithmVersion = 1;
    std::uint32_t pageFrames = 256;
};

// The file is append-only while building and immutable after finalize().  The
// implementation writes scalar fields explicitly; native struct padding is never
// part of the on-disk format.
class M5TimelineStore {
  public:
    static constexpr std::uint32_t kFormatVersion = 1;
    static constexpr std::uint32_t kPageFrames = 256;
    M5TimelineStore() = default;
    ~M5TimelineStore();
    M5TimelineStore(const M5TimelineStore &) = delete;
    M5TimelineStore &operator=(const M5TimelineStore &) = delete;
    M5TimelineStore(M5TimelineStore &&) noexcept;
    M5TimelineStore &operator=(M5TimelineStore &&) noexcept;

    static M5TimelineStore create(const std::filesystem::path &, const M5TimelineStoreConfig &,
                                  std::string *error = nullptr, M5MetadataAllocator<char> = {});
    static M5TimelineStore open(const std::filesystem::path &, std::string *error = nullptr);
    bool append(const ModulationFrame &, std::string *error = nullptr);
    bool append(const HarmonicContextFrame &, std::string *error = nullptr);
    bool append(std::span<const ModulationFrame>, std::string *error = nullptr);
    bool append(std::span<const HarmonicContextFrame>, std::string *error = nullptr);
    bool finalize(std::string *error = nullptr);
    bool valid() const noexcept { return valid_; }
    bool finalized() const noexcept { return finalized_; }
    bool isModulation() const noexcept { return modulation_; }
    std::uint64_t frameCount() const noexcept { return frameCount_; }
    std::uint64_t revision() const noexcept { return config_.revision; }
    const M5TimelineStoreConfig &config() const noexcept { return config_; }
    std::uint64_t serializedBytes() const noexcept;
    bool backingFileMatches() const;
    M5ReadStatus read(std::uint64_t index, std::uint64_t expectedRevision,
                      ModulationFrame *out) const noexcept;
    M5ReadStatus read(std::uint64_t index, std::uint64_t expectedRevision,
                      HarmonicContextFrame *out) const noexcept;

  private:
    explicit M5TimelineStore(M5CachePath path) noexcept : path_(std::move(path)) {}
    M5CachePath path_;
    M5TimelineStoreConfig config_{};
    std::uint64_t frameCount_ = 0;
    bool modulation_ = false;
    bool valid_ = false;
    bool finalized_ = false;
};

} // namespace dsp::m5
