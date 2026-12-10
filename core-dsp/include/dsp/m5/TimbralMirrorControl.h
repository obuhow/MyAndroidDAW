#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

enum class BandId { LowShelf, LowerMid, Articulation, Air };

inline constexpr std::array kTimbralBands{BandId::LowShelf, BandId::LowerMid, BandId::Articulation,
                                          BandId::Air};

struct BandGains {
    double lowShelfDb = 0.0;
    double lowerMidDb = 0.0;
    double articulationDb = 0.0;
    double airDb = 0.0;

    constexpr double &operator[](BandId band) noexcept { return this->*member(band); }
    constexpr double operator[](BandId band) const noexcept { return this->*member(band); }
    bool operator==(const BandGains &) const = default;

  private:
    static constexpr double BandGains::*member(BandId band) noexcept {
        switch (band) {
        case BandId::LowShelf:
            return &BandGains::lowShelfDb;
        case BandId::LowerMid:
            return &BandGains::lowerMidDb;
        case BandId::Articulation:
            return &BandGains::articulationDb;
        case BandId::Air:
            return &BandGains::airDb;
        }
        return &BandGains::lowShelfDb;
    }
};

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
    void setRevision(std::uint64_t revision) noexcept;

    // Set falsetto balance and activity (0..1). Computes targets.
    void setControl(double balance, double activity) noexcept;
    void updateTargets(double balance, double activity) noexcept;
    void setTargets(BandGains gains) noexcept;
    void setTargets(double lowShelfDb, double airDb, double lowerMidDb,
                    double articulationDb) noexcept {
        setTargets({.lowShelfDb = lowShelfDb,
                    .lowerMidDb = lowerMidDb,
                    .articulationDb = articulationDb,
                    .airDb = airDb});
    }

    // Advance smoothing by one sample.
    double tick() noexcept;
    // Advance smoothing by N samples.
    void process(std::size_t frames) noexcept;

    BandGains requestedTargets() const noexcept { return requested_; }
    BandGains effectiveTargets() const noexcept { return cfg_.enabled ? requested_ : BandGains{}; }
    BandGains currentGains() const noexcept { return gain_; }
    bool hasRequest() const noexcept { return source_ != Source::None; }
    std::uint64_t revision() const noexcept { return revision_; }

    double targetLowShelfDb() const noexcept { return effectiveTargets().lowShelfDb; }
    double targetAirDb() const noexcept { return effectiveTargets().airDb; }
    double targetLowerMidDb() const noexcept { return effectiveTargets().lowerMidDb; }
    double targetArticulationDb() const noexcept { return effectiveTargets().articulationDb; }

    double currentLowShelfDb() const noexcept { return gain_.lowShelfDb; }
    double currentAirDb() const noexcept { return gain_.airDb; }
    double currentLowerMidDb() const noexcept { return gain_.lowerMidDb; }
    double currentArticulationDb() const noexcept { return gain_.articulationDb; }

    double smoothingCoefficient() const noexcept { return coeff_; }
    bool enabled() const noexcept { return cfg_.enabled; }
    double strength() const noexcept { return cfg_.strength01; }

    // Legacy order: low shelf, air, lower mid, articulation.
    void getCurrentGains(double *out4) const noexcept;
    void getTargetGains(double *out4) const noexcept;

  private:
    friend class TimbralMirror;
    enum class Source { None, Explicit, Features };

    void clearTargets() noexcept;
    void recomputeCoeff() noexcept;
    void clampConfig() noexcept;
    void refreshTargets() noexcept;

    TimbralMirrorControlConfig cfg_{};
    Source source_ = Source::None;
    std::uint64_t revision_ = 0;
    double balance_ = 0.5;
    double activity_ = 0.0;
    double coeff_ = 0.0;
    BandGains explicitGains_{};
    BandGains requested_{};
    BandGains gain_{};
};

} // namespace dsp::m5
