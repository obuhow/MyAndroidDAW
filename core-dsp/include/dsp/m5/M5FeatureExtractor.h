#pragma once

#include "dsp/m5/ModulationTimeline.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dsp::m5 {

struct AnalysisResult {
    bool ok = false;
    std::string error;
    ModulationTimeline timeline;
};

class M5FeatureExtractor {
  public:
    struct Config {
        std::int32_t sampleRate = 48000;
        std::int32_t windowSize = 2048;
        std::int32_t hopSize = 512;
        float minFreqHz = 55.0f;
        float maxFreqHz = 1760.0f;
        float pitchConfidenceThreshold = 0.7f;
        float silenceRmsThreshold = 0.001f;
    };

    M5FeatureExtractor();
    explicit M5FeatureExtractor(const Config &cfg);

    bool valid() const noexcept { return valid_; }
    const std::string &error() const noexcept { return error_; }
    const Config &config() const noexcept { return cfg_; }

    ModulationTimeline
    extract(std::uint64_t revision, const float *leadPcm, std::size_t leadCount,
            const float *aggregatePcm, std::size_t aggregateCount,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    ModulationTimeline
    extract(std::uint64_t revision, const float *pcm, std::size_t count,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    ModulationTimeline
    extract(std::uint64_t revision, const std::vector<float> &lead,
            const std::vector<float> &aggregate,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    ModulationTimeline
    extract(std::uint64_t revision, const std::vector<float> &pcm,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    AnalysisResult tryExtract(
        std::uint64_t revision, const float *leadPcm, std::size_t leadCount,
        const float *aggregatePcm, std::size_t aggregateCount,
        std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    AnalysisResult tryExtract(
        std::uint64_t revision, const float *pcm, std::size_t count,
        std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    AnalysisResult tryExtract(
        std::uint64_t revision, const std::vector<float> &lead, const std::vector<float> &aggregate,
        std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    AnalysisResult tryExtract(
        std::uint64_t revision, const std::vector<float> &pcm,
        std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const;

    // Aliases.
    ModulationTimeline
    analyze(std::uint64_t revision, const float *leadPcm, std::size_t leadCount,
            const float *aggregatePcm, std::size_t aggregateCount,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const {
        return extract(revision, leadPcm, leadCount, aggregatePcm, aggregateCount,
                       storageBudgetBytes);
    }
    ModulationTimeline
    analyze(std::uint64_t revision, const float *pcm, std::size_t count,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const {
        return extract(revision, pcm, count, storageBudgetBytes);
    }
    ModulationTimeline
    analyze(std::uint64_t revision, const std::vector<float> &lead,
            const std::vector<float> &aggregate,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const {
        return extract(revision, lead, aggregate, storageBudgetBytes);
    }
    ModulationTimeline
    analyze(std::uint64_t revision, const std::vector<float> &pcm,
            std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const {
        return extract(revision, pcm, storageBudgetBytes);
    }

    ModulationTimeline
    build(std::uint64_t revision, const float *leadPcm, std::size_t leadCount,
          const float *aggregatePcm, std::size_t aggregateCount,
          std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const {
        return extract(revision, leadPcm, leadCount, aggregatePcm, aggregateCount,
                       storageBudgetBytes);
    }
    ModulationTimeline buildTimeline(
        std::uint64_t revision, const float *leadPcm, std::size_t leadCount,
        const float *aggregatePcm, std::size_t aggregateCount,
        std::size_t storageBudgetBytes = ModulationTimeline::kDefaultStorageBudgetBytes) const {
        return extract(revision, leadPcm, leadCount, aggregatePcm, aggregateCount,
                       storageBudgetBytes);
    }

  private:
    Config cfg_{};
    bool valid_ = false;
    std::string error_;
};

} // namespace dsp::m5