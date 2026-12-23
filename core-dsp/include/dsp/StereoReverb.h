#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace dsp {

// Spec 009: parameters of the master stereo reverb return. The defaults
// describe a disabled reverb, so legacy projects sound unchanged.
struct ReverbParams {
    bool enabled = false;
    float roomSize = 0.55f;   // 0..1
    float damping = 0.45f;    // 0..1
    float width = 1.0f;       // 0..1 (stereo image)
    float returnGain = 0.50f; // 0..1.5 (master return level)

    bool operator==(const ReverbParams &) const = default;
};

// Spec 009: stereo algorithmic reverb (Freeverb topology: 8 comb filters and
// 4 allpass filters per channel with a stereo spread). 100 % wet: the caller
// feeds the post-fader send bus and mixes the processed output into the dry
// mix itself. All delay buffers are allocated once in prepare(), before the
// audio stream starts; processWetStereoInPlace() performs no allocation and
// is real-time safe.
class StereoReverb final {
  public:
    static constexpr std::size_t kCombsPerChannel = 8;
    static constexpr std::size_t kAllpassesPerChannel = 4;

    StereoReverb() = default;
    ~StereoReverb() = default;

    StereoReverb(const StereoReverb &) = delete;
    StereoReverb &operator=(const StereoReverb &) = delete;
    StereoReverb(StereoReverb &&) = delete;
    StereoReverb &operator=(StereoReverb &&) = delete;

    // Allocates the delay buffers for the given sample rate. Must be called
    // before the first process call and whenever the sample rate changes.
    void prepare(double sampleRate);
    static std::size_t delayStorageSamples(double sampleRate) noexcept;
    // The caller keeps the returned-size storage alive until the next prepare.
    void prepare(double sampleRate, std::span<float> delayStorage) noexcept;

    // Clears the filter state (stop / rewind / seek / project switch).
    void reset() noexcept;

    void setParams(const ReverbParams &params) noexcept;
    ReverbParams params() const noexcept { return params_; }

    // Processes numFrames of a stereo-interleaved buffer, 100 % wet. When the
    // reverb is disabled the buffer is zeroed, so the caller can always add
    // the buffer content into the dry mix unconditionally.
    void processWetStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept;

  private:
    struct Comb {
        std::span<float> buffer;
        std::size_t index = 0;
        float filterStore = 0.0f;
    };

    struct Allpass {
        std::span<float> buffer;
        std::size_t index = 0;
    };

    void processChannel(float input, float &outputL, float &outputR) noexcept;

    ReverbParams params_{};
    std::vector<float> delayStorage_;

    Comb combsL_[kCombsPerChannel];
    Comb combsR_[kCombsPerChannel];
    Allpass allpassesL_[kAllpassesPerChannel];
    Allpass allpassesR_[kAllpassesPerChannel];

    float combFeedback_ = 0.0f;
    float damp1_ = 0.0f;
    float wet1_ = 0.5f;
    float wet2_ = 0.5f;
    bool coefficientsValid_ = false;
    bool prepared_ = false;
};

} // namespace dsp
