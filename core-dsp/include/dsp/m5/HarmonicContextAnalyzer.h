#pragma once

#include "dsp/m5/HarmonicContextTimeline.h"

#include <span>

namespace dsp::m5 {

class HarmonicContextAnalyzer {
  public:
    struct Config {
        std::int64_t sourceStart = 0;
        std::uint64_t revision = 0;
        std::size_t storageBudgetBytes = HarmonicContextTimeline::kStorageBudget;
        int sampleRate = HarmonicContextTimeline::kSampleRate;
        int keyRoot = 0;
        Scale scale = Scale::Unknown;
    };

    // Synchronous, non-RT. Bass is optional and, if present, aligned to Keys.
    static std::optional<HarmonicContextTimeline>
    analyze(const Config &config, std::span<const float> keys, std::span<const float> bass = {});
};

} // namespace dsp::m5
