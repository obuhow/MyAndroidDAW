#include "dsp/m5/BandlimitedResampler.h"

#include <numbers>

namespace dsp::m5 {

BandlimitedResampler::BandlimitedResampler() : table_(kPhaseIntervals + 1) {
    constexpr double pi = std::numbers::pi;
    // 21 kHz at 48 kHz leaves a transition band before the 23.317 kHz
    // folding edge at the maximum read ratio.
    constexpr double cutoff = 0.875;
    for (int row = 0; row <= kPhaseIntervals; ++row) {
        const double fraction = static_cast<double>(row) / kPhaseIntervals;
        double sum = 0.0;
        for (int tap = 0; tap < kTaps; ++tap) {
            const double x = pi * cutoff * (tap - kLeft - fraction);
            const double sinc = x == 0.0 ? 1.0 : std::sin(x) / x;
            const double angle = 2.0 * pi * tap / (kTaps - 1);
            const double blackman = 0.42 - 0.5 * std::cos(angle) + 0.08 * std::cos(2.0 * angle);
            table_[row][tap] = cutoff * sinc * blackman;
            sum += table_[row][tap];
        }
        for (double &coefficient : table_[row])
            coefficient /= sum;
    }
}

} // namespace dsp::m5
