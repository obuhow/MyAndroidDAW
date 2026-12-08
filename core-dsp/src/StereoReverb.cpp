#include "dsp/StereoReverb.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace dsp {

namespace {

// Freeverb tuning (in samples at 44.1 kHz), scaled by sampleRate / 44100.
constexpr std::size_t kNumCombs = 8;
constexpr std::size_t kNumAllpasses = 4;
static_assert(kNumCombs == StereoReverb::kCombsPerChannel);
static_assert(kNumAllpasses == StereoReverb::kAllpassesPerChannel);
constexpr float kCombTuningL[kNumCombs] = {1116.0f, 1188.0f, 1277.0f, 1356.0f,
                                           1422.0f, 1491.0f, 1557.0f, 1617.0f};
constexpr float kCombTuningR[kNumCombs] = {1116.0f + 23.0f, 1188.0f + 23.0f, 1277.0f + 23.0f,
                                           1356.0f + 23.0f, 1422.0f + 23.0f, 1491.0f + 23.0f,
                                           1557.0f + 23.0f, 1617.0f + 23.0f};
constexpr float kAllpassTuningL[kNumAllpasses] = {556.0f, 441.0f, 341.0f, 225.0f};
constexpr float kAllpassTuningR[kNumAllpasses] = {556.0f + 23.0f, 441.0f + 23.0f, 341.0f + 23.0f,
                                                  225.0f + 23.0f};

constexpr float kMuted = 0.0f;
constexpr float kFixedGain = 0.015f;
constexpr float kScaleDamp = 0.4f;
constexpr float kScaleRoom = 0.28f;
constexpr float kOffsetRoom = 0.7f;
constexpr float kFeedbackCap = 0.96f;
constexpr float kFixedDiffuserFeedback = 0.5f;
constexpr float kDenormalThreshold = 1e-20f;

inline float clampUnit(float value) noexcept {
    if (!std::isfinite(value)) {
        return kMuted;
    }
    return std::clamp(value, 0.0f, 1.0f);
}

inline float flushDenormal(float value) noexcept {
    return (value > -kDenormalThreshold && value < kDenormalThreshold) ? kMuted : value;
}

bool sameBits(float a, float b) noexcept {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

} // namespace

void StereoReverb::prepare(double sampleRate) {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    const float scale = static_cast<float>(sampleRate_ / 44100.0);

    for (std::size_t i = 0; i < kCombsPerChannel; ++i) {
        const std::size_t sizeL = static_cast<std::size_t>(kCombTuningL[i] * scale) + 1;
        const std::size_t sizeR = static_cast<std::size_t>(kCombTuningR[i] * scale) + 1;
        combsL_[i].buffer.assign(sizeL, kMuted);
        combsR_[i].buffer.assign(sizeR, kMuted);
        combsL_[i].index = 0;
        combsR_[i].index = 0;
        combsL_[i].filterStore = kMuted;
        combsR_[i].filterStore = kMuted;
    }
    for (std::size_t i = 0; i < kAllpassesPerChannel; ++i) {
        const std::size_t sizeL = static_cast<std::size_t>(kAllpassTuningL[i] * scale) + 1;
        const std::size_t sizeR = static_cast<std::size_t>(kAllpassTuningR[i] * scale) + 1;
        allpassesL_[i].buffer.assign(sizeL, kMuted);
        allpassesR_[i].buffer.assign(sizeR, kMuted);
        allpassesL_[i].index = 0;
        allpassesR_[i].index = 0;
    }

    prepared_ = true;
    coefficientsValid_ = false;
    setParams(params_);
}

void StereoReverb::reset() noexcept {
    for (auto &comb : combsL_) {
        std::fill(comb.buffer.begin(), comb.buffer.end(), kMuted);
        comb.index = 0;
        comb.filterStore = kMuted;
    }
    for (auto &comb : combsR_) {
        std::fill(comb.buffer.begin(), comb.buffer.end(), kMuted);
        comb.index = 0;
        comb.filterStore = kMuted;
    }
    for (auto &allpass : allpassesL_) {
        std::fill(allpass.buffer.begin(), allpass.buffer.end(), kMuted);
        allpass.index = 0;
    }
    for (auto &allpass : allpassesR_) {
        std::fill(allpass.buffer.begin(), allpass.buffer.end(), kMuted);
        allpass.index = 0;
    }
}

void StereoReverb::setParams(const ReverbParams &params) noexcept {
    const float roomSize = clampUnit(params.roomSize);
    const float damping = clampUnit(params.damping);
    const float width = clampUnit(params.width);
    const float returnGain =
        std::isfinite(params.returnGain) ? std::clamp(params.returnGain, 0.0f, 1.5f) : 0.50f;

    if (!coefficientsValid_ || roomSize != params_.roomSize) {
        combFeedback_ = std::min(roomSize * kScaleRoom + kOffsetRoom, kFeedbackCap);
    }
    // Preserve the sign of zero in products involving damping and return gain.
    if (!coefficientsValid_ || !sameBits(damping, params_.damping)) {
        damp1_ = damping * kScaleDamp;
    }
    if (!coefficientsValid_ || width != params_.width ||
        !sameBits(returnGain, params_.returnGain)) {
        // Width cross-blend: width = 0 collapses to mono; width = 1 keeps full stereo.
        wet1_ = returnGain * (width / 2.0f + 0.5f);
        wet2_ = returnGain * (1.0f - width) / 2.0f;
    }
    params_ = {params.enabled, roomSize, damping, width, returnGain};
    coefficientsValid_ = true;
}

void StereoReverb::processChannel(float input, float &outputL, float &outputR) noexcept {
    float outL = kMuted;
    float outR = kMuted;
    const float in = input * kFixedGain;

    for (std::size_t i = 0; i < kCombsPerChannel; ++i) {
        Comb &combL = combsL_[i];
        Comb &combR = combsR_[i];

        const float bufOutL = combL.buffer[combL.index];
        combL.filterStore = bufOutL * (1.0f - damp1_) + combL.filterStore * damp1_;
        combL.filterStore = flushDenormal(combL.filterStore);
        combL.buffer[combL.index] = in + combL.filterStore * combFeedback_;
        if (++combL.index >= combL.buffer.size()) {
            combL.index = 0;
        }
        outL += bufOutL;

        const float bufOutR = combR.buffer[combR.index];
        combR.filterStore = bufOutR * (1.0f - damp1_) + combR.filterStore * damp1_;
        combR.filterStore = flushDenormal(combR.filterStore);
        combR.buffer[combR.index] = in + combR.filterStore * combFeedback_;
        if (++combR.index >= combR.buffer.size()) {
            combR.index = 0;
        }
        outR += bufOutR;
    }

    for (std::size_t i = 0; i < kAllpassesPerChannel; ++i) {
        Allpass &apL = allpassesL_[i];
        Allpass &apR = allpassesR_[i];

        const float bufOutL = apL.buffer[apL.index];
        const float apInL = outL;
        apL.buffer[apL.index] = apInL + bufOutL * kFixedDiffuserFeedback;
        if (++apL.index >= apL.buffer.size()) {
            apL.index = 0;
        }
        outL = bufOutL - apInL;

        const float bufOutR = apR.buffer[apR.index];
        const float apInR = outR;
        apR.buffer[apR.index] = apInR + bufOutR * kFixedDiffuserFeedback;
        if (++apR.index >= apR.buffer.size()) {
            apR.index = 0;
        }
        outR = bufOutR - apInR;
    }

    outputL = flushDenormal(outL);
    outputR = flushDenormal(outR);
}

void StereoReverb::processWetStereoInPlace(float *stereoInterleaved,
                                           std::size_t numFrames) noexcept {
    if (stereoInterleaved == nullptr) {
        return;
    }
    if (!prepared_) {
        std::fill_n(stereoInterleaved, 2 * numFrames, kMuted);
        return;
    }
    if (!params_.enabled) {
        std::fill_n(stereoInterleaved, 2 * numFrames, kMuted);
        return;
    }

    for (std::size_t frame = 0; frame < numFrames; ++frame) {
        const std::size_t idx = 2 * frame;
        const float inL = flushDenormal(stereoInterleaved[idx]);
        const float inR = flushDenormal(stereoInterleaved[idx + 1]);
        const float input = (inL + inR) * 0.5f;

        float wetL = kMuted;
        float wetR = kMuted;
        processChannel(input, wetL, wetR);

        stereoInterleaved[idx] = wetL * wet1_ + wetR * wet2_;
        stereoInterleaved[idx + 1] = wetR * wet1_ + wetL * wet2_;
    }
}

} // namespace dsp
