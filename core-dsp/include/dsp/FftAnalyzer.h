#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace dsp {

// Iterative Radix-2 Cooley-Tukey FFT with windowing and LTAS accumulation.
// Offline/worker-thread only: methods may allocate only in constructors/prepare,
// never in the hot processing loop beyond the preallocated buffers.
class FftAnalyzer {
  public:
    enum class WindowType { Hann, BlackmanHarris };

    struct Config {
        std::int32_t fftSize = 4096; // power of two: 2048 or 4096
        std::int32_t hopSize = 1024; // 75% overlap by default
        WindowType window = WindowType::Hann;
        std::int32_t sampleRate = 48000;
    };

    FftAnalyzer() noexcept;
    explicit FftAnalyzer(const Config &cfg) noexcept;
    explicit FftAnalyzer(std::int32_t fftSize, std::int32_t sampleRate = 48000,
                         WindowType window = WindowType::Hann, std::int32_t hopSize = 0) noexcept;
    ~FftAnalyzer() = default;

    FftAnalyzer(const FftAnalyzer &) = delete;
    FftAnalyzer &operator=(const FftAnalyzer &) = delete;
    FftAnalyzer(FftAnalyzer &&) = delete;
    FftAnalyzer &operator=(FftAnalyzer &&) = delete;

    void configure(const Config &cfg) noexcept;
    void setConfig(const Config &cfg) noexcept { configure(cfg); }

    const Config &config() const noexcept { return cfg_; }

    std::size_t fftSize() const noexcept { return static_cast<std::size_t>(cfg_.fftSize); }
    std::size_t numBins() const noexcept { return static_cast<std::size_t>(cfg_.fftSize) / 2 + 1; }
    std::int32_t sampleRate() const noexcept { return cfg_.sampleRate; }
    double sampleRateDouble() const noexcept { return static_cast<double>(cfg_.sampleRate); }
    std::int32_t hopSize() const noexcept { return cfg_.hopSize; }
    WindowType window() const noexcept { return cfg_.window; }
    WindowType windowType() const noexcept { return cfg_.window; }

    // Getter-style aliases for API compatibility.
    std::size_t getFftSize() const noexcept { return fftSize(); }
    std::size_t getNumBins() const noexcept { return numBins(); }
    std::int32_t getSampleRate() const noexcept { return sampleRate(); }
    std::int32_t getHopSize() const noexcept { return hopSize(); }
    WindowType getWindow() const noexcept { return window(); }
    WindowType getWindowType() const noexcept { return windowType(); }

    // Processes the whole input and returns an LTAS magnitude spectrum in dB.
    // The result has numBins() entries and is floored at -120 dB.
    std::vector<float> computeLtas(const float *input, std::size_t numFrames) noexcept;
    template <typename N> std::vector<float> computeLtas(const float *input, N numFrames) noexcept {
        if (numFrames <= 0) {
            return computeLtas(input, static_cast<std::size_t>(0));
        }
        return computeLtas(input, static_cast<std::size_t>(numFrames));
    }
    std::vector<float> computeLtas(const std::vector<float> &input) noexcept {
        return computeLtas(input.empty() ? nullptr : input.data(), input.size());
    }
    template <typename N> std::vector<float> compute(const float *input, N numFrames) noexcept {
        return computeLtas(input, numFrames);
    }
    std::vector<float> compute(const std::vector<float> &input) noexcept {
        return computeLtas(input);
    }
    template <typename N> std::vector<float> analyze(const float *input, N numFrames) noexcept {
        return computeLtas(input, numFrames);
    }
    std::vector<float> analyze(const std::vector<float> &input) noexcept {
        return computeLtas(input);
    }

    // Access to intermediate frames for UI spectrograms.
    const std::vector<std::vector<float>> &getSpectrogramFrames() const noexcept {
        return spectrogram_;
    }
    const std::vector<std::vector<float>> &spectrogram() const noexcept { return spectrogram_; }
    const std::vector<std::vector<float>> &getSpectrogram() const noexcept { return spectrogram_; }
    const std::vector<std::vector<float>> &spectrogramFrames() const noexcept {
        return spectrogram_;
    }

    struct ProblemZones {
        bool boom_150_300 = false;
        bool resonance_500_1000 = false;
        bool sibilance_6k_9k = false;
        std::vector<std::pair<float, float>> formantPeaks;
    };

    ProblemZones detectProblemZones(const float *ltasDb) const noexcept;
    ProblemZones detectProblemZones(const std::vector<float> &ltasDb) const noexcept {
        return detectProblemZones(ltasDb.empty() ? nullptr : ltasDb.data());
    }

  private:
    void prepareWindow() noexcept;
    void radix2Fft(std::vector<std::complex<double>> &data) const noexcept;

    Config cfg_{};
    std::vector<float> window_;
    std::vector<std::vector<float>> spectrogram_;
};

} // namespace dsp
