#pragma once

#include "dsp/m5/M5Control.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <numeric>
#include <span>
#include <vector>

namespace breath_glue_ref {

constexpr double tau = 2 * std::numbers::pi;
inline double linear(double db) { return std::pow(10.0, db / 20); }
inline double db(double gain) { return 20 * std::log10(gain); }
inline double sine(double cycles) { return std::sin(tau * cycles); }

inline dsp::m5::ModulationFrame frame(float envelope = 1) {
    dsp::m5::ModulationFrame f;
    f.revision = 7;
    f.validFlags = f.ValidEnvelope | f.ValidTempo;
    f.vocalEnvelope = envelope;
    f.bpm = 120;
    return f;
}

template <class Processor>
void render(Processor &p, std::span<float> left, std::span<float> right) {
    for (std::size_t i = 0; i < left.size(); i += 4096) {
        const auto count = std::min<std::size_t>(4096, left.size() - i);
        p.process(left.data() + i, right.data() + i, left.data() + i, right.data() + i, count);
    }
}

template <class Processor> float tick(Processor &p, float x, float other = 0) {
    p.process(&x, &other, &x, &other, 1);
    return x;
}

template <class T>
std::complex<double> component(std::span<const T> samples, double cyclesPerSample) {
    std::complex<double> sum = {};
    for (std::size_t n = 0; n < samples.size(); ++n) {
        sum += static_cast<double>(samples[n]) * std::polar(1.0, -tau * cyclesPerSample * n);
    }
    return sum * (2.0 / samples.size());
}

inline double saturation(double x, double driveDb, double bias) {
    const double offset = std::tanh(bias);
    return (std::tanh(linear(driveDb) * x + bias) - offset) / (1 + offset);
}

inline double protection(double x) {
    const double u = (std::abs(x) - .90) / .09;
    return u <= 0 ? x : std::copysign(.90 + .09 * u / (1 + u), x);
}

inline std::vector<double> halfband() {
    std::vector<double> h(95);
    for (int k = -47; k <= 47; k += 2) {
        const auto window = std::cyl_bessel_i(0.0, 10.95 * std::sqrt(1 - (k / 47.0) * (k / 47.0))) /
                            std::cyl_bessel_i(0.0, 10.95);
        h[k + 47] = window * std::sin(std::numbers::pi * k / 2) / (std::numbers::pi * k);
    }
    const double sum = std::accumulate(h.begin(), h.end(), 0.0);
    for (double &x : h) {
        x /= 2 * sum;
    }
    h[47] = .5;
    return h;
}

// Direct zero-stuffed convolution, deliberately independent of polyphase/ring
// scheduling. Mixer reference uses an absolute-time ramp, not a recursive step.
struct GlueControls {
    double drive = 6, bias = .08, mix = 1, driveLinear = 0;
};

inline std::vector<double> glue(std::span<const float> input, int rate,
                                std::span<const GlueControls> controls, bool blockDc = true) {
    const auto h = halfband();
    std::vector<double> shaped(2 * input.size());
    std::vector<double> output(input.size());
    const double r = std::exp(-tau * 20 / rate);
    double last = 0, dc = 0;
    for (std::size_t i = 0; i < input.size(); ++i) {
        const auto &c = controls.size() == 1 ? controls.front() : controls[i];
        const double bias = std::tanh(c.bias);
        const double drive = c.driveLinear > 0 ? c.driveLinear : linear(c.drive);
        for (std::size_t phase = 0; phase < 2; ++phase) {
            const auto time = 2 * i + phase;
            double up = 0;
            for (std::size_t j = phase; j < h.size() && j <= time; j += 2) {
                up += 2 * h[j] * input[(time - j) / 2];
            }
            shaped[time] = (std::tanh(drive * up + c.bias) - bias) / (1 + bias);
        }
        double wet = 0;
        for (std::size_t j = 0; j < h.size() && j <= 2 * i; ++j) {
            wet += h[j] * shaped[2 * i - j];
        }
        dc = (1 + r) / 2 * (wet - last) + r * dc;
        last = wet;
        const double dry = i >= 47 ? input[i - 47] : 0;
        output[i] = (1 - c.mix) * dry + c.mix * protection(blockDc ? dc : wet);
    }
    return output;
}

struct Ramp {
    double from = 0, end = 0;
    int start = 0, duration = 1;
    double at(int n) const {
        const double f = std::clamp(static_cast<double>(n - start) / duration, 0.0, 1.0);
        return from * (1 - f) + end * f;
    }
    void set(int n, double value, int length) {
        if (end != value) {
            *this = {at(n), value, n, length};
        }
    }
};

} // namespace breath_glue_ref
