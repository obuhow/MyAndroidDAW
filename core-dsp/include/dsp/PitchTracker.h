#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp {

class PitchTracker {
  public:
    enum class Algorithm { YIN = 0, MPM = 1 };

    struct Config {
        Algorithm algo = Algorithm::MPM;
        std::int32_t sampleRate = 48000;
        std::int32_t frameSize = 2048;
        std::int32_t hopSize = 512;
        float minFreqHz = 55.0f;
        float maxFreqHz = 1760.0f;
        float confidenceThreshold = 0.7f;
        float silenceRmsThreshold = 1e-3f;
        bool medianSmooth3 = true;
    };

    struct Result {
        bool voiced = false;
        float freqHz = 0.0f;
        std::int32_t midiNote = -1;
        float centsDeviation = 0.0f;
        float confidence = 0.0f;
        std::int64_t frameIndex = 0;
    };

    explicit PitchTracker(const Config &cfg);
    PitchTracker() : PitchTracker(Config{}) {}
    ~PitchTracker() = default;

    PitchTracker(const PitchTracker &) = delete;
    PitchTracker &operator=(const PitchTracker &) = delete;
    PitchTracker(PitchTracker &&) = delete;
    PitchTracker &operator=(PitchTracker &&) = delete;

    const Config &config() const noexcept;
    void reset() noexcept;

    static float freqToMidiFloat(float freqHz) noexcept;
    static void freqToMidiAndCents(float freqHz, std::int32_t &outMidiNote,
                                   float &outCents) noexcept;
    static float midiToFreqHz(std::int32_t midiNote) noexcept;

    std::vector<Result> processOffline(const float *inputMono, std::int64_t numFrames);

    bool processBlock(const float *inputMono, std::int32_t frames, Result &outResult) noexcept;

    const std::vector<Result> &getLastResults() const noexcept;

  private:
    float computeFrame(const float *frame, std::int64_t frameIndex) const noexcept;
    // returns freqHz (0 if unvoiced) and sets confidence via out param
    float analyzeFrame(const float *frame, float &outConfidence) const noexcept;

    Config cfg_{};
    std::vector<float> pendingBuffer_;
    std::size_t pendingCount_ = 0;
    std::vector<Result> lastResults_;
    std::int64_t totalProcessedFrames_ = 0;
};

} // namespace dsp
