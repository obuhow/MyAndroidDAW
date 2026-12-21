#pragma once

#include "dsp/m5/detail/BreathGlueRamp.h"

#include <array>
#include <cstddef>

namespace dsp::m5 {

struct MicroDetuneConfig {
    int sampleRate = 48000;
    bool enabled = false; // Stopped topology, also the initial active state.
    double amplitudeMs = .10;
    double rateHz = .5;
    double stereoPhaseDeg = 90;
    bool operator==(const MicroDetuneConfig &) const noexcept = default;
};

class MicroDetune {
  public:
    static constexpr int bufferCapacity = 32;
    bool prepare(const MicroDetuneConfig &config = {}) noexcept;
    bool setConfig(const MicroDetuneConfig &config) noexcept;
    void setBypassed(bool bypassed) noexcept;
    void reset() noexcept;
    void process(const float *inL, const float *inR, float *outL, float *outR,
                 std::size_t frames) noexcept;
    int latencySamples() const noexcept { return center_; }
    double minimumDelaySamples() const noexcept { return center_ - range_; }
    double maximumDelaySamples() const noexcept { return center_ + range_; }
    std::array<double, 2> delays() const noexcept { return delays_; }
    double phase() const noexcept { return phase_; }

  private:
    void refreshTargets() noexcept;
    float render(int channel, double desired) noexcept;
    MicroDetuneConfig config_{};
    std::array<double, 4097> sine_{};
    std::array<std::array<float, bufferCapacity>, 2> ring_{};
    std::array<double, 2> delays_{};
    detail::BreathGlueRamp amplitude_, rate_, stereo_;
    double range_ = 0, phase_ = 0, slew_ = 0, stationaryScale_ = 0;
    unsigned cursor_ = 0;
    int center_ = 0, rampSamples_ = 0;
    bool bypassed_ = false;
};

} // namespace dsp::m5
