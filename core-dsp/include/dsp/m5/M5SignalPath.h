#pragma once

#include "dsp/SidechainUnmasker.h"
#include "dsp/SmartReverb.h"
#include "dsp/m5/BreathGroove.h"
#include "dsp/m5/DelayCompensation.h"
#include "dsp/m5/GhostHarmony.h"
#include "dsp/m5/GhostHarmonySelector.h"
#include "dsp/m5/Glue.h"
#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/MicroDetune.h"
#include "dsp/m5/MicroTunerControl.h"
#include "dsp/m5/SympatheticResonator.h"
#include "dsp/m5/TimbralMirror.h"
#include "dsp/m5/Tremolo.h"
#include "dsp/m5/VoiceProfileProjection.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace dsp::m5 {

enum class M5PathStatus : std::uint8_t { Disabled, Ready, Missing, Stale, Invalid, Unavailable };
enum class M5PcmStatus : std::uint8_t { Ready, Missing, Stale, Invalid, Unavailable };
using M5PcmRead = M5PcmStatus (*)(void *, std::int64_t, std::span<float>) noexcept;
using M5FeaturesRead = bool (*)(void *, const ModulationFrame &, TimbralFeatures &) noexcept;
// Weights of the Chest and Falsetto branches; the base branch retains the remainder.
using VoiceProfileWeights = std::array<float, 2>;

// Borrowed immutable source. The owner must keep context and its backing data alive
// until the stopped boundary that detaches this configuration.
struct M5PreparedPcm {
    void *context = nullptr;
    M5PcmRead read = nullptr;
    std::uint64_t identity = 0;
    std::uint64_t expectedIdentity = 0;
    std::int32_t sampleRate = 48000;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    bool required = false;
};

struct M5SignalPathConfig {
    bool enabled = false;
    bool requireModulation = true;
    bool requireHarmonic = true;
    bool requireTunedBass = true;
    bool requireTunedKeys = false;
    bool keysTailEnabled = false;
    std::int32_t sampleRate = 48000;
    std::uint64_t modulationRevision = 0;
    std::uint64_t harmonicRevision = 0;
    std::int64_t projectSample = 0;
    const ModulationControlProvider *modulation = nullptr;
    const HarmonicControlProvider *harmonic = nullptr;
    void *featuresContext = nullptr;
    M5FeaturesRead readFeatures = nullptr;
    // Legacy prepared MicroTuner PCM replacement for configurations without
    // explicit Keys role routing.
    M5PreparedPcm tunedBass{};
    // Authored MicroTuner PCM for eligible Keys/Riff material. Bass remains dry.
    M5PreparedPcm tunedKeys{};
    M5PreparedPcm keysTail{};
    bool keysRolesEnabled = false;
    float bassProtection01 = 1.0F;
    float riffMaxCutDb = 0.0F;
    float riffDuckDb = 0.0F;
    UnmaskingMode riffUnmaskMode = UnmaskingMode::Off;
    std::array<StaticCarveBand, SidechainUnmasker::kMaxBands> riffStaticBands{};
    std::size_t riffStaticBandCount = 0;
    std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> riffSidechainBands{};
    std::size_t riffSidechainBandCount = 0;
    // Prepared, absolute-sample decisions shared by Live and pinned Export.
    // The owner must keep this immutable timeline alive until detachment.
    const VoiceProfileDecisionTimeline *voiceDecisionTimeline = nullptr;
    TimbralMirrorConfig mirror{};
    BreathGrooveConfig breath{};
    TremoloConfig tremolo{};
    MicroDetuneConfig microDetune{};
    SympatheticResonator::Config resonator{};
    GhostHarmonySelector::Config ghostSelector{};
    GhostHarmony::Config ghost{};
    GlueConfig glue{};
    VoiceProfileProjectionConfig voiceProfile{};
};

// Fixed-capacity callback layer. Configure/prepare/reset only at a stopped
// transport boundary. All PCM/control sources are borrowed and non-owning.
class M5SignalPath {
  public:
    static constexpr std::size_t kMaxFrames = 4096;
    bool prepare(const M5SignalPathConfig &config,
                 M5MetadataAllocator<float> allocator = {}) noexcept;
    void reset() noexcept;
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    void setProjectSample(std::int64_t sample) noexcept { projectSample_ = sample; }
    // Offline only: advance the existing graph with no more prepared input.
    void beginPostRoll() noexcept { postRoll_ = true; }
    [[nodiscard]] bool hasValidBlockCoordinates(std::size_t frames) const noexcept;
    M5PathStatus status() const noexcept { return status_; }
    std::int64_t latencySamples() const noexcept { return totalLatency_; }
    bool keysTailEnabled() const noexcept { return keysTailEnabled_; }
    bool usesSplitKeysBass() const noexcept { return keysRolesEnabled_ && !requireTunedBass_; }
    std::size_t preparedBytes() const noexcept;
    [[nodiscard]] bool
    tryReadVoiceProfileObservation(VoiceProfileObservation &observation) const noexcept {
        return voiceProfileObservation_.tryRead(observation);
    }

    // Inputs and outputs are planar stereo. Inputs may alias output for in-place
    // processing. A failed preflight leaves all inputs and output unchanged.
    M5PathStatus process(float *bassL, float *bassR, float *riffL, float *riffR,
                         const float *vocalL, const float *vocalR, const float *vocalKeyL,
                         const float *vocalKeyR, float *otherL, float *otherR, float *wetL,
                         float *wetR, float *masterL, float *masterR, std::size_t frames,
                         bool vocalProfileRendered = false,
                         std::span<const VoiceProfileWeights> voiceMix = {},
                         float styleAmount = 1.0F, ReverbStyleRamp keysWetGain = {}) noexcept;
    // Interleaved stereo buffers contain at least 2 * frames floats. Input and
    // output buffers may alias where the corresponding planar contract allows it.
    M5PathStatus processInterleaved(float *bass, float *riff, const float *vocal,
                                    const float *vocalKey, float *other, float *wet, float *master,
                                    std::size_t frames, bool vocalProfileRendered = false,
                                    std::span<const VoiceProfileWeights> voiceMix = {},
                                    float styleAmount = 1.0F,
                                    ReverbStyleRamp keysWetGain = {}) noexcept;
    [[nodiscard]] VoiceProfileObservation preparedVoiceAt(std::size_t frame) const noexcept {
        return voiceDecisionTimeline_ && !postRoll_
                   ? voiceDecisionTimeline_->at(projectSample_ + static_cast<std::int64_t>(frame))
                   : VoiceProfileObservation{};
    }
    void processGlue(float *left, float *right, std::size_t frames) noexcept;
    void processGlueInterleaved(float *stereo, std::size_t frames) noexcept;
    void alignReverbReturn(float *stereo, std::size_t frames) noexcept;

  private:
    M5PathStatus preflight(std::size_t frames) const noexcept;
    void processKeysUnmasking(float *left, float *right, std::size_t frames,
                              SidechainUnmasker &base, bool bass,
                              std::span<const VoiceProfileWeights> voiceMix,
                              float styleAmount) noexcept;
    bool prepared_ = false;
    bool enabled_ = false;
    M5PathStatus status_ = M5PathStatus::Disabled;
    std::int32_t sampleRate_ = 48000;
    std::int64_t projectSample_ = 0;
    std::int64_t initialSample_ = 0;
    std::uint64_t modulationRevision_ = 0, harmonicRevision_ = 0;
    std::optional<std::int64_t> modulationFrame_, harmonicFrame_;
    const ModulationControlProvider *modulation_ = nullptr;
    const HarmonicControlProvider *harmonic_ = nullptr;
    const VoiceProfileDecisionTimeline *voiceDecisionTimeline_ = nullptr;
    M5PreparedPcm tunedBass_{}, tunedKeys_{}, keysTail_{};
    bool keysRolesEnabled_ = false;
    float bassProtection01_ = 1.0F;
    float riffMaxCutDb_ = 0.0F;
    float riffDuckDb_ = 0.0F;
    SidechainUnmasker riffUnmasker_{};
    SidechainUnmasker bassUnmasker_{};
    std::array<SidechainUnmasker, 2> profileRiffUnmaskers_{}, profileBassUnmaskers_{};
    std::array<std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands>, 2>
        profileKeysBands_{};
    TimbralMirror mirror_{};
    BreathGroove breath_{};
    Tremolo tremolo_{};
    MicroDetune microDetune_{};
    Glue glue_{};
    VoiceProfileProjection voiceProfile_{};
    bool voicePolicyEnabled_ = false;
    VoiceProfileObservationSnapshot voiceProfileObservation_{};
    SympatheticResonator resonator_{};
    GhostHarmonySelector selector_{};
    MicroTunerControl ghostCenter_{};
    GhostHarmony ghost_{};
    std::int64_t nextGhostPitchSample_ = -1;
    int ghostCenterNote_ = -1;
    int ghostVocalHop_ = 512;
    int ghostHarmonicHop_ = 512;
    bool ghostEnabled_ = false;
    DelayLine bassDelay_{}, reverbDelay_{}, otherDelay_{}, vocalDelay_{}, wetDelay_{};
    std::int64_t totalLatency_ = 0;
    std::array<float, 2 * kMaxFrames> scratchA_{}, scratchB_{}, scratchC_{}, pcm_{}, keysPcm_{},
        tailPcm_{};
    std::array<float, kMaxFrames> vocalLeft_{}, vocalRight_{}, wetLeft_{}, wetRight_{};
    std::array<ModulationFrame, kMaxFrames> modulationFrames_{};
    std::array<HarmonicContextFrame, kMaxFrames> harmonicFrames_{};
    bool requireModulation_ = true, requireHarmonic_ = true, requireTunedBass_ = true,
         requireTunedKeys_ = false;
    bool keysTailEnabled_ = false;
    bool postRoll_ = false;
    void *featuresContext_ = nullptr;
    M5FeaturesRead readFeatures_ = nullptr;
    std::array<float, kMaxFrames> delayedBassL_{}, delayedBassR_{}, delayedOtherL_{},
        delayedOtherR_{}, delayedWetL_{}, delayedWetR_{};
    std::array<float, kMaxFrames> bassL_{}, bassR_{}, riffL_{}, riffR_{}, otherL_{}, otherR_{};
    std::array<float, kMaxFrames> vocalInL_{}, vocalInR_{}, wetOutL_{}, wetOutR_{}, masterOutL_{},
        masterOutR_{};
    std::array<float, kMaxFrames> vocalKeyL_{}, vocalKeyR_{};
};

} // namespace dsp::m5
