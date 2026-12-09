#pragma once

#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

struct TimbralMirrorControlConfig {
    bool enabled = true;
    double strength01 = 1.0;
    double lowShelfMaxDb = 3.0;
    double airMaxDb = 2.5;
    double lowerMidMaxCutDb = 3.5;
    double articulationMaxDb = 2.0;
    double smoothingMs = 15.0;
    double sampleRate = 48000.0;
};

class TimbralMirrorControl {
  public:
    TimbralMirrorControl();
    explicit TimbralMirrorControl(double sampleRate);
    explicit TimbralMirrorControl(const TimbralMirrorControlConfig &cfg);

    void prepare(double sampleRate, std::size_t maxBlockFrames = 0) noexcept;
    void reset() noexcept;
    void setConfig(const TimbralMirrorControlConfig &cfg) noexcept;

    void setEnabled(bool enabled) noexcept;
    void setStrength(double strength) noexcept;

    // Set falsetto balance and activity (0..1). Computes targets.
    void setControl(double balance, double activity) noexcept;
    void updateTargets(double balance, double activity) noexcept;
    void setTargets(double lowShelfDb, double airDb, double lowerMidDb,
                    double articulationDb) noexcept;

    // Advance smoothing by one sample.
    double tick() noexcept;
    // Advance smoothing by N samples.
    void process(std::size_t frames) noexcept;

    double targetLowShelfDb() const noexcept { return target_[0]; }
    double targetAirDb() const noexcept { return target_[1]; }
    double targetLowerMidDb() const noexcept { return target_[2]; }
    double targetArticulationDb() const noexcept { return target_[3]; }

    double currentLowShelfDb() const noexcept { return gain_[0]; }
    double currentAirDb() const noexcept { return gain_[1]; }
    double currentLowerMidDb() const noexcept { return gain_[2]; }
    double currentArticulationDb() const noexcept { return gain_[3]; }

    double smoothingCoefficient() const noexcept { return coeff_; }
    bool enabled() const noexcept { return enabled_; }
    double strength() const noexcept { return strength_; }

    // Access raw arrays.
    void getCurrentGains(double *out4) const noexcept;
    void getTargetGains(double *out4) const noexcept;

  private:
    void recomputeCoeff() noexcept;
    void clampConfig() noexcept;
    void snap() noexcept;

    TimbralMirrorControlConfig cfg_{};
    bool enabled_ = true;
    double strength_ = 1.0;
    double coeff_ = 0.0;
    double target_[4] = {0, 0, 0, 0};
    double gain_[4] = {0, 0, 0, 0};
};

} // namespace dsp::m5
