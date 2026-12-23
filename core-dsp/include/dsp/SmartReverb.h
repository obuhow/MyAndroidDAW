#pragma once

#include "dsp/BiquadFilter.h"
#include "dsp/StereoReverb.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dsp {

struct SmartReverbParams {
    bool enabled = false;

    bool wetEqEnabled = true;
    float wetHpfFreqHz = 500.0f;
    float wetLpfFreqHz = 6000.0f;

    float preDelayMs = 25.0f;

    bool duckingEnabled = true;
    float duckThresholdDb = -20.0f;
    float duckRatio = 3.0f;
    float duckAttackMs = 5.0f;
    float duckReleaseMs = 150.0f;
    float duckMaxReductionDb = -12.0f;

    ReverbParams reverb{};
    // Independent master bus settings, used by SignalPath when SmartReverb is bypassed.
    ReverbParams masterReverb{};

    bool operator==(const SmartReverbParams &) const = default;
};

struct ReverbStyleRamp {
    float current = 1.0F;
    float target = 1.0F;
    float coefficient = 0.0F;

    float advance() noexcept {
        current += (target - current) * coefficient;
        return current;
    }
};

class SmartReverb {
  public:
    static constexpr float kMaxPreDelayMs = 100.0f;

    SmartReverb() = default;

    void prepare(double sampleRate);
    static std::size_t delayStorageSamples(double sampleRate) noexcept;
    // The caller keeps the returned-size storage alive until the next prepare.
    void prepare(double sampleRate, std::span<float> delayStorage) noexcept;
    void reset() noexcept;

    void setParams(const SmartReverbParams &params) noexcept;
    const SmartReverbParams &params() const noexcept { return params_; }

    void processWetStereoInPlace(const float *dryKeyStereo, float *wetStereoInOut,
                                 std::size_t numFrames) noexcept;

    float lastDuckReductionDb() const noexcept { return lastDuckReductionDb_; }

  private:
    void clampParams() noexcept;
    void updateCoefficients(const SmartReverbParams &previous) noexcept;
    float envelopeStep(float env, float level, float attackCoeff,
                       float releaseCoeff) const noexcept;

    SmartReverbParams params_{};
    double sampleRate_ = 48000.0;
    bool prepared_ = false;

    // pre-delay ring buffer
    std::vector<float> delayStorage_;
    std::span<float> preDelayL_;
    std::span<float> preDelayR_;
    std::size_t preDelaySize_ = 0;
    std::size_t preDelayWrite_ = 0;
    std::size_t preDelaySamples_ = 0;

    StereoReverb reverb_;

    BiquadFilter wetHpf_{};
    BiquadFilter wetLpf_{};

    float duckEnvelope_ = 0.0f;
    float duckAttackCoeff_ = 0.0f;
    float duckReleaseCoeff_ = 0.0f;
    float lastDuckReductionDb_ = 0.0f;
};

} // namespace dsp
