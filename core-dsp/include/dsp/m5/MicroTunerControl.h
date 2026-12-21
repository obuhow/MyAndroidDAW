#pragma once

#include "dsp/m5/M5Control.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace dsp::m5 {

struct MicroTunerControlConfig {
    std::int32_t sampleRate = 48000;
    std::int32_t hopSize = 512;
    double confidenceThreshold = 0.7;
    double minFreqHz = 55.0;
    double maxFreqHz = 1760.0;
    double follow = 1.0;
    struct AuthoredCommand {
        double slewCentsPerSec = 40.0;
        double fusionCents = 0.0;
        double maxShiftCents = 50.0;
    };
    std::optional<AuthoredCommand> authored{};
};

class MicroTunerControl {
  public:
    explicit MicroTunerControl(const MicroTunerControlConfig &cfg = {}) noexcept;

    void reset() noexcept;
    void setConfig(const MicroTunerControlConfig &cfg) noexcept;

    // Control-rate update. effectiveSample is the exact effective sample timestamp
    // of the T1 ModulationFrame.
    void update(const ModulationFrame &frame) noexcept;
    void update(const ModulationFrame &frame, std::int64_t effectiveSample,
                double justIntonationCents = 0.0) noexcept;

    // Audio-rate smoothing tick. Advances the 20 ms one-pole smoother by one
    // sample and returns the current smoothed tuning command in cents.
    double tick() noexcept;
    void tickBlock(std::size_t frames, double *outCents) noexcept;

    double targetCents() const noexcept { return targetCents_; } // control target
    double filteredResidual() const noexcept { return filteredResidual_; }
    double commandCents() const noexcept { return commandCents_; } // smoothed
    double pitchRatio() const noexcept;

    bool acquired() const noexcept { return acquired_; }
    bool validPitch() const noexcept { return lastValid_; }

  private:
    void configureFilter() noexcept;
    double computeResidual(const ModulationFrame &frame) const noexcept;
    bool pitchValid(const ModulationFrame &frame) const noexcept;
    void pushHistory(double r) noexcept;
    double medianHistory() const noexcept;
    void initFilter(double value) noexcept;
    double authoredTarget() const noexcept;

    MicroTunerControlConfig cfg_{};
    double Fc_ = 93.75;

    // Unwrapping state.
    bool hasPrevUnwrapped_ = false;
    double prevUnwrapped_ = 0.0;
    bool lastValid_ = false;
    std::int32_t prevMidiNote_ = -1;
    bool hasPrevMidi_ = false;

    // Acquisition.
    std::int32_t consecutiveValid_ = 0;
    bool acquired_ = false;

    // History (fixed 15).
    static constexpr std::size_t kHistSize = 15;
    std::array<double, kHistSize> hist_{};
    std::size_t histCount_ = 0;
    std::size_t histPos_ = 0;

    // Butterworth state.
    double b0_ = 0, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
    double x1_ = 0, x2_ = 0, y1_ = 0, y2_ = 0;
    bool filterInit_ = false;

    // Filtered residual.
    double filteredResidual_ = 0.0;
    double slewedResidual_ = 0.0;
    double justIntonationCents_ = 0.0;
    double fusionCents_ = 0.0;
    double fusionStep_ = 0.0;
    std::int32_t fusionSamplesLeft_ = 0;

    // Control target.
    double targetCents_ = 0.0;

    // Invalid handling.
    bool invalidActive_ = false;
    std::int64_t invalidStartSample_ = 0;
    double holdTarget_ = 0.0;
    bool hasHoldTarget_ = false;

    // Audio smoothing.
    double commandCents_ = 0.0;
    double smoothCoeff_ = 0.0;
};

} // namespace dsp::m5
