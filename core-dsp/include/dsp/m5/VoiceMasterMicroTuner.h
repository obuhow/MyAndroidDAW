#pragma once

#include "dsp/m5/M5Control.h"
#include "dsp/m5/MicroTunerControl.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp::m5 {

struct MicroTunerConfig {
    std::int32_t sampleRate = 48000;
    std::int32_t medianWindow = 15;
    float confidenceThreshold = 0.7f;
    float minRmsDb = -45.0f;
    float slewCentsPerSec = 40.0f;
    float deadbandCents = 0.0f;
    std::int32_t noteChangeHoldMs = 0;
    float followAmount01 = 1.0f;
    float fusionFrictionCents = 0.0f;
    float maxShiftCents = 50.0f;
    float baseDelayMs = 20.0f;
    float minDelayMs = 15.0f;
    float maxDelayMs = 35.0f;
    float crossfadeMs = 20.0f;
    bool justIntonation = false;
    enum class JiScope { TrackGlobal, NoteEvent } jiScope = JiScope::TrackGlobal;
};

class VoiceMasterMicroTuner {
  public:
    explicit VoiceMasterMicroTuner(const MicroTunerConfig &cfg = {});
    ~VoiceMasterMicroTuner() = default;

    void prepare(std::int32_t maxBlockFrames);
    void setConfig(const MicroTunerConfig &cfg);
    void reset() noexcept;

    void process(float *left, float *right, std::int32_t frames,
                 const ModulationFrame &control) noexcept;

    std::int32_t latencySamples() const noexcept;
    float currentShiftCents() const noexcept;
    float estimatedCenterCents() const noexcept;

  private:
    void updateControl(const ModulationFrame &control) noexcept;

    MicroTunerConfig cfg_{};
    MicroTunerControl control_;
    std::int32_t maxBlockFrames_ = 0;

    // Delay storage (stereo).
    std::size_t capacity_ = 0;
    std::vector<float> bufL_;
    std::vector<float> bufR_;
    std::size_t writePos_ = 0;

    // Design params.
    double dMin_ = 480.0;
    double sweepW_ = 960.0;
    double centerDelay_ = 960.0;
    std::int32_t nominalLatency_ = 960;

    // State.
    double phi_ = 0.0;
    double crossfadeAlpha_ = 0.0; // 0 fixed, 1 dual
    bool inDual_ = false;
    bool hasPrevControl_ = false;
    std::uint64_t lastRevision_ = 0;
    std::int64_t lastFrameIndex_ = 0;

    // Temp.
    std::vector<float> tmpL_;
    std::vector<float> tmpR_;

    // Crossfade coeff.
    double crossfadeCoeff_ = 0.0;

    bool prepared_ = false;
};

} // namespace dsp::m5
