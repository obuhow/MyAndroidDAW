#pragma once

#include "dsp/m5/PolyphaseOversampler.h"
#include "dsp/m5/detail/BreathGlueRamp.h"

#include <cstddef>

namespace dsp::m5 {

class GlueDcBlocker {
  public:
    bool prepare(int sampleRate) noexcept;
    void reset() noexcept { input_ = output_ = 0; }
    double tick(double input) noexcept;
    std::array<double, 2> state() const noexcept { return {input_, output_}; }

  private:
    double pole_ = 0, gain_ = 0, input_ = 0, output_ = 0;
};

struct GlueConfig {
    int sampleRate = 48000;
    bool enabled = false; // Stopped topology, also the initial active state.
    double driveDb = 6;
    double bias = .08;
    double mix = 1;
    int oversampling = 2;
    bool operator==(const GlueConfig &) const noexcept = default;
};

class Glue {
  public:
    bool prepare(const GlueConfig &config = {}) noexcept;
    bool setConfig(const GlueConfig &config) noexcept;
    void setBypassed(bool bypassed) noexcept;
    void reset() noexcept;
    void process(const float *inL, const float *inR, float *outL, float *outR,
                 std::size_t frames) noexcept;
    // The bare curve at current drive and bias; independent of the DSP history.
    double transfer(float x) const noexcept;
    static double protect(double x) noexcept;
    int latencySamples() const noexcept { return latency_; }
    double mix() const noexcept { return mix_.value; }
    std::array<double, 2> dcState(int channel) const noexcept { return dc_[channel].state(); }

  private:
    double tanhLookup(double u) const noexcept;
    double shape(double input, double drive, double bias, double offset,
                 double scale) const noexcept;
    void refreshTargets() noexcept;
    GlueConfig config_{};
    std::array<double, 8193> tanh_{};
    std::array<double, 2049> driveTable_{};
    std::array<PolyphaseOversampler, 2> oversamplers_{};
    std::array<GlueDcBlocker, 2> dc_{};
    std::array<std::array<float, PolyphaseOversampler::latencySamples()>, 2> dry_{};
    detail::BreathGlueRamp drive_, bias_, mix_;
    int latency_ = 0, cursor_ = 0, rampSamples_ = 0;
    bool bypassed_ = false;
};

} // namespace dsp::m5
