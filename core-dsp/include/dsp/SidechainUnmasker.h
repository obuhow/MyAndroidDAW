#pragma once

#include "dsp/BiquadFilter.h"
#include "dsp/FftAnalyzer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace dsp {

enum class UnmaskingMode { Off = 0, StaticCarve = 1, SidechainDynamic = 2 };

struct StaticCarveBand {
    float frequencyHz = 1000.0f;
    float gainDb = -3.0f;
    float q = 3.0f;
    bool isActive = true;
    bool operator==(const StaticCarveBand &) const noexcept = default;
};

struct SidechainBandConfig {
    float frequencyHz = 1000.0f;
    float q = 2.0f;
    float thresholdDb = -18.0f;
    float ratio = 3.0f;
    float attackMs = 5.0f;
    float releaseMs = 50.0f;
    float maxReductionDb = -6.0f;
    bool isActive = true;
    float reductionScale = 1.0f;
    bool operator==(const SidechainBandConfig &) const noexcept = default;
};

std::vector<StaticCarveBand> buildStaticCarveFromFormants(const FftAnalyzer::ProblemZones &zones,
                                                          float defaultCutDb = -3.0f,
                                                          float defaultQ = 3.0f) noexcept;

std::vector<SidechainBandConfig>
buildSidechainBandsFromFormants(const FftAnalyzer::ProblemZones &zones, float thresholdDb = -18.0f,
                                float ratio = 3.0f, float maxReductionDb = -5.0f) noexcept;

class SidechainUnmasker {
  public:
    static constexpr std::size_t kMaxBands = 6;

    SidechainUnmasker() noexcept = default;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;

    void setMode(UnmaskingMode mode) noexcept;
    UnmaskingMode mode() const noexcept;

    void setStaticBands(const StaticCarveBand *bands, std::size_t count) noexcept;
    void setStaticBands(const std::vector<StaticCarveBand> &bands) noexcept;
    std::size_t staticBandCount() const noexcept;

    void setSidechainBands(const SidechainBandConfig *bands, std::size_t count) noexcept;
    void setSidechainBands(const std::vector<SidechainBandConfig> &bands) noexcept;
    std::size_t sidechainBandCount() const noexcept;

    // Non-destructive counterparts of the setters above: unchanged (clamped)
    // configurations keep their filter/envelope runtime state. The audio callback
    // re-publishes the same preset bands every block, so calling the plain setters
    // there would reset the detector before it can reach a reduction.
    // Static gain-only updates also retain the biquad delay state.
    void updateStaticBands(const StaticCarveBand *bands, std::size_t count) noexcept;
    void updateStaticBands(const std::vector<StaticCarveBand> &bands) noexcept;
    // Newly active sidechain bands start fresh; reduction limit and scale updates
    // preserve the runtime state of existing bands.
    void updateSidechainBands(const SidechainBandConfig *bands, std::size_t count) noexcept;
    void updateSidechainBands(const std::vector<SidechainBandConfig> &bands) noexcept;

    void processStereoInPlace(const float *vocalKeyStereo, float *synthStereoInOut,
                              std::size_t numFrames) noexcept;
    void processMonoInPlace(const float *vocalKeyMono, float *synthMonoInOut,
                            std::size_t numFrames) noexcept;

    float lastBandReductionDb(std::size_t bandIndex) const noexcept;
    float lastBandDetectorDb(std::size_t bandIndex) const noexcept;
    float lastBandAppliedGainDb(std::size_t bandIndex) const noexcept;

  private:
    struct BandRuntime {
        BiquadFilter carveFilter{};
        BiquadFilter sideFilter{};
        float envelope = 0.0f;
        float attackCoeff = 0.0f;
        float releaseCoeff = 0.0f;
        float lastReductionDb = 0.0f;
        float lastDetectorDb = std::numeric_limits<float>::quiet_NaN();
        float lastAppliedDb = 0.0f;
        std::size_t updateCounter = 0;
        bool wasZeroScale = false;
    };

    void clampStatic(StaticCarveBand &band) const noexcept;
    void clampSidechain(SidechainBandConfig &cfg) const noexcept;
    void configureStaticBand(std::size_t index) noexcept;
    void configureSidechainBand(std::size_t index) noexcept;
    template <bool Stereo>
    void processDynamic(const float *vocalKey, float *target, std::size_t numFrames) noexcept;
    float envelopeStep(float env, float level, float attackCoeff,
                       float releaseCoeff) const noexcept;
    float sidechainReductionDb(const SidechainBandConfig &cfg, float levelDb) const noexcept;

    double sampleRate_ = 48000.0;
    UnmaskingMode mode_ = UnmaskingMode::Off;

    std::size_t staticCount_ = 0;
    std::array<StaticCarveBand, kMaxBands> staticBands_{};
    std::array<BandRuntime, kMaxBands> staticRuntime_{};

    std::size_t sideCount_ = 0;
    std::array<SidechainBandConfig, kMaxBands> sideBands_{};
    std::array<BandRuntime, kMaxBands> sideRuntime_{};
};

} // namespace dsp
