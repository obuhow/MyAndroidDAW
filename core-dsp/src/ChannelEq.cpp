#include "dsp/ChannelEq.h"

#include <algorithm>
#include <cmath>

namespace dsp {

namespace {

constexpr float kMinActiveGainDb = 1e-3F;
constexpr double kTimeConstantSeconds = 0.010;

// Non-finite parameters fall back to the documented default, then clamp.
inline float clampedOr(float value, float fallback, float lo, float hi) noexcept {
    if (!std::isfinite(value)) {
        value = fallback;
    }
    return std::clamp(value, lo, hi);
}

} // namespace

void ChannelEq::prepare(double sampleRate) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    if (sampleRate != sampleRate_) {
        sampleRate_ = sampleRate;
        smoothingStep_ = -std::expm1(-1.0 / (kTimeConstantSeconds * sampleRate_));
        coefficientsDirty_ = true;
        updateCoefficients(true);
    }
}

void ChannelEq::reset() noexcept {
    hpf_.filter.reset();
    lowShelf_.filter.reset();
    midPeak_.filter.reset();
    highShelf_.filter.reset();
    hasProcessed_ = false;
    if (transitioning_) {
        updateCoefficients(true);
    }
}

void ChannelEq::setParams(const ChannelEqParams &params) noexcept {
    ChannelEqParams clamped{};
    clamped.enabled = params.enabled;
    clamped.hpfEnabled = params.hpfEnabled;
    clamped.hpfFreqHz = clampedOr(params.hpfFreqHz, 80.0f, 20.0f, 300.0f);
    clamped.lowGainDb = clampedOr(params.lowGainDb, 0.0f, -12.0f, 12.0f);
    clamped.midGainDb = clampedOr(params.midGainDb, 0.0f, -12.0f, 12.0f);
    clamped.midFreqHz = clampedOr(params.midFreqHz, 1000.0f, 250.0f, 6000.0f);
    clamped.highGainDb = clampedOr(params.highGainDb, 0.0f, -12.0f, 12.0f);

    const bool changed = clamped != params_;
    params_ = clamped;

    if (!params_.enabled) {
        hasProcessed_ = false;
    }
    if (changed || coefficientsDirty_) {
        if (hasProcessed_) {
            transitioning_ = true;
        } else {
            updateCoefficients(true);
        }
    }
}

const ChannelEqParams &ChannelEq::params() const noexcept { return params_; }

bool ChannelEq::updateBand(Band &band, BiquadType type, double freqHz, double q, double gainDb,
                           bool enabled, bool immediate) noexcept {
    const auto advance = [this](double current, double target, double tolerance) {
        return std::abs(target - current) <= tolerance
                   ? target
                   : current + (target - current) * smoothingStep_;
    };
    if (std::abs(gainDb) < kMinActiveGainDb) {
        gainDb = 0.0;
    }
    const double nextGain = immediate ? gainDb : advance(band.gainDb, gainDb, 1e-6);
    const bool active =
        enabled && (type == BiquadType::HighPass || gainDb != 0.0 || nextGain != 0.0);
    const double nextFreq = immediate || !active ? freqHz : advance(band.freqHz, freqHz, 1e-4);
    if (active && (coefficientsDirty_ || !band.active || nextFreq != band.freqHz ||
                   nextGain != band.gainDb)) {
        // Design a fresh RBJ section in parameter space. configure() keeps
        // all three histories; there is no interpolation of the poles.
        band.filter.configure(type, sampleRate_, nextFreq, q, nextGain);
    }
    band.active = active;
    band.freqHz = nextFreq;
    band.gainDb = nextGain;
    return nextFreq != freqHz || nextGain != gainDb;
}

void ChannelEq::updateCoefficients(bool immediate) noexcept {
    transitioning_ = updateBand(hpf_, BiquadType::HighPass, params_.hpfFreqHz, 0.7071, 0.0,
                                params_.hpfEnabled, immediate);
    transitioning_ |= updateBand(lowShelf_, BiquadType::LowShelf, 120.0, 0.7071, params_.lowGainDb,
                                 true, immediate);
    transitioning_ |= updateBand(midPeak_, BiquadType::Peaking, params_.midFreqHz, 1.0,
                                 params_.midGainDb, true, immediate);
    transitioning_ |= updateBand(highShelf_, BiquadType::HighShelf, 8000.0, 0.7071,
                                 params_.highGainDb, true, immediate);
    coefficientsDirty_ = false;
}

template <std::size_t Channels>
void ChannelEq::processInPlace(float *samples, std::size_t numFrames) noexcept {
    if (!params_.enabled || samples == nullptr || numFrames == 0) {
        return;
    }

    hasProcessed_ = true;
    const auto process = [this](float *data, std::size_t frames) {
        for (auto *band : {&hpf_, &lowShelf_, &midPeak_, &highShelf_}) {
            if (band->active) {
                if constexpr (Channels == 1) {
                    band->filter.processMonoInPlace(data, frames);
                } else {
                    band->filter.processStereoInPlace(data, frames);
                }
            }
        }
    };
    while (transitioning_ && numFrames > 0) {
        updateCoefficients(false);
        process(samples, 1);
        samples += Channels;
        --numFrames;
    }
    if (numFrames > 0) {
        process(samples, numFrames);
    }
}

void ChannelEq::processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept {
    processInPlace<2>(stereoInterleaved, numFrames);
}

void ChannelEq::processMonoInPlace(float *mono, std::size_t numFrames) noexcept {
    processInPlace<1>(mono, numFrames);
}

float ChannelEq::magnitudeDbAt(double freqHz) const noexcept {
    if (!params_.enabled || !std::isfinite(freqHz) || freqHz <= 0.0) {
        return 0.0f;
    }

    double magnitude = 1.0;
    for (const auto *band : {&hpf_, &lowShelf_, &midPeak_, &highShelf_}) {
        if (band->active) {
            magnitude *= band->filter.magnitudeAt(freqHz, sampleRate_);
        }
    }

    if (!(magnitude > 0.0)) {
        return -120.0f;
    }
    return static_cast<float>(20.0 * std::log10(magnitude));
}

} // namespace dsp
