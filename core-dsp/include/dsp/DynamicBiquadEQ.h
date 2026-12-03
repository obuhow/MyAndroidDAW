#pragma once

#include "dsp/BiquadFilter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp {

struct DynamicBandConfig {
    float frequencyHz = 1000.0f;
    float q = 1.0f;
    float thresholdDb = -20.0f;
    float ratio = 2.0f;
    float attackMs = 10.0f;
    float releaseMs = 100.0f;
    float depthDb = -6.0f;
    bool isActive = true;
};

class DynamicBiquadEQ final {
  public:
    static constexpr std::size_t kMaxBands = 8;
    static constexpr std::size_t kMaxChannels = 8;

    DynamicBiquadEQ() noexcept;
    explicit DynamicBiquadEQ(std::int32_t sampleRate, std::int32_t maxChannels = 2) noexcept;
    explicit DynamicBiquadEQ(double sampleRate, int maxChannels = 2) noexcept;
    ~DynamicBiquadEQ() = default;

    DynamicBiquadEQ(const DynamicBiquadEQ &) = delete;
    DynamicBiquadEQ &operator=(const DynamicBiquadEQ &) = delete;
    DynamicBiquadEQ(DynamicBiquadEQ &&) = delete;
    DynamicBiquadEQ &operator=(DynamicBiquadEQ &&) = delete;

    void prepare(std::int32_t maxBlockFrames) noexcept;
    void prepare(std::int32_t sampleRate, std::int32_t maxBlockFrames) noexcept;
    void prepare(double sampleRate, std::int32_t maxBlockFrames) noexcept;
    void reset() noexcept;

    void setSampleRate(std::int32_t sampleRate) noexcept;
    void setSampleRate(double sampleRate) noexcept;

    void setBands(const std::vector<DynamicBandConfig> &bands) noexcept;
    void setBands(const DynamicBandConfig *bands, std::size_t count) noexcept;
    void setBand(std::size_t index, const DynamicBandConfig &band) noexcept;

    std::size_t numBands() const noexcept { return numBands_; }
    const std::array<DynamicBandConfig, kMaxBands> &bands() const noexcept { return bands_; }
    std::int32_t sampleRate() const noexcept { return static_cast<std::int32_t>(sampleRate_); }
    std::int32_t maxChannels() const noexcept { return maxChannels_; }

    void process(float **channelBuffers, std::int32_t numChannels, std::int32_t frames) noexcept;
    void process(float **channelBuffers, std::int32_t numChannels, std::size_t frames) noexcept;
    void processStereoInPlace(float *stereoInterleaved, std::size_t frames) noexcept;
    void processStereoInPlace(float *stereoInterleaved, std::int32_t frames) noexcept;
    void processMonoInPlace(float *mono, std::size_t frames) noexcept;
    void processMonoInPlace(float *mono, std::int32_t frames) noexcept;

    std::vector<float> getFrequencyResponse(std::int32_t numPoints = 512) const noexcept;

  private:
    struct BandRuntime {
        std::array<BiquadFilter, kMaxChannels> detectors{};
        std::array<BiquadFilter, kMaxChannels> eqs{};
        std::array<float, kMaxChannels> envelope{};
        float attackCoeff = 0.0f;
        float releaseCoeff = 0.0f;
    };

    void clampConfig(DynamicBandConfig &cfg) const noexcept;
    void configureBand(std::size_t index) noexcept;
    float processSample(std::int32_t channel, float sample) noexcept;

    double sampleRate_ = 48000.0;
    std::int32_t maxChannels_ = 2;
    std::size_t numBands_ = 0;
    std::array<DynamicBandConfig, kMaxBands> bands_{};
    std::array<BandRuntime, kMaxBands> runtime_{};
    std::vector<float> tempBuffer_;
};

} // namespace dsp
