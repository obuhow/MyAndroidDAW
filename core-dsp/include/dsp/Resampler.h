#pragma once

#include <cstdint>
#include <vector>

namespace dsp {

class Resampler {
  public:
    Resampler() = default;

    void prepare(std::uint32_t sourceRate, std::uint32_t targetRate,
                 std::uint16_t channels) noexcept;

    std::int64_t outputFramesFor(std::int64_t inFrames) const noexcept;

    std::int64_t process(const float *in, std::int64_t inFrames, float *out,
                         std::int64_t maxOutFrames) noexcept;

    std::uint32_t sourceRate() const noexcept { return sourceRate_; }
    std::uint32_t targetRate() const noexcept { return targetRate_; }
    std::uint16_t channels() const noexcept { return channels_; }

  private:
    static constexpr std::size_t kPhases = 512;
    static constexpr std::size_t kTaps = 96;
    static constexpr std::size_t kHalfWindow = 48;
    static constexpr std::size_t kPhaseStride = kTaps + 1;

    static double besselI0(double x) noexcept;
    void buildTable() noexcept;

    std::uint32_t sourceRate_ = 0;
    std::uint32_t targetRate_ = 0;
    std::uint16_t channels_ = 0;
    std::vector<float> phaseTable_; // (kPhases + 1) * kPhaseStride
};

} // namespace dsp
