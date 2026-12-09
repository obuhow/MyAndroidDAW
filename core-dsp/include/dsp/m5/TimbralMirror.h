#pragma once

#include "dsp/m5/TimbralMirrorControl.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

struct TimbralMirrorConfig {
    double sampleRate = 48000.0;
    bool enabled = true;

    // Preliminary names.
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
    int coefficientUpdateInterval = 32;

    // T3 names.
    double lowShelfFreqHz = 100.0;
    double lowShelfMaxDb = 3.0;
    double airFreqHz = 7500.0;
    double lowerMidFreqHz = 320.0;
    double articulationFreqHz = 2200.0;

    double bypassCrossfadeMs = 20.0;
    std::size_t maxBlockFrames = 4096;
    double strength01 = 1.0;
};

struct TimbralFeatures {
    double balance = 0.5;
    double activity = 0.0;
    bool enabled = true;
};

class TimbralMirror {
  public:
    TimbralMirror();
    explicit TimbralMirror(double sampleRate);
    explicit TimbralMirror(const TimbralMirrorConfig &cfg);

    void prepare(std::size_t maxBlockFrames);
    void prepare(double sampleRate, std::size_t maxBlockFrames);
    void reset() noexcept;
    void setConfig(const TimbralMirrorConfig &cfg);

    void setEnabled(bool enabled) noexcept;
    void setGains(double lowShelfDb, double airDb, double lowerMidDb,
                  double articulationDb) noexcept;
    void setTargets(double lowShelfDb, double airDb, double lowerMidDb,
                    double articulationDb) noexcept {
        setGains(lowShelfDb, airDb, lowerMidDb, articulationDb);
    }

    void process(float *left, float *right, std::size_t frames) noexcept;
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

    std::size_t latencySamples() const noexcept { return 0; }

  private:
    struct Coeffs {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };
    struct BandState {
        double z1L = 0.0, z2L = 0.0, z1R = 0.0, z2R = 0.0;
    };

    void rebuildTables() noexcept;
    void rebuildCoeffsForBand(int band, double freq, double q, bool shelf, bool high) noexcept;
    Coeffs coeffsAt(int band, double gainDb) const noexcept;
    void processSample(double &xL, double &xR, const Coeffs &c0, const Coeffs &c1, const Coeffs &c2,
                       const Coeffs &c3) noexcept;

    TimbralMirrorConfig cfg_{};
    TimbralMirrorControl internalControl_;
    bool enabled_ = true;
    double bypassBlend_ = 1.0; // 1 = enabled/wet
    double bypassTarget_ = 1.0;
    double bypassCoeff_ = 0.0;

    // smoothed gains (dB) used for coeff selection
    double gain_[4] = {0, 0, 0, 0};
    double target_[4] = {0, 0, 0, 0};
    double smoothCoeff_ = 0.0;

    // tables: [band][entry]
    static constexpr int kTableSize = 161;
    std::array<std::array<Coeffs, kTableSize>, 4> tables_{};
    BandState bands_[4]{};
    bool tablesReady_ = false;

    // band frequencies
    double freq_[4] = {100.0, 320.0, 2200.0, 7500.0};
    double q_[4] = {0.0, 0.9, 0.9, 0.0}; // shelf uses S=1
    bool isShelf_[4] = {true, false, false, true};
    bool isHighShelf_[4] = {false, false, false, true};

    std::size_t maxBlock_ = 4096;
};

} // namespace dsp::m5
