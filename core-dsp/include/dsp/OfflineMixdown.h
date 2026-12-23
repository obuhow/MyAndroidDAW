#pragma once

#include "dsp/SignalPath.h"
#include "dsp/WavFile.h"
#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5SignalPath.h"
#include "dsp/m5/M5TimelineStore.h"
#include "dsp/m5/VoiceProfileProjection.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace dsp {

struct MixdownTrackSpec {
    std::string wavPath;
    TrackMixParams params;
    // Offset of the track on the timeline. The track outputs silence before this frame and
    // then starts reading the WAV file from its first sample. Defaults to zero, so existing
    // callers keep the previous behaviour.
    std::size_t startFrame = 0;
    // Non-destructive trim (Spec 006): the first frame of the WAV file that belongs to
    // this clip. The frames before it are skipped, the file itself stays untouched.
    std::size_t trimStartFrames = 0;
    // Length of the played fragment in frames. Zero means "until the end of the file".
    // Together with trimStartFrames this realises the timeline trim handles.
    std::size_t lengthFrames = 0;
    // Per-channel EQ (Spec 007). Kept after the timeline fields so that existing
    // positional aggregate initializers keep compiling; disabled by default, so
    // existing callers also keep the previous behaviour.
    ChannelEqParams eq{};
    // Post-fader reverb send (Spec 009), 0..1. Kept last so existing positional
    // aggregate initializers keep compiling; zero by default.
    float reverbSend = 0.0f;
    // Spec 014: track role in the mix (default Other).
    TrackRole role = TrackRole::Other;
    // Authored M5 role of a Keys track. Non-Keys roles ignore this field.
    M5KeysRole m5KeysRole = M5KeysRole::Riff;
    // Spec 014 T5: clips that share a track index are summed into one track buffer
    // before the signal path, mirroring the live engine. A negative value keeps the
    // legacy "one spec = one track" behaviour.
    std::size_t trackIndex = static_cast<std::size_t>(-1);
    std::size_t trackId = static_cast<std::size_t>(-1);
    std::size_t trackSlot = static_cast<std::size_t>(-1);
    std::size_t stableTrackIndex = static_cast<std::size_t>(-1);
    std::size_t id = static_cast<std::size_t>(-1);
    std::int32_t sourceTrackIndex = -1;
    // Spec 014: dynamic EQ bands (vocals).
    DynamicBandConfig dynamicEqBands[DynamicBiquadEQ::kMaxBands]{};
    std::size_t dynamicEqBandCount = 0;
    // Spec 014: unmasking mode/bands (keys).
    UnmaskingMode unmaskMode = UnmaskingMode::Off;
    StaticCarveBand staticCarveBands[SidechainUnmasker::kMaxBands]{};
    std::size_t staticCarveBandCount = 0;
    SidechainBandConfig unmaskBands[SidechainUnmasker::kMaxBands]{};
    std::size_t unmaskBandCount = 0;
};

enum class ExportProcessing : std::uint8_t { None, M4, M5 };

struct MixdownResult {
    bool ok = false;
    // Frames published to the destination (0 on failure).
    std::size_t framesWritten = 0;
    // Sample rate of the rendered file (all inputs share it; 0 on failure).
    std::uint32_t sampleRate = 0;
    float peakLinear = 0.0f;
    std::string error;
    ExportProcessing requested = ExportProcessing::M4;
    ExportProcessing effective = ExportProcessing::None;
    // Filled only for a published M5 WAV. M5 failures never publish M4 PCM.
    m5::M5RenderIdentity bundleIdentity{};
    std::uint64_t bundleGeneration = 0;
    std::uint64_t effectiveConfigurationIdentity = 0;
    m5::M5PathStatus fallbackReason = m5::M5PathStatus::Disabled;
    // Only an M5 coverage or prepared resource failure can offer explicit M4.
    bool canSelectM4 = false;
};

// Spec 013.1: export range. `autoRange` renders the audible clips only (the
// Mute/Solo rule of the live mixer) and derives the length from them; a custom
// range renders the project window `[startFrame, endFrame)` (endFrame <= 0 means
// "to the end"), skipping clips fully outside it and cutting the clips that cross
// a boundary. Kept last so existing positional initializers keep compiling.
struct ExportRange {
    bool autoRange = true;
    std::int64_t startFrame = 0;
    std::int64_t endFrame = 0;
};

// Immutable owner handles captured from one Ready native bundle. Offline export
// binds these resources to its own SignalPath and state; Live can invalidate its
// coordinator entry without changing or destroying an in-flight export snapshot.
struct M5ExportSnapshot {
    m5::M5SignalPathConfig config{};
    std::shared_ptr<const m5::M5PcmStore> bass;
    // In Keys-role mode the legacy `bass` store contains tuned Riff PCM.
    // Keeping this flag avoids a second resident backing while preserving old fixtures.
    bool tunedKeys = false;
    std::shared_ptr<const m5::M5PcmStore> keysWet;
    std::shared_ptr<const m5::M5TimelineStore> modulation;
    std::shared_ptr<const m5::M5TimelineStore> harmonic;
    std::shared_ptr<const m5::VoiceProfileDecisionTimeline> voiceDecisions;
    m5::M5RenderIdentity identity{};
    std::uint64_t configurationIdentity = 0;
    std::uint64_t generation = 0;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    bool valid = false;
};

// The master limiter parameter (Spec 007), the master reverb parameters
// (Spec 009) and the style intensity (Spec 014, 0..2) default to disabled,
// so every existing call site stays source-compatible. The export range
// (Spec 013.1) defaults to auto.
// blockSize is in frames, defaults to 1024, and must be in [1, SignalPath::kMaxFrames].
// The destination is replaced only after the entire WAV has been written and closed.
// Cancellation is observed before opening inputs, between blocks and before replacement.
MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string &outputWavPath, WavFormat outputFormat,
                             float masterGain = 1.0f, std::size_t blockSize = 1024,
                             const MasterLimiterParams &masterLimiter = {},
                             const ReverbParams &reverb = {}, const ExportRange &range = {},
                             const SmartReverbParams &smartReverb = {}, float styleIntensity = 1.0f,
                             bool styleBypass = false, std::uint32_t expectedSampleRate = 0,
                             const M5ExportSnapshot *m5Snapshot = nullptr,
                             const std::atomic_bool *cancel = nullptr);

} // namespace dsp
