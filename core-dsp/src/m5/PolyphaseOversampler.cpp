#include "dsp/m5/PolyphaseOversampler.h"

#include "M5BreathGlueShared.h"

namespace dsp::m5 {
namespace {
// Fixed-series I0 evaluation; 40 terms suffice for binary64 on [0, 10.95].
double bessel0(double x) noexcept {
    double sum = 1, term = 1;
    for (int k = 1; k <= 40; ++k) {
        term *= (x * x / 4) / (k * k);
        sum += term;
    }
    return sum;
}
} // namespace

void PolyphaseOversampler::prepare() noexcept {
    constexpr double beta = 10.95;
    constexpr int center = (taps - 1) / 2;
    const double denominator = bessel0(beta);
    double sum = 0;
    for (unsigned j = 0; j < pairs; ++j) {
        const int lag = 2 * static_cast<int>(j) - center;
        const double f = static_cast<double>(lag) / center;
        const double window = bessel0(beta * std::sqrt(1 - f * f)) / denominator;
        side_[j] = window * std::sin(std::numbers::pi * lag / 2) / (std::numbers::pi * lag);
        sum += side_[j];
    }
    for (auto &value : side_) {
        value *= .25 / sum;
    }
    reset();
}

void PolyphaseOversampler::reset() noexcept {
    up_ = downEven_ = downOdd_ = {};
    upPos_ = downPos_ = 0;
}

double PolyphaseOversampler::even(const std::array<double, capacity> &history,
                                  unsigned pos) const noexcept {
    double sum = 0;
    for (unsigned j = 0; j < pairs; ++j) {
        sum += side_[j] * (history[(pos - j) & (capacity - 1)] +
                           history[(pos - (2 * pairs - 1 - j)) & (capacity - 1)]);
    }
    return sum;
}

std::array<double, 2> PolyphaseOversampler::upsample(float input) noexcept {
    up_[upPos_] = breath_glue::pcm(input);
    const std::array<double, 2> value{2 * even(up_, upPos_), up_[(upPos_ - 23) & (capacity - 1)]};
    upPos_ = (upPos_ + 1) & (capacity - 1);
    return value;
}

double PolyphaseOversampler::downsample(const std::array<double, 2> &input) noexcept {
    const auto safe = [](double x) {
        constexpr double limit = 4.0 * std::numeric_limits<float>::max();
        return std::isfinite(x) ? std::clamp(x, -limit, limit) : 0;
    };
    downEven_[downPos_] = safe(input[0]);
    downOdd_[downPos_] = safe(input[1]);
    const double value =
        even(downEven_, downPos_) + .5 * downOdd_[(downPos_ - 24) & (capacity - 1)];
    downPos_ = (downPos_ + 1) & (capacity - 1);
    return value;
}
} // namespace dsp::m5
