#include "dsp/ChannelEq.h"

#include <algorithm>
#include <cmath>

namespace dsp {

namespace {

constexpr float kMinActiveGainDb = 1e-3F;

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
        coefficientsDirty_ = true;
    }
}

void ChannelEq::reset() noexcept {
    hpf_.reset();
    lowShelf_.reset();
    midPeak_.reset();
    highShelf_.reset();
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

    if (changed || coefficientsDirty_) {
        updateCoefficients();
        coefficientsDirty_ = false;
    }
}

const ChannelEqParams &ChannelEq::params() const noexcept { return params_; }

void ChannelEq::updateCoefficients() noexcept {
    hpfActive_ = params_.hpfEnabled;
    hpf_.configure(hpfActive_ ? BiquadType::HighPass : BiquadType::Bypass, sampleRate_,
                   params_.hpfFreqHz, 0.7071, 0.0);

    lowActive_ = std::abs(params_.lowGainDb) >= kMinActiveGainDb;
    lowShelf_.configure(lowActive_ ? BiquadType::LowShelf : BiquadType::Bypass, sampleRate_, 120.0,
                        0.7071, params_.lowGainDb);

    midActive_ = std::abs(params_.midGainDb) >= kMinActiveGainDb;
    midPeak_.configure(midActive_ ? BiquadType::Peaking : BiquadType::Bypass, sampleRate_,
                       params_.midFreqHz, 1.0, params_.midGainDb);

    highActive_ = std::abs(params_.highGainDb) >= kMinActiveGainDb;
    highShelf_.configure(highActive_ ? BiquadType::HighShelf : BiquadType::Bypass, sampleRate_,
                         8000.0, 0.7071, params_.highGainDb);
}

void ChannelEq::processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept {
    if (!params_.enabled || stereoInterleaved == nullptr || numFrames == 0) {
        return;
    }

    if (hpfActive_) {
        hpf_.processStereoInPlace(stereoInterleaved, numFrames);
    }
    if (lowActive_) {
        lowShelf_.processStereoInPlace(stereoInterleaved, numFrames);
    }
    if (midActive_) {
        midPeak_.processStereoInPlace(stereoInterleaved, numFrames);
    }
    if (highActive_) {
        highShelf_.processStereoInPlace(stereoInterleaved, numFrames);
    }
}

void ChannelEq::processMonoInPlace(float *mono, std::size_t numFrames) noexcept {
    if (!params_.enabled || mono == nullptr || numFrames == 0) {
        return;
    }

    if (hpfActive_) {
        hpf_.processMonoInPlace(mono, numFrames);
    }
    if (lowActive_) {
        lowShelf_.processMonoInPlace(mono, numFrames);
    }
    if (midActive_) {
        midPeak_.processMonoInPlace(mono, numFrames);
    }
    if (highActive_) {
        highShelf_.processMonoInPlace(mono, numFrames);
    }
}

float ChannelEq::magnitudeDbAt(double freqHz) const noexcept {
    if (!params_.enabled || !std::isfinite(freqHz) || freqHz <= 0.0) {
        return 0.0f;
    }

    double magnitude = 1.0;
    if (hpfActive_) {
        magnitude *= hpf_.magnitudeAt(freqHz, sampleRate_);
    }
    if (lowActive_) {
        magnitude *= lowShelf_.magnitudeAt(freqHz, sampleRate_);
    }
    if (midActive_) {
        magnitude *= midPeak_.magnitudeAt(freqHz, sampleRate_);
    }
    if (highActive_) {
        magnitude *= highShelf_.magnitudeAt(freqHz, sampleRate_);
    }

    if (!(magnitude > 0.0)) {
        return -120.0f;
    }
    return static_cast<float>(20.0 * std::log10(magnitude));
}

} // namespace dsp
