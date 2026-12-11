#include "dsp/m5/PhaseVocoder.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dsp::m5 {
namespace {
constexpr double kTurn = 2.0 * std::numbers::pi;
}

PhaseVocoder::PhaseVocoder()
    : left_(kSize), right_(kSize), previousLeft_(kHalf + 1), previousRight_(kHalf + 1),
      twiddles_(kHalf), window_(kSize), powers_(kHalf + 1), correction_(kHalf + 1),
      propagated_(kHalf + 1), binAdvance_(kHalf + 1), reverse_(kSize), peaks_(kHalf) {
    for (int i = 0; i < kSize; ++i) {
        window_[i] = 0.5 - 0.5 * std::cos(kTurn * i / kSize);
        reverse_[i] = (reverse_[i / 2] >> 1) | ((i & 1) != 0 ? kHalf : 0);
    }
    for (int bin = 0; bin < kHalf; ++bin) {
        twiddles_[bin] = std::polar(1.0, -kTurn * bin / kSize);
        binAdvance_[bin] = kTurn * bin * kHop / kSize;
    }
}

void PhaseVocoder::transform(std::vector<Complex> &spectrum, bool inverse) const noexcept {
    for (int i = 0; i < kSize; ++i)
        if (i < reverse_[i])
            std::swap(spectrum[i], spectrum[reverse_[i]]);
    for (int size = 2; size <= kSize; size *= 2) {
        const int half = size / 2;
        const int stride = kSize / size;
        for (int start = 0; start < kSize; start += size) {
            for (int j = 0; j < half; ++j) {
                const auto root = twiddles_[j * stride];
                const auto even = spectrum[start + j];
                const auto odd = spectrum[start + j + half] * (inverse ? std::conj(root) : root);
                spectrum[start + j] = even + odd;
                spectrum[start + j + half] = even - odd;
            }
        }
    }
}

std::optional<std::int64_t> PhaseVocoder::loadFrame(std::span<const float> left,
                                                    std::span<const float> right,
                                                    std::int64_t inputStart) noexcept {
    // Keep the whole-buffer reference path allocation-free inside its frame loop.
    for (int i = 0; i < kSize; ++i) {
        const auto source = inputStart + i;
        left_[i] = source >= 0 && static_cast<std::uint64_t>(source) < left.size()
                       ? left[static_cast<std::size_t>(source)] * window_[i]
                       : 0.0;
        right_[i] = source >= 0 && static_cast<std::uint64_t>(source) < right.size()
                        ? right[static_cast<std::size_t>(source)] * window_[i]
                        : 0.0;
    }
    return detectTransient(inputStart);
}

std::optional<std::int64_t> PhaseVocoder::loadFrameWindow(std::span<const float> left,
                                                          std::span<const float> right) noexcept {
    if (left.size() != kSize || right.size() != kSize)
        return std::nullopt;
    for (int i = 0; i < kSize; ++i) {
        left_[i] = left[i] * window_[i];
        right_[i] = right[i] * window_[i];
    }
    return detectTransient(0);
}

std::optional<std::int64_t> PhaseVocoder::detectTransient(std::int64_t inputStart) const noexcept {
    double energy = 0.0;
    double peakPower = 0.0;
    int peak = 0;
    for (int i = 0; i < kSize; ++i) {
        const double l = left_[i].real();
        const double r = right_[i].real();
        const double power = l * l + r * r;
        energy += power;
        if (power > peakPower) {
            peakPower = power;
            peak = i;
        }
    }
    // Anchor isolated, compact events; leave sustained attacks in the normal
    // peak-locking path. This uses energy in both channels, even in anti-phase.
    constexpr int radius = 16;
    const double required = 0.9 * energy;
    if (energy <= 1e-24 || (2 * radius + 1) * peakPower < required)
        return std::nullopt;
    double localEnergy = 0.0;
    for (int i = std::max(0, peak - radius); i <= std::min(kSize - 1, peak + radius); ++i)
        localEnergy += std::norm(left_[i]) + std::norm(right_[i]);
    return localEnergy >= required ? std::optional{inputStart + peak} : std::nullopt;
}

void PhaseVocoder::synthesize(int synthesisHop,
                              std::optional<double> transientDisplacement) noexcept {
    transform(left_, false);
    transform(right_, false);

    double maximum = 0.0;
    for (int bin = 0; bin <= kHalf; ++bin) {
        powers_[bin] = std::norm(left_[bin]) + std::norm(right_[bin]);
        maximum = std::max(maximum, powers_[bin]);
    }
    const double peakFloor = std::max(1e-24, maximum * 1e-10);
    int peakCount = 0;
    for (int bin = 1; bin < kHalf; ++bin) {
        if (powers_[bin] >= peakFloor && powers_[bin] > powers_[bin - 1] &&
            powers_[bin] >= powers_[bin + 1]) {
            peaks_[peakCount++] = bin;
        }

        const auto cross = left_[bin] * std::conj(previousLeft_[bin]) +
                           right_[bin] * std::conj(previousRight_[bin]);
        propagated_[bin] = 0.0;
        if (std::norm(cross) > peakFloor * peakFloor) {
            const double expected = binAdvance_[bin];
            const double residual = std::remainder(std::arg(cross) - expected, kTurn);
            const double omega = (expected + residual) / kHop;
            propagated_[bin] =
                std::remainder(correction_[bin] + omega * (synthesisHop - kHop), kTurn);
        }
        previousLeft_[bin] = left_[bin];
        previousRight_[bin] = right_[bin];
    }

    int region = 0;
    for (int bin = 1; bin < kHalf; ++bin) {
        while (region + 1 < peakCount && 2 * bin > peaks_[region] + peaks_[region + 1])
            ++region;
        if (transientDisplacement) {
            // Move this frame's event from its original window offset to the
            // offset dictated by the same time map used by the resampler.
            correction_[bin] = std::remainder(-kTurn * bin * *transientDisplacement / kSize, kTurn);
        } else {
            correction_[bin] = propagated_[peakCount == 0 ? bin : peaks_[region]];
        }
        const auto rotation = std::polar(1.0, correction_[bin]);
        left_[bin] *= rotation;
        right_[bin] *= rotation;
        left_[kSize - bin] = std::conj(left_[bin]);
        right_[kSize - bin] = std::conj(right_[bin]);
    }
    left_[0].imag(0.0);
    right_[0].imag(0.0);
    left_[kHalf].imag(0.0);
    right_[kHalf].imag(0.0);
    transform(left_, true);
    transform(right_, true);
}

std::array<double, 2> PhaseVocoder::sample(int index) const noexcept {
    const double scale = window_[index] / kSize;
    return {left_[index].real() * scale, right_[index].real() * scale};
}

double PhaseVocoder::weight(int index) const noexcept { return window_[index] * window_[index]; }

} // namespace dsp::m5
