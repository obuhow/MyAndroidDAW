#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace dsp::m5::breath_glue {

inline bool supported(int rate) noexcept { return rate == 44100 || rate == 48000; }
inline bool within(double x, double lo, double hi) noexcept { return x >= lo && x <= hi; }
inline double pcm(float x) noexcept { return std::isfinite(x) ? x : 0.0; }
inline float toPcm(double x) noexcept {
    constexpr double limit = std::numeric_limits<float>::max();
    return static_cast<float>(std::clamp(x, -limit, limit));
}
inline double quiet(double x) noexcept { return std::abs(x) < 1e-30 ? 0.0 : x; }

template <std::size_t N>
double lookup(const std::array<double, N> &table, double position) noexcept {
    if (!(position > 0)) {
        return table.front();
    }
    if (position >= N - 1) {
        return table.back();
    }
    const auto index = static_cast<std::size_t>(position);
    return table[index] + (position - index) * (table[index + 1] - table[index]);
}

template <std::size_t N> void prepareDb(std::array<double, N> &table, double span) noexcept {
    for (std::size_t i = 0; i < N; ++i) {
        table[i] = std::pow(10.0, span * i / (20 * (N - 1)));
    }
}

inline double wrap(double phase) noexcept { return phase >= 1 ? phase - 1 : phase; }

template <std::size_t N> void prepareSine(std::array<double, N> &table) noexcept {
    for (std::size_t i = 0; i < N - 1; ++i) {
        table[i] = std::sin(2 * std::numbers::pi * i / (N - 1));
    }
    table.back() = 0;
}

} // namespace dsp::m5::breath_glue
