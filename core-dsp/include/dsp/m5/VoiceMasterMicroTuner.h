#pragma once

#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/M5RenderSession.h"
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
    // Spec 016 callers retain the original T2 command unless explicitly opted in.
    bool applyAuthoredCommand = false;
    bool operator==(const MicroTunerConfig &) const = default;
};

class VoiceMasterMicroTuner {
  public:
    explicit VoiceMasterMicroTuner(const MicroTunerConfig &cfg = {});
    // The caller retains the harmonic timeline for the duration of synchronous rendering.
    VoiceMasterMicroTuner(const MicroTunerConfig &cfg, const HarmonicControlProvider *harmonic,
                          std::uint64_t harmonicRevision);
    ~VoiceMasterMicroTuner() = default;

    void setConfig(const MicroTunerConfig &cfg);
    void reset() noexcept;

    // Non-RT only. The PCM begins at projectStart and is zero-extended at
    // both ends. Control history is replayed from the project origin on every
    // render; a seek starts fresh spectral state at the requested PCM boundary.
    PitchRenderStatus render(const PitchRenderBuffers &pcm, const ModulationTimeline &timeline,
                             std::uint64_t expectedRevision, std::int64_t projectStart = 0,
                             PitchRenderCancellation cancellation = {});

    // Non-RT. Reads and writes bounded PCM partitions, using the same control
    // and zero-command bypass as render(). Discard sink data unless Complete.
    PitchRenderStatus renderContinuous(RenderStereoSource source, RenderStereoSink sink,
                                       std::int64_t frames, const ModulationTimeline &timeline,
                                       std::uint64_t expectedRevision,
                                       std::int64_t projectStart = 0,
                                       std::size_t partition = M5RenderSession::kMaxPartition,
                                       PitchRenderCancellation cancellation = {});

    PitchRenderStatus render(const PitchRenderBuffers &pcm,
                             const ModulationControlProvider &provider,
                             std::uint64_t expectedRevision, std::int64_t projectStart = 0,
                             PitchRenderCancellation cancellation = {});
    PitchRenderStatus renderContinuous(RenderStereoSource source, RenderStereoSink sink,
                                       std::int64_t frames,
                                       const ModulationControlProvider &provider,
                                       std::uint64_t expectedRevision,
                                       std::int64_t projectStart = 0,
                                       std::size_t partition = M5RenderSession::kMaxPartition,
                                       PitchRenderCancellation cancellation = {});

    // Aligned renderer output, not a causal streaming delay or PDC value.
    std::int32_t latencySamples() const noexcept;
    float currentShiftCents() const noexcept;
    float estimatedCenterCents() const noexcept;

  private:
    template <typename Render>
    PitchRenderStatus renderWithControl(std::int64_t frames, const ModulationTimeline &timeline,
                                        std::uint64_t expectedRevision, std::int64_t projectStart,
                                        PitchRenderCancellation cancellation, Render render);
    template <typename Render>
    PitchRenderStatus renderWithProvider(std::int64_t frames,
                                         const ModulationControlProvider &provider,
                                         std::uint64_t expectedRevision, std::int64_t projectStart,
                                         PitchRenderCancellation cancellation, Render render);

    MicroTunerConfig cfg_{};
    const HarmonicControlProvider *harmonic_ = nullptr;
    std::uint64_t harmonicRevision_ = 0;
    float currentShiftCents_ = 0.0f;
    float estimatedCenterCents_ = 0.0f;
};

} // namespace dsp::m5
