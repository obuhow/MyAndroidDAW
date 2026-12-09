#pragma once

#include "dsp/m5/ModulationTimeline.h"
#include "dsp/m5/PitchShiftKernel.h"

#include <cstdint>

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

    void setConfig(const MicroTunerConfig &cfg);
    void reset() noexcept;

    // Non-RT only. The PCM begins at projectStart and is zero-extended at
    // both ends. Control history is replayed from the project origin on every
    // render; a seek starts fresh spectral state at the requested PCM boundary.
    PitchRenderStatus render(const PitchRenderBuffers &pcm, const ModulationTimeline &timeline,
                             std::uint64_t expectedRevision, std::int64_t projectStart = 0,
                             PitchRenderCancellation cancellation = {});

    // Aligned renderer output, not a causal streaming delay or PDC value.
    std::int32_t latencySamples() const noexcept;
    float currentShiftCents() const noexcept;
    float estimatedCenterCents() const noexcept;

  private:
    MicroTunerConfig cfg_{};
    float currentShiftCents_ = 0.0f;
    float estimatedCenterCents_ = 0.0f;
};

} // namespace dsp::m5
