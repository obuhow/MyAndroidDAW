#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dsp::m5 {

// Fractional read on a caller-owned timeline. Both channels use the same coefficients.
class BandlimitedResampler {
  public:
    static constexpr int kTaps = 64;
    static constexpr int kRight = kTaps / 2;
    static constexpr int kLeft = kRight - 1;
    static constexpr int kPhaseIntervals = 1024;

    BandlimitedResampler();

    template <typename ReadSample>
    std::array<double, 2> read(double position, ReadSample sampleAt) const noexcept {
        const auto center = static_cast<std::int64_t>(std::floor(position));
        const double phase = (position - static_cast<double>(center)) * kPhaseIntervals;
        const auto row = std::min(kPhaseIntervals - 1, static_cast<int>(phase));
        const double blend = phase - row;
        std::array<double, 2> result{};
        for (int tap = 0; tap < kTaps; ++tap) {
            const double a = table_[row][tap];
            const double b = table_[row + 1][tap];
            const double coefficient = a + blend * (b - a);
            const auto sample = sampleAt(center - kLeft + tap);
            result[0] += coefficient * sample[0];
            result[1] += coefficient * sample[1];
        }
        return result;
    }

  private:
    std::vector<std::array<double, kTaps>> table_;
};

} // namespace dsp::m5
