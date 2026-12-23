#pragma once

#include "dsp/BiquadFilter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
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
    float reductionScale = 1.0f;
    bool operator==(const DynamicBandConfig &) const noexcept = default;
};

class DynamicBiquadEQ final {
  public:
    static constexpr std::size_t kMaxBands = 8;
    static constexpr std::size_t kMaxChannels = 8;

    DynamicBiquadEQ() noexcept;
    explicit DynamicBiquadEQ(std::int32_t sampleRate, std::int32_t maxChannels = 2) noexcept;
    explicit DynamicBiquadEQ(double sampleRate, int maxChannels = 2) noexcept;
    // Callers with their own working buffers can omit the reserved block buffer.
    DynamicBiquadEQ(double sampleRate, int maxChannels, std::size_t scratchFrames) noexcept;
    explicit DynamicBiquadEQ(float sampleRate, int maxChannels = 2) noexcept
        : DynamicBiquadEQ(static_cast<double>(sampleRate), maxChannels) {}
    ~DynamicBiquadEQ() = default;

    DynamicBiquadEQ(const DynamicBiquadEQ &) = delete;
    DynamicBiquadEQ &operator=(const DynamicBiquadEQ &) = delete;
    DynamicBiquadEQ(DynamicBiquadEQ &&) = delete;
    DynamicBiquadEQ &operator=(DynamicBiquadEQ &&) = delete;

    void prepare(std::size_t maxBlockFrames) noexcept;
    template <typename N> void prepare(N maxBlockFrames) noexcept {
        if (maxBlockFrames <= 0) {
            prepare(static_cast<std::size_t>(0));
            return;
        }
        prepare(static_cast<std::size_t>(maxBlockFrames));
    }
    void prepare(double sampleRate, std::size_t maxBlockFrames) noexcept;
    template <typename S, typename N> void prepare(S sampleRate, N maxBlockFrames) noexcept {
        if (maxBlockFrames <= 0) {
            prepare(static_cast<double>(sampleRate), static_cast<std::size_t>(0));
            return;
        }
        prepare(static_cast<double>(sampleRate), static_cast<std::size_t>(maxBlockFrames));
    }
    void prepare() noexcept { prepare(256); }
    void reset() noexcept;

    void setSampleRate(std::int32_t sampleRate) noexcept;
    void setSampleRate(double sampleRate) noexcept;
    void setSampleRate(float sampleRate) noexcept {
        setSampleRate(static_cast<double>(sampleRate));
    }
    template <typename T> void setSampleRate(T sampleRate) noexcept {
        setSampleRate(static_cast<double>(sampleRate));
    }

    void setBands(const std::vector<DynamicBandConfig> &bands) noexcept;
    void setBands(const DynamicBandConfig *bands, std::size_t count) noexcept;
    template <typename N> void setBands(const DynamicBandConfig *bands, N count) noexcept {
        if (count <= 0) {
            setBands(bands, static_cast<std::size_t>(0));
            return;
        }
        setBands(bands, static_cast<std::size_t>(count));
    }
    // Newly active bands start with fresh state. Existing bands keep their runtime
    // state across unchanged configurations and updates to depth or reduction scale.
    void updateBands(const std::vector<DynamicBandConfig> &bands) noexcept;
    void updateBands(const DynamicBandConfig *bands, std::size_t count) noexcept;
    template <typename N> void updateBands(const DynamicBandConfig *bands, N count) noexcept {
        if (count <= 0) {
            updateBands(bands, static_cast<std::size_t>(0));
            return;
        }
        updateBands(bands, static_cast<std::size_t>(count));
    }
    void setBand(std::size_t index, const DynamicBandConfig &band) noexcept;
    template <typename I> void setBand(I index, const DynamicBandConfig &band) noexcept {
        if (index < 0) {
            return;
        }
        setBand(static_cast<std::size_t>(index), band);
    }

    std::size_t numBands() const noexcept { return numBands_; }
    std::size_t allocatedBufferBytes() const noexcept {
        return tempBuffer_.capacity() * sizeof(float);
    }
    const std::array<DynamicBandConfig, kMaxBands> &bands() const noexcept { return bands_; }
    std::int32_t sampleRate() const noexcept { return static_cast<std::int32_t>(sampleRate_); }
    double sampleRateDouble() const noexcept { return sampleRate_; }
    std::int32_t maxChannels() const noexcept { return maxChannels_; }
    std::int32_t getSampleRate() const noexcept { return sampleRate(); }
    std::int32_t getMaxChannels() const noexcept { return maxChannels(); }
    std::size_t getNumBands() const noexcept { return numBands(); }

    // Last applied per-band gain reduction in dB (<= 0 for compression, 0 otherwise).
    float lastBandReductionDb(std::size_t bandIndex) const noexcept;
    float lastBandReductionDb(std::size_t bandIndex, std::size_t channel) const noexcept;
    float lastBandDetectorDb(std::size_t bandIndex, std::size_t channel) const noexcept;

    void process(float **channelBuffers, std::size_t numChannels, std::size_t frames) noexcept;
    template <typename N, typename F>
    void process(float **channelBuffers, N numChannels, F frames) noexcept {
        if (numChannels <= 0 || frames <= 0) {
            return;
        }
        process(channelBuffers, static_cast<std::size_t>(numChannels),
                static_cast<std::size_t>(frames));
    }
    void processStereoInPlace(float *stereoInterleaved, std::size_t frames) noexcept;
    template <typename F> void processStereoInPlace(float *stereoInterleaved, F frames) noexcept {
        if (frames <= 0) {
            return;
        }
        processStereoInPlace(stereoInterleaved, static_cast<std::size_t>(frames));
    }
    void processMonoInPlace(float *mono, std::size_t frames) noexcept;
    template <typename F> void processMonoInPlace(float *mono, F frames) noexcept {
        if (frames <= 0) {
            return;
        }
        processMonoInPlace(mono, static_cast<std::size_t>(frames));
    }

    // Advance detectors and filters without writing audio. A null input means silence.
    void advance(const float *interleaved, std::size_t channels, std::size_t frames) noexcept;

    std::vector<float> getFrequencyResponse(std::size_t numPoints = 512) const noexcept;
    template <typename N> std::vector<float> getFrequencyResponse(N numPoints) const noexcept {
        if (numPoints <= 0) {
            return getFrequencyResponse(static_cast<std::size_t>(0));
        }
        return getFrequencyResponse(static_cast<std::size_t>(numPoints));
    }

  private:
    struct BandRuntime {
        std::array<BiquadFilter, kMaxChannels> detectors{};
        std::array<BiquadFilter, kMaxChannels> eqs{};
        std::array<float, kMaxChannels> envelope{};
        std::array<float, kMaxChannels> lastGainDb{};
        std::array<float, kMaxChannels> coefficientGainDb{};
        std::array<float, kMaxChannels> lastDetectorDb = [] {
            std::array<float, kMaxChannels> levels;
            levels.fill(std::numeric_limits<float>::quiet_NaN());
            return levels;
        }();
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
