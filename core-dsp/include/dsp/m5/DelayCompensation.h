#pragma once

#include "dsp/m5/M5MemoryReservation.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dsp::m5 {

// Fixed-capacity latency planner + prepared integer delay line.
class DelayCompensation {
  public:
    static constexpr std::size_t kMaxPaths = 16;
    static constexpr std::size_t kMaxCompensationSamples = 4096;

    struct Plan {
        bool ok = false;
        std::string error;
        std::size_t pathCount = 0;
        std::vector<std::int64_t> pathLatency;
        std::int64_t maxLatency = 0;
        std::vector<std::int64_t> compensation;
    };

    // serialLatencies: one bounded list per path.
    static Plan plan(const std::vector<std::vector<std::int64_t>> &serialLatencies,
                     std::size_t preparedCapacity = kMaxCompensationSamples);

    // Convenience: plan from a flat list of path totals? no.
};

// Prepared stereo integer delay line.
class DelayLine {
  public:
    DelayLine() noexcept = default;
    ~DelayLine() = default;

    DelayLine(const DelayLine &) = delete;
    DelayLine &operator=(const DelayLine &) = delete;

    bool prepare(std::int64_t delaySamples, std::int32_t maxBlockFrames = 4096,
                 M5MetadataAllocator<float> allocator = {});
    void reset() noexcept;

    // Stereo. Supports in-place (out == in) and out-of-place.
    void process(const float *inL, const float *inR, float *outL, float *outR,
                 std::int32_t frames) noexcept;

    std::int64_t delay() const noexcept { return delay_; }
    bool prepared() const noexcept { return prepared_; }

  private:
    std::int64_t delay_ = 0;
    std::size_t capacity_ = 0;
    std::vector<float, M5MetadataAllocator<float>> bufL_;
    std::vector<float, M5MetadataAllocator<float>> bufR_;
    std::size_t pos_ = 0;
    bool prepared_ = false;
};

// Aliases for compatibility.
using LatencyPlanner = DelayCompensation;
using PdcPlanner = DelayCompensation;
using PreparedDelayLine = DelayLine;
using StereoDelayLine = DelayLine;

} // namespace dsp::m5
