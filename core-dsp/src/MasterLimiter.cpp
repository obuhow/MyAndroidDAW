#include "dsp/MasterLimiter.h"

#include <algorithm>
#include <cmath>

namespace dsp {

namespace {

// dbToLinear from dsp/Mixer.h is not re-included here to keep the limiter
// self-contained; the formula is identical.
inline double dbToLinear(double db) noexcept {
    if (db <= -96.0) {
        return 0.0;
    }
    return std::pow(10.0, db / 20.0);
}

// Non-finite input samples are treated as silence; the limiter must never
// produce NaN or Inf.
inline double saneSample(float sample) noexcept {
    return std::isfinite(sample) ? static_cast<double>(sample) : 0.0;
}

} // namespace

void MasterLimiter::prepare(double sampleRate) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    if (sampleRate != sampleRate_) {
        sampleRate_ = sampleRate;
        updateReleaseCoefficient();
    }
}

void MasterLimiter::reset() noexcept {
    currentGain_ = 1.0;
    lastGainReductionDb_ = 0.0f;
}

void MasterLimiter::setParams(const MasterLimiterParams &params) noexcept {
    MasterLimiterParams clamped{};
    clamped.enabled = params.enabled;
    clamped.ceilingDb =
        std::isfinite(params.ceilingDb) ? std::clamp(params.ceilingDb, -6.0f, 0.0f) : -0.3f;
    clamped.releaseMs =
        std::isfinite(params.releaseMs) ? std::clamp(params.releaseMs, 10.0f, 500.0f) : 80.0f;

    const bool changed = clamped != params_;
    params_ = clamped;

    if (changed) {
        ceilingLinear_ = dbToLinear(params_.ceilingDb);
        updateReleaseCoefficient();
    }
}

const MasterLimiterParams &MasterLimiter::params() const noexcept { return params_; }

void MasterLimiter::updateReleaseCoefficient() noexcept {
    const double releaseFrames = static_cast<double>(params_.releaseMs) * 0.001 * sampleRate_;
    if (releaseFrames <= 1.0) {
        releaseCoefficient_ = 0.0;
    } else {
        releaseCoefficient_ = std::exp(-1.0 / releaseFrames);
    }
}

void MasterLimiter::processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept {
    if (!params_.enabled) {
        lastGainReductionDb_ = 0.0f;
        return;
    }
    if (stereoInterleaved == nullptr || numFrames == 0) {
        lastGainReductionDb_ = 0.0f;
        return;
    }

    const double ceiling = ceilingLinear_;
    double gain = currentGain_;
    double minGain = 1.0;

    for (std::size_t frame = 0; frame < numFrames; ++frame) {
        double outL = saneSample(stereoInterleaved[2 * frame]);
        double outR = saneSample(stereoInterleaved[2 * frame + 1]);

        // Stereo-linked peak detection.
        const double peak = std::max(std::abs(outL), std::abs(outR));

        double targetGain = 1.0;
        if (peak > ceiling && peak > 0.0) {
            targetGain = ceiling / peak;
        }

        // Instantaneous attack, smooth exponential release.
        if (targetGain < gain) {
            gain = targetGain;
        } else {
            gain = targetGain + (gain - targetGain) * releaseCoefficient_;
        }

        outL *= gain;
        outR *= gain;

        // Final safety clamp so the output never exceeds the ceiling.
        outL = std::clamp(outL, -ceiling, ceiling);
        outR = std::clamp(outR, -ceiling, ceiling);

        stereoInterleaved[2 * frame] = static_cast<float>(outL);
        stereoInterleaved[2 * frame + 1] = static_cast<float>(outR);

        if (gain < minGain) {
            minGain = gain;
        }
    }

    currentGain_ = gain;
    lastGainReductionDb_ = minGain < 1.0 ? static_cast<float>(20.0 * std::log10(minGain)) : 0.0f;
}

float MasterLimiter::lastGainReductionDb() const noexcept { return lastGainReductionDb_; }

} // namespace dsp
