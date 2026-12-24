#pragma once

#include "dsp/m5/TimbralMirrorControl.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

struct TimbralMirrorConfig {
    double sampleRate = 48000.0;
    bool enabled = true;

    // Legacy names. A non-default canonical name below takes precedence.
    double deepLowHz = 100.0;
    double deepLowMaxDb = 3.0;
    double airHz = 7500.0;
    double airMaxDb = 2.5;
    double lowerMidHz = 320.0;
    double lowerMidMaxCutDb = 3.5;
    double lowerMidQ = 0.9;
    double articulationHz = 2200.0;
    double articulationMaxDb = 2.0;
    double articulationQ = 0.9;
    double smoothingMs = 15.0;
    // Canonical names.
    double lowShelfFreqHz = 100.0;
    double lowShelfMaxDb = 3.0;
    double airFreqHz = 7500.0;
    double lowerMidFreqHz = 320.0;
    double articulationFreqHz = 2200.0;

    double bypassCrossfadeMs = 20.0;
    std::size_t maxBlockFrames = 4096;
    double strength01 = 1.0;

    bool operator==(const TimbralMirrorConfig &) const noexcept = default;
};

struct TimbralFeatures {
    // Prepared upstream (e.g. by RegisterEstimator); no feature extraction here.
    double balance = 0.5;
    double activity = 0.0;
    bool enabled = true;
    std::uint64_t revision = 0;
};

class TimbralMirror {
  public:
    TimbralMirror();
    explicit TimbralMirror(double sampleRate);
    explicit TimbralMirror(const TimbralMirrorConfig &cfg);

    void prepare(std::size_t maxBlockFrames);
    void prepare(double sampleRate, std::size_t maxBlockFrames);
    // Clears histories and requested targets. Use at a safe transport boundary.
    void reset() noexcept;
    // Non-RT: validates parameters and rebuilds the tables.
    void setConfig(const TimbralMirrorConfig &cfg);

    void setEnabled(bool enabled) noexcept;
    // Withdraw cached targets when the source changes. Versioned input must match.
    void setRevision(std::uint64_t revision) noexcept;
    void setGains(BandGains gains) noexcept;
    void setGains(double lowShelfDb, double airDb, double lowerMidDb,
                  double articulationDb) noexcept;
    void setTargets(double lowShelfDb, double airDb, double lowerMidDb,
                    double articulationDb) noexcept {
        setGains(lowShelfDb, airDb, lowerMidDb, articulationDb);
    }

    void process(float *left, float *right, std::size_t frames) noexcept;
    // Consumes unsmoothed effective targets; the caller's tick() is irrelevant.
    void process(float *left, float *right, std::size_t frames,
                 const TimbralMirrorControl &control) noexcept;
    void process(float *left, float *right, std::size_t frames,
                 const TimbralFeatures &features) noexcept;
    void processStereoInPlace(float *interleaved, std::size_t frames) noexcept;
    void processStereoInPlace(float *interleaved, std::size_t frames,
                              const TimbralMirrorControl &control) noexcept;
    void process(float **channels, std::size_t numChannels, std::size_t frames) noexcept;

    double currentLowShelfDb() const noexcept;
    double currentAirDb() const noexcept;
    double currentLowerMidDb() const noexcept;
    double currentArticulationDb() const noexcept;
    BandGains currentGains() const noexcept { return control_.currentGains(); }
    BandGains requestedTargets() const noexcept { return control_.requestedTargets(); }
    bool hasRequest() const noexcept { return control_.hasRequest(); }
    double wetMix() const noexcept;

    std::size_t latencySamples() const noexcept { return 0; }

    struct Coeffs {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };
    Coeffs coeffsAt(BandId band, double gainDb) const noexcept;

  private:
    friend struct TimbralMirrorTestAccess;
    struct History {
        double x1 = 0.0, x2 = 0.0, delta1 = 0.0, delta2 = 0.0;
        double filter(double x, const Coeffs &coeffs) noexcept;
    };
    struct BandState {
        History left;
        History right;
    };

    void rebuildTables(const TimbralMirrorConfig &cfg) noexcept;
    void rebuildCoeffsForBand(BandId band, double freq, double q) noexcept;
    void importControl(const TimbralMirrorControl &control) noexcept;
    void withdrawTargets() noexcept;
    void render(float *left, float *right, std::size_t frames, std::size_t stride) noexcept;
    void processSample(float &left, float &right) noexcept;

    TimbralMirrorConfig cfg_{};
    TimbralMirrorControl control_;
    bool withdrawn_ = false;
    std::size_t wetPosition_ = 0;
    std::size_t crossfadeSamples_ = 1;

    // tables: [band][entry]
    static constexpr int kTableSize = 161;
    std::array<std::array<Coeffs, kTableSize>, kTimbralBands.size()> tables_{};
    std::array<BandState, kTimbralBands.size()> bands_{};
};

} // namespace dsp::m5
