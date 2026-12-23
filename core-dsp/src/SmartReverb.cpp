#include "dsp/SmartReverb.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace dsp {

namespace {
inline void flushDenormal(float &v) noexcept {
    if (std::fabs(v) < 1e-20f) {
        v = 0.0f;
    }
}

inline float clampf(float v, float lo, float hi) noexcept {
    if (!std::isfinite(v)) {
        return lo;
    }
    return std::clamp(v, lo, hi);
}

float duckCoefficient(float timeMs, double sampleRate) noexcept {
    const float coeff = 1.0f - std::exp(-1.0f / (timeMs * 0.001f * static_cast<float>(sampleRate)));
    return std::isfinite(coeff) ? std::clamp(coeff, 0.0f, 1.0f) : 0.0f;
}

double safeSampleRate(double sampleRate) noexcept {
    return std::isfinite(sampleRate) && sampleRate > 0.0 ? sampleRate : 48000.0;
}

std::size_t preDelaySamples(double sampleRate) noexcept {
    return static_cast<std::size_t>(SmartReverb::kMaxPreDelayMs * sampleRate / 1000.0 + 1.0);
}
} // namespace

void SmartReverb::clampParams() noexcept {
    params_.wetHpfFreqHz = clampf(params_.wetHpfFreqHz, 20.0f, 1200.0f);
    params_.wetLpfFreqHz = clampf(params_.wetLpfFreqHz, 1500.0f, 18000.0f);
    params_.preDelayMs = clampf(params_.preDelayMs, 0.0f, 100.0f);
    params_.duckThresholdDb = clampf(params_.duckThresholdDb, -60.0f, 0.0f);
    params_.duckRatio = clampf(params_.duckRatio, 1.0f, 20.0f);
    params_.duckAttackMs = clampf(params_.duckAttackMs, 0.5f, 100.0f);
    params_.duckReleaseMs = clampf(params_.duckReleaseMs, 10.0f, 1000.0f);
    params_.duckMaxReductionDb = clampf(params_.duckMaxReductionDb, -24.0f, 0.0f);
}

void SmartReverb::prepare(double sampleRate) {
    delayStorage_.resize(delayStorageSamples(sampleRate));
    prepare(sampleRate, delayStorage_);
}

std::size_t SmartReverb::delayStorageSamples(double sampleRate) noexcept {
    const auto rate = safeSampleRate(sampleRate);
    return 2 * preDelaySamples(rate) + StereoReverb::delayStorageSamples(rate);
}

void SmartReverb::prepare(double sampleRate, std::span<float> delayStorage) noexcept {
    prepared_ = false;
    if (delayStorage.size() < delayStorageSamples(sampleRate)) {
        preDelayL_ = {};
        preDelayR_ = {};
        reverb_.prepare(sampleRate, {});
        return;
    }
    sampleRate_ = safeSampleRate(sampleRate);
    const auto maxSamples = preDelaySamples(sampleRate_);
    preDelayL_ = delayStorage.first(maxSamples);
    preDelayR_ = delayStorage.subspan(maxSamples, maxSamples);
    std::fill_n(delayStorage.data(), 2 * maxSamples, 0.0F);
    preDelaySize_ = maxSamples;
    preDelayWrite_ = 0;

    reverb_.prepare(sampleRate_, delayStorage.subspan(2 * maxSamples));

    updateCoefficients(params_);

    duckEnvelope_ = 0.0f;
    lastDuckReductionDb_ = 0.0f;
    prepared_ = true;
}

void SmartReverb::reset() noexcept {
    std::fill(preDelayL_.begin(), preDelayL_.end(), 0.0f);
    std::fill(preDelayR_.begin(), preDelayR_.end(), 0.0f);
    preDelayWrite_ = 0;
    reverb_.reset();
    wetHpf_.reset();
    wetLpf_.reset();
    duckEnvelope_ = 0.0f;
    lastDuckReductionDb_ = 0.0f;
}

void SmartReverb::setParams(const SmartReverbParams &params) noexcept {
    const SmartReverbParams previous = params_;
    params_ = params;
    clampParams();

    reverb_.setParams(params_.reverb);

    if (prepared_) {
        updateCoefficients(previous);
    }
}

void SmartReverb::updateCoefficients(const SmartReverbParams &previous) noexcept {
    const double nyquistLimit = 0.45 * sampleRate_;
    if (!prepared_ || std::min<double>(params_.wetHpfFreqHz, nyquistLimit) !=
                          std::min<double>(previous.wetHpfFreqHz, nyquistLimit)) {
        wetHpf_.configure(BiquadType::HighPass, sampleRate_, params_.wetHpfFreqHz, 0.7071, 0.0);
    }
    if (!prepared_ || std::min<double>(params_.wetLpfFreqHz, nyquistLimit) !=
                          std::min<double>(previous.wetLpfFreqHz, nyquistLimit)) {
        wetLpf_.configure(BiquadType::LowPass, sampleRate_, params_.wetLpfFreqHz, 0.7071, 0.0);
    }
    if (!prepared_ || params_.duckAttackMs != previous.duckAttackMs) {
        duckAttackCoeff_ = duckCoefficient(params_.duckAttackMs, sampleRate_);
    }
    if (!prepared_ || params_.duckReleaseMs != previous.duckReleaseMs) {
        duckReleaseCoeff_ = duckCoefficient(params_.duckReleaseMs, sampleRate_);
    }
    if (!prepared_ || params_.preDelayMs != previous.preDelayMs) {
        preDelaySamples_ = static_cast<std::size_t>(params_.preDelayMs * sampleRate_ / 1000.0);
    }
}

float SmartReverb::envelopeStep(float env, float level, float attackCoeff,
                                float releaseCoeff) const noexcept {
    if (level > env) {
        env += attackCoeff * (level - env);
    } else {
        env += releaseCoeff * (level - env);
    }
    flushDenormal(env);
    return env;
}

void SmartReverb::processWetStereoInPlace(const float *dryKeyStereo, float *wetStereoInOut,
                                          std::size_t numFrames) noexcept {
    if (wetStereoInOut == nullptr || numFrames == 0) {
        if (wetStereoInOut != nullptr) {
            std::fill_n(wetStereoInOut, 2 * numFrames, 0.0f);
        }
        lastDuckReductionDb_ = 0.0f;
        return;
    }

    if (!params_.enabled) {
        std::fill_n(wetStereoInOut, 2 * numFrames, 0.0f);
        lastDuckReductionDb_ = 0.0f;
        return;
    }

    if (!prepared_) {
        std::fill_n(wetStereoInOut, 2 * numFrames, 0.0f);
        lastDuckReductionDb_ = 0.0f;
        return;
    }

    const std::size_t delaySamples = preDelaySamples_;

    // Pre-delay ring buffer processing
    if (delaySamples == 0 || preDelaySize_ == 0) {
        // no delay; pass through
    } else {
        for (std::size_t frame = 0; frame < numFrames; ++frame) {
            const float inL = wetStereoInOut[2 * frame];
            const float inR = wetStereoInOut[2 * frame + 1];

            const std::size_t readIndex =
                (preDelayWrite_ + preDelaySize_ - delaySamples) % preDelaySize_;
            const float outL = preDelayL_[readIndex];
            const float outR = preDelayR_[readIndex];

            preDelayL_[preDelayWrite_] = inL;
            preDelayR_[preDelayWrite_] = inR;
            preDelayWrite_ = (preDelayWrite_ + 1) % preDelaySize_;

            wetStereoInOut[2 * frame] = outL;
            wetStereoInOut[2 * frame + 1] = outR;
        }
    }

    // Core reverb
    if (params_.reverb.enabled) {
        reverb_.processWetStereoInPlace(wetStereoInOut, numFrames);
    }

    // Abbey Road Wet EQ
    if (params_.wetEqEnabled) {
        wetHpf_.processStereoInPlace(wetStereoInOut, numFrames);
        wetLpf_.processStereoInPlace(wetStereoInOut, numFrames);
    }

    // Sidechain ducking
    float minReductionDb = 0.0f;
    bool hasReduction = false;
    if (params_.duckingEnabled && dryKeyStereo != nullptr) {
        for (std::size_t frame = 0; frame < numFrames; ++frame) {
            const float l = dryKeyStereo[2 * frame];
            const float r = dryKeyStereo[2 * frame + 1];
            float level = std::max(std::fabs(l), std::fabs(r));
            flushDenormal(level);

            if (level > duckEnvelope_) {
                duckEnvelope_ += duckAttackCoeff_ * (level - duckEnvelope_);
            } else {
                duckEnvelope_ += duckReleaseCoeff_ * (level - duckEnvelope_);
            }
            flushDenormal(duckEnvelope_);

            float levelDb = -120.0f;
            if (duckEnvelope_ > 1e-12f) {
                levelDb = 20.0f * std::log10(duckEnvelope_);
                if (!std::isfinite(levelDb)) {
                    levelDb = -120.0f;
                }
            }

            float reductionDb = 0.0f;
            if (levelDb > params_.duckThresholdDb) {
                reductionDb =
                    -(levelDb - params_.duckThresholdDb) * (1.0f - 1.0f / params_.duckRatio);
                if (reductionDb < params_.duckMaxReductionDb) {
                    reductionDb = params_.duckMaxReductionDb;
                }
                if (reductionDb > 0.0f) {
                    reductionDb = 0.0f;
                }
            }
            if (!std::isfinite(reductionDb)) {
                reductionDb = 0.0f;
            }

            const float gain = std::pow(10.0f, reductionDb / 20.0f);
            wetStereoInOut[2 * frame] *= gain;
            wetStereoInOut[2 * frame + 1] *= gain;

            if (!hasReduction || reductionDb < minReductionDb) {
                minReductionDb = reductionDb;
                hasReduction = true;
            }
        }
    }
    lastDuckReductionDb_ = hasReduction ? minReductionDb : 0.0f;
}

} // namespace dsp
