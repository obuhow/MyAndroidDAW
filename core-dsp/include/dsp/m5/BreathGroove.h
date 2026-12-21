#pragma once

#include "dsp/m5/M5Control.h"
#include "dsp/m5/detail/BreathGlueRamp.h"

namespace dsp::m5 {

struct BreathGrooveConfig {
    int sampleRate = 48000;
    bool enabled = false;
    double attackMs = 15;
    double releaseMs = 180;
    double maxDuckDb = 2.5;
    double filterMinHz = 800;
    double filterMaxHz = 12000;
    double filterDepth = .35;
    bool bellowsPolarity = false;
    double strength = 1;
    bool operator==(const BreathGrooveConfig &) const noexcept = default;
};

class BreathGroove {
  public:
    bool prepare(const BreathGrooveConfig &config = {}) noexcept;
    bool setConfig(const BreathGrooveConfig &config) noexcept;
    void reset() noexcept;
    void setEnabled(bool enabled) noexcept;
    void setRevision(std::uint64_t revision) noexcept;
    // Caller applies this event before processing its effective project sample.
    void updateContext(const ModulationFrame &frame) noexcept;
    void process(const float *inL, const float *inR, float *outL, float *outR,
                 std::size_t frames) noexcept;
    static constexpr int latencySamples() noexcept { return 0; }
    double envelope() const noexcept { return envelope_; }
    double gainDb() const noexcept { return -duckDb_; }
    double filterMix() const noexcept { return filterMix_; }
    double cutoffHz() const noexcept { return cutoff_; }
    double bypassMix() const noexcept { return enabled_.value; }
    std::array<std::array<double, 2>, 2> filterState() const noexcept { return state_; }

  private:
    void updateCoefficients() noexcept;
    BreathGrooveConfig config_{};
    std::array<double, 1025> poles_{};
    std::array<double, 257> attacks_{}, releases_{};
    std::array<double, 1025> gains_{};
    std::array<std::array<double, 2>, 2> state_{};
    detail::BreathGlueRamp enabled_, gate_, bellows_, duck_, depth_, minHz_, maxHz_;
    std::uint64_t revision_ = 0;
    int rampSamples_ = 0;
    double attack_ = 0, release_ = 0, envelope_ = 0, target_ = 0;
    double duckDb_ = 0, filterMix_ = 0, cutoff_ = 12000, poleScale_ = 0;
};

} // namespace dsp::m5
