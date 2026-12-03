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
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    sampleRate_ = sampleRate;

    const std::size_t maxSamples =
        static_cast<std::size_t>(kMaxPreDelayMs * sampleRate / 1000.0 + 1.0);
    preDelayL_.assign(maxSamples, 0.0f);
    preDelayR_.assign(maxSamples, 0.0f);
    preDelaySize_ = maxSamples;
    preDelayWrite_ = 0;
    preDelaySamples_ = 0;

    reverb_.prepare(sampleRate);

    wetHpf_.configure(BiquadType::HighPass, sampleRate, params_.wetHpfFreqHz, 0.7071, 0.0);
    wetLpf_.configure(BiquadType::LowPass, sampleRate, params_.wetLpfFreqHz, 0.7071, 0.0);

    const float attackMs = params_.duckAttackMs;
    const float releaseMs = params_.duckReleaseMs;
    duckAttackCoeff_ =
        1.0f - std::exp(-1.0f / (attackMs * 0.001f * static_cast<float>(sampleRate)));
    duckReleaseCoeff_ =
        1.0f - std::exp(-1.0f / (releaseMs * 0.001f * static_cast<float>(sampleRate)));
    if (!std::isfinite(duckAttackCoeff_)) {
        duckAttackCoeff_ = 0.0f;
    }
    if (!std::isfinite(duckReleaseCoeff_)) {
        duckReleaseCoeff_ = 0.0f;
    }
    duckAttackCoeff_ = std::clamp(duckAttackCoeff_, 0.0f, 1.0f);
    duckReleaseCoeff_ = std::clamp(duckReleaseCoeff_, 0.0f, 1.0f);

    duckEnvelope_ = 0.0f;
    lastDuckReductionDb_ = 0.0f;
    prepared_ = true;
}

void SmartReverb::reset() noexcept {
    std::fill(preDelayL_.begin(), preDelayL_.end(), 0.0f);
    std::fill(preDelayR_.begin(), preDelayR_.end(), 0.0f);
    preDelayWrite_ = 0;
    preDelaySamples_ = 0;
    reverb_.reset();
    wetHpf_.reset();
    wetLpf_.reset();
    duckEnvelope_ = 0.0f;
    lastDuckReductionDb_ = 0.0f;
}

void SmartReverb::setParams(const SmartReverbParams &params) noexcept {
    params_ = params;
    clampParams();

    reverb_.setParams(params_.reverb);

    const double sr = sampleRate_;
    wetHpf_.configure(BiquadType::HighPass, sr, params_.wetHpfFreqHz, 0.7071, 0.0);
    wetLpf_.configure(BiquadType::LowPass, sr, params_.wetLpfFreqHz, 0.7071, 0.0);

    const float attackMs = params_.duckAttackMs;
    const float releaseMs = params_.duckReleaseMs;
    duckAttackCoeff_ = 1.0f - std::exp(-1.0f / (attackMs * 0.001f * static_cast<float>(sr)));
    duckReleaseCoeff_ = 1.0f - std::exp(-1.0f / (releaseMs * 0.001f * static_cast<float>(sr)));
    if (!std::isfinite(duckAttackCoeff_)) {
        duckAttackCoeff_ = 0.0f;
    }
    if (!std::isfinite(duckReleaseCoeff_)) {
        duckReleaseCoeff_ = 0.0f;
    }
    duckAttackCoeff_ = std::clamp(duckAttackCoeff_, 0.0f, 1.0f);
    duckReleaseCoeff_ = std::clamp(duckReleaseCoeff_, 0.0f, 1.0f);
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

    const std::size_t delaySamples =
        static_cast<std::size_t>(params_.preDelayMs * sampleRate_ / 1000.0);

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
        ReverbParams rp = params_.reverb;
        rp.enabled = true;
        reverb_.setParams(rp);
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