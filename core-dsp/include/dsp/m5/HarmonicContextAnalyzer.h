#pragma once

#include "dsp/m5/HarmonicContextTimeline.h"

#include <memory>
#include <span>

namespace dsp::m5 {

class HarmonicContextAnalyzer {
  public:
    using FrameSink = bool (*)(void *, const HarmonicContextFrame &) noexcept;
    struct Config {
        std::int64_t sourceStart = 0;
        std::uint64_t revision = 0;
        std::size_t storageBudgetBytes = HarmonicContextTimeline::kStorageBudget;
        int sampleRate = HarmonicContextTimeline::kSampleRate;
        int keyRoot = 0;
        Scale scale = Scale::Unknown;
    };

    class IncrementalSession {
      public:
        explicit IncrementalSession(const Config &config);
        ~IncrementalSession();
        IncrementalSession(IncrementalSession &&) noexcept;
        IncrementalSession &operator=(IncrementalSession &&) noexcept;
        IncrementalSession(const IncrementalSession &) = delete;
        IncrementalSession &operator=(const IncrementalSession &) = delete;
        bool prepare(std::int64_t sourceLength);
        bool consume(std::int64_t absoluteStart, std::span<const float> keys,
                     std::span<const float> bass, void *context, FrameSink sink);
        bool finish(void *context, FrameSink sink);
        void reset() noexcept;

      private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    // Synchronous, non-RT. Bass is optional and, if present, aligned to Keys.
    static std::optional<HarmonicContextTimeline>
    analyze(const Config &config, std::span<const float> keys, std::span<const float> bass = {});
};

} // namespace dsp::m5
