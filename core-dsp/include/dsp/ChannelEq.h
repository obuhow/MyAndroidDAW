#pragma once

#include "dsp/BiquadFilter.h"

#include <cmath>
#include <cstddef>

namespace dsp {

// Per-channel parametric EQ parameters. The default instance is a complete
// bypass (Spec 007), so existing mixdown callers keep their behaviour.
struct ChannelEqParams {
    bool enabled = false;
    bool hpfEnabled = false;
    float hpfFreqHz = 80.0f;   // clamp [20.0f, 300.0f], Q = 0.7071
    float lowGainDb = 0.0f;    // Low Shelf @ 120 Hz, clamp [-12.0f, +12.0f]
    float midGainDb = 0.0f;    // Peaking @ midFreqHz, Q = 1.0, clamp [-12.0f, +12.0f]
    float midFreqHz = 1000.0f; // clamp [250.0f, 6000.0f]
    float highGainDb = 0.0f;   // High Shelf @ 8000 Hz, clamp [-12.0f, +12.0f]
};

inline bool operator==(const ChannelEqParams &a, const ChannelEqParams &b) noexcept {
    return a.enabled == b.enabled && a.hpfEnabled == b.hpfEnabled && a.hpfFreqHz == b.hpfFreqHz &&
           a.lowGainDb == b.lowGainDb && a.midGainDb == b.midGainDb && a.midFreqHz == b.midFreqHz &&
           a.highGainDb == b.highGainDb;
}

inline bool operator!=(const ChannelEqParams &a, const ChannelEqParams &b) noexcept {
    return !(a == b);
}

// Channel EQ (Spec 007): a fixed cascade of four biquad sections,
// HPF -> Low Shelf -> Mid Peak -> High Shelf, with independent left/right
// states plus a mono path. All processing methods are strictly real-time
// safe: no allocations, no locks, no I/O, no exceptions. Coefficients are
// recomputed only for affected sections. Scalar edits during playback are
// smoothed once per frame in Hz/dB before designing the biquad.
class ChannelEq final {
  public:
    ChannelEq() noexcept = default;
    ~ChannelEq() = default;

    ChannelEq(const ChannelEq &) = delete;
    ChannelEq &operator=(const ChannelEq &) = delete;
    ChannelEq(ChannelEq &&) = delete;
    ChannelEq &operator=(ChannelEq &&) = delete;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParams(const ChannelEqParams &params) noexcept;

    const ChannelEqParams &params() const noexcept;

    // Bit-exact passthrough when the EQ is disabled.
    void processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept;

    // Mono path for mono tracks: process before the mixer pans the signal, so
    // the panorama is never distorted by the EQ.
    void processMonoInPlace(float *mono, std::size_t numFrames) noexcept;

    // Total magnitude response of the active bands in dB (0.0f when the EQ is
    // disabled). Used to draw the EQ curve in the mixer UI (Spec 008).
    float magnitudeDbAt(double freqHz) const noexcept;

  private:
    struct Band {
        BiquadFilter filter;
        double freqHz = 0.0;
        double gainDb = 0.0;
        bool active = false;
    };

    bool updateBand(Band &band, BiquadType type, double freqHz, double q, double gainDb,
                    bool enabled, bool immediate) noexcept;
    void updateCoefficients(bool immediate) noexcept;
    template <std::size_t Channels>
    void processInPlace(float *samples, std::size_t numFrames) noexcept;

    ChannelEqParams params_{};
    double sampleRate_ = 48000.0;
    double smoothingStep_ = -std::expm1(-1.0 / 480.0);
    bool coefficientsDirty_ = true;
    bool hasProcessed_ = false;
    bool transitioning_ = false;

    Band hpf_;
    Band lowShelf_;
    Band midPeak_;
    Band highShelf_;
};

} // namespace dsp
