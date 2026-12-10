#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace dsp::m5::detail {

inline double midiHz(double midi) noexcept { return 440.0 * std::exp2((midi - 69.0) / 12.0); }

inline double quietZero(double value) noexcept { return std::abs(value) < 1e-30 ? 0.0 : value; }

inline bool supportedRate(int rate) noexcept { return rate == 44100 || rate == 48000; }

inline double preparedWetGain(double db) noexcept {
    const double requested = std::pow(10.0, db / 20);
    const float rounded = static_cast<float>(requested);
    return rounded > requested ? std::nextafter(rounded, 0.0f) : rounded;
}

inline std::array<double, 5> butterworth(double hz, int rate, bool highpass) noexcept {
    const double w = 2 * std::numbers::pi * hz / rate;
    const double c = std::cos(w);
    const double alpha = std::sin(w) / std::numbers::sqrt2;
    const double a0 = 1 + alpha;
    const double b0 = (highpass ? 1 + c : 1 - c) / (2 * a0);
    return {b0, highpass ? -2 * b0 : 2 * b0, b0, -2 * c / a0, (1 - alpha) / a0};
}

inline double filter(double x, const std::array<double, 5> &b,
                     std::array<double, 4> &history) noexcept {
    const double y = quietZero(b[0] * x + b[1] * history[0] + b[2] * history[1] -
                               b[3] * history[2] - b[4] * history[3]);
    history = {x, history[0], y, history[2]};
    return y;
}

inline double bypassGain(bool enabled, int &phase, int duration) noexcept {
    phase = std::clamp(phase + (enabled ? 1 : -1), 0, duration);
    const double p = static_cast<double>(phase) / duration;
    return p * p * (3 - 2 * p);
}

} // namespace dsp::m5::detail
