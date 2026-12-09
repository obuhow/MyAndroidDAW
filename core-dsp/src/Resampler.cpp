#include "dsp/Resampler.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dsp {

namespace {

double sinc(double x) noexcept {
    if (x == 0.0) {
        return 1.0;
    }
    const double pix = 3.14159265358979323846 * x;
    return std::sin(pix) / pix;
}

} // namespace

double Resampler::besselI0(double x) noexcept {
    double sum = 1.0;
    double term = 1.0;
    const double half = x * 0.5;
    const double halfSq = half * half;
    for (int k = 1; k < 64; ++k) {
        term *= halfSq / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < 1e-15 * sum) {
            break;
        }
    }
    return sum;
}

void Resampler::buildTable() noexcept {
    phaseTable_.assign((kPhases + 1) * kPhaseStride, 0.0F);

    const double beta = 8.6;
    const double i0Beta = besselI0(beta);
    const double fc = 0.45 * static_cast<double>(std::min(sourceRate_, targetRate_)) /
                      static_cast<double>(sourceRate_);
    const double K = static_cast<double>(kHalfWindow);

    for (std::size_t p = 0; p < kPhases; ++p) {
        float *const phase = phaseTable_.data() + p * kPhaseStride;
        const double phi = static_cast<double>(p) / static_cast<double>(kPhases);
        for (std::size_t k = 0; k < kTaps; ++k) {
            const double d = static_cast<double>(k) - static_cast<double>(kHalfWindow); // -48..47
            const double delta = phi - d;
            double raw = 0.0;
            if (std::fabs(delta) < K) {
                const double t = delta / K;
                const double window = besselI0(beta * std::sqrt(1.0 - t * t)) / i0Beta;
                raw = sinc(2.0 * fc * delta) * window;
            }
            phase[k] = static_cast<float>(raw);
        }
        // normalize sum to 1
        double sum = 0.0;
        for (std::size_t k = 0; k < kTaps; ++k) {
            sum += phase[k];
        }
        if (sum != 0.0) {
            const float inv = static_cast<float>(1.0 / sum);
            for (std::size_t k = 0; k < kTaps; ++k) {
                phase[k] *= inv;
            }
        }
    }

    // Phase 1.0 is phase 0.0 centered one source frame later. Shift the
    // normalized row right by one tap, retaining its rightmost tap.
    std::copy_n(phaseTable_.data(), kTaps, phaseTable_.data() + kPhases * kPhaseStride + 1);
}

void Resampler::prepare(std::uint32_t sourceRate, std::uint32_t targetRate,
                        std::uint16_t channels) noexcept {
    sourceRate_ = sourceRate;
    targetRate_ = targetRate;
    channels_ = channels;
    phaseTable_.clear();
    if (sourceRate == 0 || targetRate == 0 || channels == 0) {
        return;
    }
    if (sourceRate == targetRate) {
        return;
    }
    buildTable();
}

std::int64_t Resampler::outputFramesFor(std::int64_t inFrames) const noexcept {
    if (inFrames < 0 || sourceRate_ == 0) {
        return 0;
    }
    return (inFrames * static_cast<std::int64_t>(targetRate_) +
            static_cast<std::int64_t>(sourceRate_) / 2) /
           static_cast<std::int64_t>(sourceRate_);
}

std::int64_t Resampler::process(const float *in, std::int64_t inFrames, float *out,
                                std::int64_t maxOutFrames) noexcept {
    if (inFrames < 0) {
        inFrames = 0;
    }
    if (sourceRate_ == 0 || targetRate_ == 0 || channels_ == 0) {
        return -1;
    }

    const std::int64_t needed = outputFramesFor(inFrames);

    if (maxOutFrames < needed) {
        return -1;
    }

    if (needed <= 0) {
        return 0;
    }

    if (sourceRate_ == targetRate_) {
        // identity path
        if (in != nullptr && out != nullptr && in != out) {
            std::memcpy(out, in, static_cast<std::size_t>(inFrames) * channels_ * sizeof(float));
        }
        return inFrames;
    }

    if (in == nullptr || out == nullptr) {
        return -1;
    }

    const std::int64_t src = static_cast<std::int64_t>(sourceRate_);
    const std::int64_t dst = static_cast<std::int64_t>(targetRate_);
    const std::uint16_t ch = channels_;

    for (std::int64_t m = 0; m < needed; ++m) {
        const std::int64_t posNum = m * src;
        const std::int64_t i = posNum / dst;
        const double frac = static_cast<double>(posNum % dst) / static_cast<double>(dst);

        // phase index
        double phasePos = frac * static_cast<double>(kPhases);
        std::size_t p0 = static_cast<std::size_t>(phasePos);
        if (p0 >= kPhases) {
            p0 = kPhases - 1;
        }
        const std::size_t p1 = p0 + 1;
        const std::size_t taps = p1 == kPhases ? kPhaseStride : kTaps;
        const float *const phase0 = phaseTable_.data() + p0 * kPhaseStride;
        const float *const phase1 = phaseTable_.data() + p1 * kPhaseStride;
        const double alpha = phasePos - static_cast<double>(p0);

        for (std::uint16_t c = 0; c < ch; ++c) {
            double acc = 0.0;
            for (std::size_t k = 0; k < taps; ++k) {
                const std::int64_t idx =
                    i + static_cast<std::int64_t>(k) - static_cast<std::int64_t>(kHalfWindow);
                if (idx < 0 || idx >= inFrames) {
                    continue;
                }
                const float c0 = phase0[k];
                const float c1 = phase1[k];
                const double coeff = static_cast<double>(c0) +
                                     alpha * (static_cast<double>(c1) - static_cast<double>(c0));
                acc += coeff * static_cast<double>(in[idx * ch + c]);
            }
            out[m * ch + c] = static_cast<float>(acc);
        }
    }

    return needed;
}

} // namespace dsp
