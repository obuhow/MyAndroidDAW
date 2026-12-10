#pragma once

#include "dsp/m5/HarmonicContext.h"

#include <optional>
#include <vector>

namespace dsp::m5 {

class HarmonicContextTimeline {
  public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kWindow = 8192;
    static constexpr int kHop = 512;
    static constexpr std::size_t kStorageBudget = 64u * 1024u * 1024u;

    struct Config {
        std::int64_t sourceStart = 0;
        std::int64_t sourceLength = 0;
        std::uint64_t revision = 0;
        std::size_t storageBudgetBytes = kStorageBudget;
    };

    // Construction/ownership is non-RT. Empty optional denotes invalid input.
    static std::optional<std::size_t> frameCountFor(const Config &config) noexcept;
    static std::optional<HarmonicContextTimeline>
    create(const Config &config, std::vector<HarmonicContextFrame> &&frames);

    // The caller keeps this immutable object alive for the entire read.
    const HarmonicContextFrame &read(std::int64_t sample,
                                     std::uint64_t expectedRevision) const noexcept;
    const Config &config() const noexcept { return config_; }
    std::size_t frameCount() const noexcept { return frames_.size(); }
    std::size_t storageBytes() const noexcept {
        return frames_.capacity() * sizeof(HarmonicContextFrame);
    }

  private:
    HarmonicContextTimeline(const Config &config, std::vector<HarmonicContextFrame> frames);

    Config config_;
    std::vector<HarmonicContextFrame> frames_;
};

} // namespace dsp::m5
