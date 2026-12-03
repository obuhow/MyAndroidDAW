#pragma once

#include <cstddef>

namespace dsp {

// Master peak limiter parameters. The default instance is disabled, so
// existing mixdown callers keep their behaviour (Spec 007).
struct MasterLimiterParams {
    bool enabled = false;
    float ceilingDb = -0.3f; // clamp [-6.0f, 0.0f]
    float releaseMs = 80.0f; // clamp [10.0f, 500.0f]
};

inline bool operator==(const MasterLimiterParams &a, const MasterLimiterParams &b) noexcept {
    return a.enabled == b.enabled && a.ceilingDb == b.ceilingDb && a.releaseMs == b.releaseMs;
}

inline bool operator!=(const MasterLimiterParams &a, const MasterLimiterParams &b) noexcept {
    return !(a == b);
}

// Zero-latency stereo-linked master peak limiter (Spec 007). The detector uses
// max(|L|, |R|), the attack is instantaneous when the peak exceeds the ceiling
// and the release is a smooth one-pole exponential. The same gain is applied to
// both channels so the stereo image is preserved, followed by a final hard
// clamp to the ceiling. All processing methods are strictly real-time safe: no
// allocations, no locks, no I/O, no exceptions.
class MasterLimiter final {
  public:
    MasterLimiter() noexcept = default;
    ~MasterLimiter() = default;

    MasterLimiter(const MasterLimiter &) = delete;
    MasterLimiter &operator=(const MasterLimiter &) = delete;
    MasterLimiter(MasterLimiter &&) = delete;
    MasterLimiter &operator=(MasterLimiter &&) = delete;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParams(const MasterLimiterParams &params) noexcept;

    const MasterLimiterParams &params() const noexcept;

    // Bit-exact passthrough when the limiter is disabled.
    void processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept;

    // Maximum attenuation applied in the last processed block, in dB (<= 0.0f,
    // 0.0f when nothing was limited). Used for the GR meter in the mixer UI.
    float lastGainReductionDb() const noexcept;

  private:
    void updateReleaseCoefficient() noexcept;

    MasterLimiterParams params_{};
    double sampleRate_ = 48000.0;
    double ceilingLinear_ = 0.96605f;
    double releaseCoefficient_ = 0.0;
    double currentGain_ = 1.0;
    float lastGainReductionDb_ = 0.0f;
};

} // namespace dsp
