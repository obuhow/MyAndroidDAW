#pragma once

#include "dsp/m5/M5Control.h"
#include "dsp/m5/detail/BreathGlueRamp.h"

namespace dsp::m5 {

struct TremoloConfig {
    int sampleRate = 48000;
    bool enabled = false;
    double depth = .35;
    double rateHz = 0;
    int division = 2;
    double stereoPhaseDeg = 90;
    bool vibratoFollow = false;
    double strength = 1;
    bool operator==(const TremoloConfig &) const noexcept = default;
};

class Tremolo {
  public:
    bool prepare(const TremoloConfig &config = {}) noexcept;
    bool setConfig(const TremoloConfig &config) noexcept;
    void reset() noexcept;
    void anchorProjectPhase(std::int64_t sample) noexcept;
    void setEnabled(bool enabled) noexcept;
    void setRevision(std::uint64_t revision) noexcept;
    void updateContext(const ModulationFrame &frame) noexcept;
    void process(const float *inL, const float *inR, float *outL, float *outR,
                 std::size_t frames) noexcept;
    static constexpr int latencySamples() noexcept { return 0; }
    double effectiveRateHz() const noexcept { return rateValid_ ? rate_.target : 0; }
    double currentRateHz() const noexcept { return rate_.value; }
    bool rateClamped() const noexcept { return rateClamped_; }
    double phase() const noexcept { return phase_; }
    double depth() const noexcept { return depth_.value; }

  private:
    void refreshTargets() noexcept;
    TremoloConfig config_{};
    ModulationFrame frame_{};
    std::array<double, 4097> sine_{};
    std::array<double, 1025> gains_{};
    detail::BreathGlueRamp rate_, depth_, stereo_;
    std::uint64_t revision_ = 0;
    double phase_ = 0, invRate_ = 0;
    int rampSamples_ = 0;
    bool rateValid_ = false, rateClamped_ = false;
};

} // namespace dsp::m5
