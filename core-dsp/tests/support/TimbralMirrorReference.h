#pragma once

#include "dsp/m5/TimbralMirror.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>

// Non-RT oracle: exact cookbook design, ordinary DF-I, and analytical z response.
namespace timbral_reference {
inline constexpr double kRate = 48000.0;
inline constexpr double kTau = 2.0 * std::numbers::pi;
using dsp::m5::BandGains;
using dsp::m5::BandId;

struct Biquad {
    double b0, b1, b2, a1, a2;
    std::complex<double> at(double hz, double rate = kRate) const {
        const auto z = std::polar(1.0, -kTau * hz / rate);
        return (b0 + z * (b1 + z * b2)) / (1.0 + z * (a1 + z * a2));
    }
};

inline Biquad normalize(std::array<double, 3> b, std::array<double, 3> a) {
    return {b[0] / a[0], b[1] / a[0], b[2] / a[0], a[1] / a[0], a[2] / a[0]};
}

struct Design {
    BandId band;
    double hz, q;
    double cosine, sine;

    Design(BandId id, double frequency, double quality = 0.9, double rate = kRate)
        : band(id), hz(frequency), q(quality), cosine(std::cos(kTau * frequency / rate)),
          sine(std::sin(kTau * frequency / rate)) {}

    Biquad atGain(double db) const {
        const double amplitude = std::pow(10.0, db / 40.0);
        if (band == BandId::LowerMid || band == BandId::Articulation) {
            const double alpha = sine / (2.0 * q);
            return normalize({1 + alpha * amplitude, -2 * cosine, 1 - alpha * amplitude},
                             {1 + alpha / amplitude, -2 * cosine, 1 - alpha / amplitude});
        }
        // Reflect the shelf around Fs/4 for the high shelf (z -> -z).
        const bool high = band == BandId::Air;
        const double c = high ? -cosine : cosine;
        const double sign = high ? -1.0 : 1.0;
        const double p = amplitude + 1, m = amplitude - 1;
        const double width = std::sqrt(2.0 * amplitude) * sine;
        return normalize({amplitude * (p - m * c + width), sign * 2 * amplitude * (m - p * c),
                          amplitude * (p - m * c - width)},
                         {p + m * c + width, sign * -2 * (m + p * c), p + m * c - width});
    }
};

inline const std::array kDesigns{Design(BandId::LowShelf, 100), Design(BandId::LowerMid, 320),
                                 Design(BandId::Articulation, 2200), Design(BandId::Air, 7500)};

inline std::complex<double> response(BandGains gains, double hz) {
    std::complex<double> result = 1;
    for (const auto &band : kDesigns)
        result *= band.atGain(gains[band.band]).at(hz);
    return result;
}

inline double db(double amplitude) { return 20 * std::log10(amplitude); }

struct History {
    double x1{}, x2{}, y1{}, y2{};

    double tick(double x, Biquad c) {
        const double y = c.b0 * x + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

inline Biquad highPass2k() {
    const double w = kTau * 2000 / kRate;
    const double c = std::cos(w);
    const double alpha = std::sin(w) / (2 * 0.7071067811865476);
    const double b = 0.5 * (1 + c);
    return normalize({b, -2 * b, b}, {1 + alpha, -2 * c, 1 - alpha});
}

struct AuditDetector {
    Biquad highPass = highPass2k();
    History first, second;
    double peak = 0.0;

    void push(float sample, std::size_t index) {
        const double result = second.tick(first.tick(sample, highPass), highPass);
        // The audit resets the detector peak (not history) at the first block
        // boundary at or after one second: 94 * 512 = 48128.
        if (index >= 48128)
            peak = std::max(peak, std::abs(result));
    }
};

struct AuditSchedule {
    std::uint32_t seed = 0xC0FFEE;
    BandGains gains;
    double balance = 0.5;

    void update() {
        const auto toGain = [this]() {
            seed = seed * 1664525u + 1013904223u;
            return -4.0 + 8.0 * (static_cast<float>(seed) / 4294967295.0);
        };
        const double lo = toGain();
        const double hi = toGain();
        gains = {.lowShelfDb = lo, .lowerMidDb = -lo, .articulationDb = -hi, .airDb = hi};
        balance = 0.5 + 0.5 * (hi / 4.0);
    }
};
} // namespace timbral_reference
