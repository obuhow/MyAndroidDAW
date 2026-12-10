#pragma once

#include <array>
#include <cmath>
#include <complex>
#include <iomanip>
#include <numbers>
#include <span>
#include <sstream>
#include <string>

namespace harmonic_reference {

inline constexpr double pi = std::numbers::pi_v<double>;

inline double midi(double pitch) { return 440.0 * std::pow(2.0, (pitch - 69.0) / 12.0); }
inline double db(double amplitude) { return 20.0 * std::log10(amplitude); }

inline std::string metric(double value) {
    std::ostringstream out;
    out << std::scientific << std::setprecision(12) << value;
    return out.str();
}

struct Mode {
    double frequency;
    double q;
    double fs;

    double theta() const { return 2.0 * pi * frequency / fs; }
    double radius() const { return std::exp(-theta() / (2.0 * q)); }
    double peak() const {
        return fs / (2.0 * pi) * std::acos(std::cos(theta()) / std::cosh(theta() / (2.0 * q)));
    }
    double unscaled(double hz) const {
        const auto pole = std::polar(radius(), theta());
        const auto z = std::polar(1.0, hz * 2.0 * pi / fs);
        return std::abs((z * z - 1.0) / ((z - pole) * (z - std::conj(pole))));
    }
    double amplitude(double hz) const { return unscaled(hz) / unscaled(frequency); }
    std::complex<double> response(double hz) const {
        const auto p = std::polar(radius(), theta());
        const auto z = std::polar(1.0, hz * 2.0 * pi / fs);
        return (z * z - 1.0) / ((z - p) * (z - std::conj(p))) / unscaled(frequency);
    }
};

inline std::complex<double> project(std::span<const double> pcm, double hz, double fs) {
    const auto step = std::polar(1.0, -2.0 * pi * hz / fs);
    std::complex<double> phase{1, 0};
    std::complex<double> value{};
    for (double y : pcm) {
        value += y * phase;
        phase *= step;
    }
    return value;
}

// Independent transposed realization with bilinear prewarping.
class Butterworth {
  public:
    Butterworth(double hz, double fs, bool highpass) {
        const double t = std::tan(pi * hz / fs);
        const double t2 = t * t;
        const double alpha = std::numbers::sqrt2 * t;
        const double d = 1.0 + alpha + t2;
        const double b = (highpass ? 1.0 : t2) / d;
        numerator_ = {b, (highpass ? -2 : 2) * b, b};
        denominator_ = {2 * (t2 - 1) / d, (1 - alpha + t2) / d};
    }

    double tick(double x) {
        const double y = numerator_[0] * x + first_;
        first_ = numerator_[1] * x - denominator_[0] * y + second_;
        second_ = numerator_[2] * x - denominator_[1] * y;
        return y;
    }

    std::complex<double> response(double f, double fs) const {
        const auto z = std::polar(1.0, -2 * pi * f / fs);
        return (numerator_[0] + z * numerator_[1] + z * z * numerator_[2]) /
               (1.0 + z * denominator_[0] + z * z * denominator_[1]);
    }

  private:
    std::array<double, 3> numerator_{};
    std::array<double, 2> denominator_{};
    double first_ = 0;
    double second_ = 0;
};

template <typename Gain> double halfPower(Gain gain, double peakHz, double exteriorHz) {
    const double level = gain(peakHz) / std::numbers::sqrt2;
    double inside = peakHz;
    double outside = exteriorHz;
    for (int i = 0; i < 16; ++i) {
        const double middle = (inside + outside) / 2;
        if (gain(middle) > level) {
            inside = middle;
        } else {
            outside = middle;
        }
    }
    return (inside + outside) / 2;
}

} // namespace harmonic_reference
