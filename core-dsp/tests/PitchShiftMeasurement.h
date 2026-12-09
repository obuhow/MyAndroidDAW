#pragma once

// Independent host measurements. No DSP-kernel FFT or phase state is used here.
#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <span>
#include <vector>

namespace pitch_measurement {
inline constexpr double kRate = 48000.0;
inline constexpr double kTurn = 2.0 * std::numbers::pi;
using Complex = std::complex<double>;

inline void fft(std::vector<Complex> &data) {
    for (std::size_t i = 1, j = 0; i < data.size(); ++i) {
        std::size_t bit = data.size() >> 1;
        for (; (j & bit) != 0; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(data[i], data[j]);
    }
    for (std::size_t length = 2; length <= data.size(); length <<= 1) {
        const auto step = std::polar(1.0, -kTurn / length);
        for (std::size_t start = 0; start < data.size(); start += length) {
            Complex phase{1., 0.};
            for (std::size_t j = 0; j < length / 2; ++j) {
                const auto a = data[start + j];
                const auto b = data[start + j + length / 2] * phase;
                data[start + j] = a + b;
                data[start + j + length / 2] = a - b;
                phase *= step;
            }
        }
    }
}

struct Peak {
    double hz;
    double amplitude;
};

class Spectrum {
  public:
    explicit Spectrum(std::span<const float> signal) {
        std::size_t size = 1;
        while (size < signal.size() * 4)
            size *= 2;
        bins_.resize(size);
        for (std::size_t i = 0; i < signal.size(); ++i) {
            const double w = 0.5 - 0.5 * std::cos(kTurn * i / (signal.size() - 1));
            bins_[i] = signal[i] * w;
            weight_ += w;
        }
        fft(bins_);
    }

    Peak dominant(double low = 0, double high = kRate / 2) const {
        const double binHz = kRate / bins_.size();
        auto best = static_cast<std::size_t>(std::ceil(low / binHz));
        const auto limit = static_cast<std::size_t>(high / binHz);
        for (auto k = best + 1; k <= limit; ++k)
            if (std::norm(bins_[k]) > std::norm(bins_[best]))
                best = k;
        double fraction = 0.0;
        if (best > 0 && best < bins_.size() / 2) {
            const auto power = [&](std::size_t k) {
                return std::log(std::max(1e-300, std::norm(bins_[k])));
            };
            const auto a = power(best - 1), b = power(best), c = power(best + 1);
            if (a - 2 * b + c < 0)
                fraction = std::clamp(0.5 * (a - c) / (a - 2 * b + c), -0.5, 0.5);
        }
        return {(best + fraction) * binHz, 2 * std::abs(bins_[best]) / weight_};
    }

  private:
    std::vector<Complex> bins_;
    double weight_ = 0;
};

struct Tone {
    double hz, cosine, sine;
    double amplitude() const { return std::hypot(cosine, sine); }
};

inline double fittedPower(std::span<const float> signal, double hz, Tone *tone = nullptr) {
    const Complex step = std::polar(1.0, kTurn * hz / kRate);
    Complex phase{1., 0.};
    double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0;
    for (const double sample : signal) {
        const double c = phase.real(), s = phase.imag();
        cc += c * c;
        ss += s * s;
        cs += c * s;
        xc += sample * c;
        xs += sample * s;
        phase *= step;
    }
    const double determinant = cc * ss - cs * cs;
    const double c = (ss * xc - cs * xs) / determinant;
    const double s = (cc * xs - cs * xc) / determinant;
    if (tone)
        *tone = {hz, c, s};
    return c * xc + s * xs;
}

inline Tone refine(std::span<const float> signal, double coarseHz) {
    // Constrain LS to the main lobe found by the FFT. A much wider golden
    // search can converge on sidelobes (observed with the R2 search).
    const double half = 0.45 * kRate / signal.size();
    double lo = coarseHz - half, hi = coarseHz + half;
    constexpr double golden = 0.6180339887498948482;
    double c = hi - golden * (hi - lo), d = lo + golden * (hi - lo);
    double pc = fittedPower(signal, c), pd = fittedPower(signal, d);
    for (int i = 0; i < 36; ++i) {
        if (pc > pd) {
            hi = d;
            d = c;
            pd = pc;
            c = hi - golden * (hi - lo);
            pc = fittedPower(signal, c);
        } else {
            lo = c;
            c = d;
            pc = pd;
            d = lo + golden * (hi - lo);
            pd = fittedPower(signal, d);
        }
    }
    Tone fit{};
    fittedPower(signal, 0.5 * (lo + hi), &fit);
    return fit;
}

inline Complex harmonicSum(double frequency, std::size_t count) {
    if (std::abs(frequency) < 1e-12)
        return {static_cast<double>(count), 0};
    const auto halfAngle = 0.5 * kTurn * frequency / kRate;
    const auto rotation = std::polar(1.0, (count - 1) * halfAngle);
    return rotation * (std::sin(count * halfAngle) / std::sin(halfAngle));
}

inline std::vector<Tone> fitComponents(std::span<const float> signal,
                                       std::span<const double> frequencies) {
    const auto columns = 2 * frequencies.size();
    std::vector<std::vector<double>> equations(columns, std::vector<double>(columns + 1));
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        const double f = frequencies[i];
        const auto step = std::polar(1.0, kTurn * f / kRate);
        Complex sum{}, phase{1.0, 0.0};
        for (const double sample : signal) {
            sum += sample * phase;
            phase *= step;
        }
        equations[2 * i].back() = sum.real();
        equations[2 * i + 1].back() = sum.imag();
        for (std::size_t j = 0; j < frequencies.size(); ++j) {
            const auto plus = harmonicSum(f + frequencies[j], signal.size());
            const auto minus = harmonicSum(f - frequencies[j], signal.size());
            equations[2 * i][2 * j] = 0.5 * (plus.real() + minus.real());
            equations[2 * i][2 * j + 1] = 0.5 * (plus.imag() - minus.imag());
            equations[2 * i + 1][2 * j] = 0.5 * (plus.imag() + minus.imag());
            equations[2 * i + 1][2 * j + 1] = 0.5 * (minus.real() - plus.real());
        }
    }
    for (std::size_t i = 0; i < columns; ++i) {
        auto pivot = i;
        for (auto j = i + 1; j < columns; ++j)
            if (std::abs(equations[j][i]) > std::abs(equations[pivot][i]))
                pivot = j;
        std::swap(equations[i], equations[pivot]);
        const auto diagonal = equations[i][i];
        for (auto j = i; j <= columns; ++j)
            equations[i][j] /= diagonal;
        for (std::size_t row = 0; row < columns; ++row) {
            if (row == i)
                continue;
            const auto scale = equations[row][i];
            for (auto j = i; j <= columns; ++j)
                equations[row][j] -= scale * equations[i][j];
        }
    }
    std::vector<Tone> result;
    for (std::size_t i = 0; i < frequencies.size(); ++i)
        result.push_back({frequencies[i], equations[2 * i].back(), equations[2 * i + 1].back()});
    return result;
}

inline std::vector<float> residual(std::span<const float> signal, std::span<const Tone> fit) {
    std::vector<double> error(signal.begin(), signal.end());
    for (const auto &tone : fit) {
        const auto step = std::polar(1.0, kTurn * tone.hz / kRate);
        Complex phase{1.0, 0.0};
        for (double &sample : error) {
            sample -= phase.real() * tone.cosine + phase.imag() * tone.sine;
            phase *= step;
        }
    }
    return std::vector<float>(error.begin(), error.end());
}

inline double rms(std::span<const float> signal) {
    double sum = 0;
    for (const double value : signal)
        sum += value * value;
    return std::sqrt(sum / signal.size());
}

inline double db(double ratio) { return 20 * std::log10(std::max(1e-150, ratio)); }
inline double cents(double actual, double target) { return 1200 * std::log2(actual / target); }
} // namespace pitch_measurement
