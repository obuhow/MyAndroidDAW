#pragma once

#include <array>

namespace dsp::m5 {

// One channel. Every upsample emits phases 0 and 1; every downsample consumes
// a pair and emits phase 0. Independent histories permit linear-path testing.
class PolyphaseOversampler {
  public:
    static constexpr int factor = 2;
    static constexpr int taps = 95;
    static constexpr int latencySamples() noexcept { return (taps - 1) / 2; }
    void prepare() noexcept;
    void reset() noexcept;
    std::array<double, 2> upsample(float input) noexcept;
    double downsample(const std::array<double, 2> &input) noexcept;
    std::array<unsigned, 2> positions() const noexcept { return {upPos_, downPos_}; }

  private:
    static constexpr unsigned capacity = 64;
    static constexpr unsigned pairs = (taps + 1) / 4;
    double even(const std::array<double, capacity> &history, unsigned pos) const noexcept;
    std::array<double, pairs> side_{};
    std::array<double, capacity> up_{}, downEven_{}, downOdd_{};
    unsigned upPos_ = 0, downPos_ = 0;
};

} // namespace dsp::m5
