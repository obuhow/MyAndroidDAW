#include "dsp/FftAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp {

namespace {
constexpr double kPi = 3.14159265358979323846264338327950288;
constexpr float kFloorDb = -120.0f;
} // namespace

FftAnalyzer::FftAnalyzer() noexcept {
    cfg_.fftSize = 4096;
    cfg_.hopSize = 1024;
    cfg_.window = WindowType::Hann;
    cfg_.sampleRate = 48000;
    prepareWindow();
}

FftAnalyzer::FftAnalyzer(const Config &cfg) noexcept { configure(cfg); }

FftAnalyzer::FftAnalyzer(std::int32_t fftSize, std::int32_t sampleRate, WindowType window,
                         std::int32_t hopSize) noexcept {
    Config cfg;
    cfg.fftSize = fftSize;
    cfg.sampleRate = sampleRate;
    cfg.window = window;
    cfg.hopSize = hopSize;
    configure(cfg);
}

void FftAnalyzer::configure(const Config &cfg) noexcept {
    cfg_ = cfg;
    if (cfg_.fftSize <= 0 || (cfg_.fftSize & (cfg_.fftSize - 1)) != 0) {
        cfg_.fftSize = 4096;
    }
    if (cfg_.fftSize < 2) {
        cfg_.fftSize = 2;
    }
    if (cfg_.sampleRate <= 0) {
        cfg_.sampleRate = 48000;
    }
    if (cfg_.hopSize <= 0) {
        cfg_.hopSize = cfg_.fftSize / 4;
        if (cfg_.hopSize <= 0) {
            cfg_.hopSize = 1;
        }
    }
    if (cfg_.hopSize > cfg_.fftSize) {
        cfg_.hopSize = cfg_.fftSize;
    }
    prepareWindow();
    spectrogram_.clear();
}

void FftAnalyzer::prepareWindow() noexcept {
    const std::size_t n = static_cast<std::size_t>(cfg_.fftSize);
    window_.assign(n, 0.0f);
    if (n == 0) {
        return;
    }
    double coherentGain = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        double w = 0.0;
        switch (cfg_.window) {
        case WindowType::BlackmanHarris: {
            const double a0 = 0.35875;
            const double a1 = 0.48829;
            const double a2 = 0.14128;
            const double a3 = 0.01168;
            const double phase = 2.0 * kPi * static_cast<double>(i) / static_cast<double>(n - 1);
            w = a0 - a1 * std::cos(phase) + a2 * std::cos(2.0 * phase) - a3 * std::cos(3.0 * phase);
            break;
        }
        case WindowType::Hann:
        default: {
            if (n == 1) {
                w = 1.0;
            } else {
                w = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) /
                                          static_cast<double>(n - 1)));
            }
            break;
        }
        }
        window_[i] = static_cast<float>(w);
        coherentGain += w;
    }
    if (coherentGain <= 0.0) {
        coherentGain = static_cast<double>(n);
    }
    // Store coherent gain implicitly by normalizing window? We keep raw and
    // normalize in computeLtas. To avoid extra state, scale window_ by 1/CG.
    const double scale = static_cast<double>(n) / coherentGain;
    for (std::size_t i = 0; i < n; ++i) {
        window_[i] = static_cast<float>(static_cast<double>(window_[i]) * scale);
    }
}

void FftAnalyzer::radix2Fft(std::vector<std::complex<double>> &data) const noexcept {
    const std::size_t n = data.size();
    if (n <= 1) {
        return;
    }

    // Bit-reversal reorder.
    std::size_t j = 0;
    for (std::size_t i = 1; i < n; ++i) {
        std::size_t bit = n >> 1;
        while ((j & bit) != 0) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            std::swap(data[i], data[j]);
        }
    }

    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double angle = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(angle), std::sin(angle));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (std::size_t k = 0; k < len / 2; ++k) {
                const std::complex<double> u = data[i + k];
                const std::complex<double> v = data[i + k + len / 2] * w;
                data[i + k] = u + v;
                data[i + k + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

std::vector<float> FftAnalyzer::computeLtas(const float *input, std::size_t numFrames) noexcept {
    const std::size_t n = static_cast<std::size_t>(cfg_.fftSize);
    const std::size_t bins = n / 2 + 1;
    std::vector<float> result(bins, kFloorDb);

    if (input == nullptr || numFrames == 0 || n < 2) {
        return result;
    }

    const std::size_t hop = static_cast<std::size_t>(cfg_.hopSize);
    std::vector<double> accum(bins, 0.0);
    std::size_t frameCount = 0;
    spectrogram_.clear();

    // Frame start positions: prefer full frames; fall back to a single
    // zero-padded frame for inputs shorter than one FFT window.
    std::vector<std::size_t> positions;
    for (std::size_t p = 0; p + n <= numFrames; p += hop) {
        positions.push_back(p);
    }
    if (positions.empty() && numFrames > 0) {
        positions.push_back(0);
    }

    for (std::size_t pos : positions) {
        std::vector<std::complex<double>> data(n, std::complex<double>(0.0, 0.0));
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t src = pos + i;
            float sample = 0.0f;
            if (src < numFrames) {
                sample = input[src];
                if (!std::isfinite(sample)) {
                    sample = 0.0f;
                }
            }
            data[i] = static_cast<double>(sample) * static_cast<double>(window_[i]);
        }

        radix2Fft(data);

        std::vector<float> frameMag(bins, kFloorDb);
        for (std::size_t k = 0; k < bins; ++k) {
            double mag = std::abs(data[k]);
            if (k > 0 && k < n / 2) {
                mag *= 2.0 / static_cast<double>(n);
            } else {
                mag /= static_cast<double>(n);
            }
            if (!std::isfinite(mag) || mag < 0.0) {
                mag = 0.0;
            }
            accum[k] += mag;
            float db = kFloorDb;
            if (mag > 0.0) {
                db = static_cast<float>(20.0 * std::log10(mag));
                if (db < kFloorDb) {
                    db = kFloorDb;
                }
            }
            frameMag[k] = db;
        }
        spectrogram_.push_back(frameMag);
        ++frameCount;
    }

    if (frameCount == 0) {
        return result;
    }
    for (std::size_t k = 0; k < bins; ++k) {
        const double avgMag = accum[k] / static_cast<double>(frameCount);
        float db = kFloorDb;
        if (avgMag > 0.0 && std::isfinite(avgMag)) {
            db = static_cast<float>(20.0 * std::log10(avgMag));
            if (db < kFloorDb) {
                db = kFloorDb;
            }
        }
        result[k] = db;
    }
    return result;
}

std::vector<float> FftAnalyzer::computeLtas(const float *input, std::int64_t numFrames) noexcept {
    if (numFrames <= 0) {
        return computeLtas(input, static_cast<std::size_t>(0));
    }
    return computeLtas(input, static_cast<std::size_t>(numFrames));
}

std::vector<float> FftAnalyzer::computeLtas(const float *input, int numFrames) noexcept {
    if (numFrames <= 0) {
        return computeLtas(input, static_cast<std::size_t>(0));
    }
    return computeLtas(input, static_cast<std::size_t>(numFrames));
}

FftAnalyzer::ProblemZones FftAnalyzer::detectProblemZones(const float *ltasDb) const noexcept {
    ProblemZones zones;
    if (ltasDb == nullptr) {
        return zones;
    }
    const std::size_t n = static_cast<std::size_t>(cfg_.fftSize);
    const std::size_t bins = n / 2 + 1;
    // Compute a simple mean level for relative peak detection.
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t k = 0; k < bins; ++k) {
        const float v = ltasDb[k];
        if (std::isfinite(v)) {
            sum += v;
            ++count;
        }
    }
    const double mean = (count > 0) ? (sum / static_cast<double>(count)) : -60.0;

    auto bandHasPeak = [&](double lo, double hi) -> bool {
        float peak = -1000.0f;
        for (std::size_t k = 0; k < bins; ++k) {
            const double freq = static_cast<double>(k) * static_cast<double>(cfg_.sampleRate) /
                                static_cast<double>(n);
            if (freq >= lo && freq <= hi) {
                const float v = ltasDb[k];
                if (std::isfinite(v) && v > peak) {
                    peak = v;
                }
            }
        }
        return peak > mean + 6.0 && peak > -60.0f;
    };

    zones.boom_150_300 = bandHasPeak(150.0, 300.0);
    zones.resonance_500_1000 = bandHasPeak(500.0, 1000.0);
    zones.sibilance_6k_9k = bandHasPeak(6000.0, 9000.0);

    // Formant peaks: local maxima in 500-4000 Hz above mean + 3 dB.
    for (std::size_t k = 1; k + 1 < bins; ++k) {
        const double freq =
            static_cast<double>(k) * static_cast<double>(cfg_.sampleRate) / static_cast<double>(n);
        if (freq < 500.0 || freq > 4000.0) {
            continue;
        }
        const float v = ltasDb[k];
        if (!std::isfinite(v) || v <= mean + 3.0) {
            continue;
        }
        if (v >= ltasDb[k - 1] && v >= ltasDb[k + 1]) {
            zones.formantPeaks.emplace_back(static_cast<float>(freq), v);
        }
    }

    return zones;
}

} // namespace dsp
