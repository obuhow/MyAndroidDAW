#pragma once
#include "M5AuthoredVoiceProfiles.h"

#include <cstring>
#include <oboe/Oboe.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "dsp/ChannelEq.h"
#include "dsp/InputRouter.h"
#include "dsp/LatencyAlignment.h"
#include "dsp/LatestPublication.h"
#include "dsp/MasterLimiter.h"
#include "dsp/Metronome.h"
#include "dsp/Mixer.h"
#include "dsp/OfflineMixdown.h"
#include "dsp/OverdubEngine.h"
#include "dsp/ReductionPublication.h"
#include "dsp/RingBuffer.h"
#include "dsp/SignalPath.h"
#include "dsp/StereoReverb.h"
#include "dsp/StyleSnapshot.h"
#include "dsp/TempoGrid.h"
#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/m5/VoiceMasterMicroTuner.h"
#include "dsp/m5/VoiceProfileProjection.h"

namespace daw {

static_assert(std::atomic<float>::is_always_lock_free,
              "Realtime input peak meters must use lock-free float atomics");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Realtime xrun/duplication counters must use lock-free atomics");
static_assert(std::atomic<std::int64_t>::is_always_lock_free,
              "Realtime transport playhead must use lock-free 64-bit atomics");
static_assert(std::atomic<bool>::is_always_lock_free,
              "Realtime FX enable flags must use lock-free bool atomics");

class AudioEngine final : public oboe::AudioStreamDataCallback,
                          public oboe::AudioStreamErrorCallback {
  public:
    AudioEngine();
#ifdef AUDIO_ENGINE_HOST_TEST
    explicit AudioEngine(std::shared_ptr<dsp::m5::M5DiskReservation::Ledger> diskLedger);
#endif
    ~AudioEngine() override;

    AudioEngine(const AudioEngine &) = delete;
    AudioEngine &operator=(const AudioEngine &) = delete;

    bool startRecording(const std::string &filePath, dsp::InputSource source,
                        std::int32_t inputDeviceId, std::int32_t captureProfile,
                        bool allowDuplicatedCapture, std::int32_t trackIndex,
                        std::int64_t startFrame);
    void stopRecording();
    bool startPlayback(const std::string &filePath);
    void stopPlayback();

    // --- Spec 005/006: multi-track session --------------------------------------------
    // A track holds up to kMaxClipsPerTrack clips. Every clip is prepared here, on the
    // control thread: the WAV file I/O happens in addTrackClip(), never in the realtime
    // callback, which only reads the published PCM snapshot.
    //
    // clearTrackClips() drops every clip of a track, addTrackClip() appends one and
    // returns false when the WAV file is missing (the slot is still created, so the clip
    // list of the UI and of the engine stay aligned - the clip is simply silent).
    // updateTrackClip() moves the clip on the timeline and trims it; it publishes the new
    // geometry atomically, so it also works while the transport is running.
    //
    // The clips are addressed by their id (the id of the project model), not by their
    // position: a reordering of the timeline cannot move the audio to another clip.
    void clearTrackClips(std::int32_t trackIndex);
    void retireTrack(std::int32_t trackIndex);
    bool addTrackClip(std::int32_t trackIndex, std::int64_t clipId, const std::string &wavPath,
                      std::int64_t startFrame, std::int64_t trimStartFrames,
                      std::int64_t lengthFrames);
    bool updateTrackClip(std::int32_t trackIndex, std::int64_t clipId, std::int64_t startFrame,
                         std::int64_t trimStartFrames, std::int64_t lengthFrames);
    bool removeTrackClip(std::int32_t trackIndex, std::int64_t clipId);
    void setTrackMixParams(std::int32_t trackIndex, float gain, float pan, bool muted,
                           bool solo) noexcept;
    void setMasterGain(float gain) noexcept;
    [[nodiscard]] std::array<float, dsp::kMaxTracks> trackPeaks() const noexcept;

    // --- Spec 008: real-time channel EQ and master limiter ----------------------------
    // Every FX parameter crosses the thread boundary through a lock-free atomic with
    // relaxed ordering; the audio callback reads them once per block and hands them to
    // dsp::ChannelEq / dsp::MasterLimiter, which recompute coefficients only when a
    // value actually changed. Setters are called on the control thread only.
    void setTrackEqParams(std::int32_t trackIndex, const dsp::ChannelEqParams &params) noexcept;
    void setMasterLimiterParams(const dsp::MasterLimiterParams &params) noexcept;
    // Spec 009: per-track post-fader reverb send (0..1) and the master reverb return.
    // Every value crosses the thread boundary through lock-free atomics like the EQ and
    // limiter parameters; the reverb tail is reset on requestFxReset().
    void setTrackReverbSend(std::int32_t trackIndex, float send) noexcept;
    void setTrackM5KeysRole(std::int32_t trackIndex, dsp::M5KeysRole role) noexcept;
    void setMasterReverbParams(const dsp::ReverbParams &params) noexcept;
    // Spec 014: track role + style preset application (control thread only).
    void setTrackRole(std::int32_t trackIndex, dsp::TrackRole role) noexcept;
#ifdef AUDIO_ENGINE_HOST_TEST
    bool applyStylePreset(std::span<const float> dynamicBands, std::span<const float> unmaskBands,
                          std::span<const float> reverb, bool dynamicEnabled, bool unmaskEnabled,
                          std::int32_t unmaskMode, bool reverbEnabled) noexcept;
    void setStyleIntensity(float intensity) noexcept;
    void setStyleBypass(bool bypass) noexcept;
#endif
    // Spec 014: "выраженность" 0..2 (0 = style bypass, 1 = preset, 2 = double depth).
    [[nodiscard]] float styleIntensity() const noexcept;
    // Spec 014: A/B bypass of the whole style chain for listening. It is a live-only
    // audition switch: it is not stored in the project and does not change the saved
    // intensity. The core ramps the style amount, so the switch is click-free.
    [[nodiscard]] bool styleBypass() const noexcept;
    // Applies the currently published style to an offline render. Called on the control
    // thread only; Live and Export therefore consume the same bands and reverb mode.
    void applyStyleToMixdown(std::span<dsp::MixdownTrackSpec> tracks,
                             dsp::SmartReverbParams &reverb) const noexcept;
    [[nodiscard]] std::array<float, 2 * dsp::DynamicBiquadEQ::kMaxBands>
    styleDynamicReductions() const noexcept;
    [[nodiscard]] std::array<float, dsp::SidechainUnmasker::kMaxBands>
    styleUnmaskReductions() const noexcept;
    [[nodiscard]] std::array<float, 2 * dsp::SidechainUnmasker::kMaxBands>
    styleUnmaskChannelReductions() const noexcept;
    [[nodiscard]] std::array<float, 2 * dsp::DynamicBiquadEQ::kMaxBands>
    trackDynamicReductions(std::int32_t trackIndex, std::uint64_t trackId) const noexcept;
    [[nodiscard]] bool readTrackReductionFrame(std::int32_t trackIndex, std::uint64_t trackId,
                                               dsp::ReductionFrame &frame) const noexcept;
    [[nodiscard]] bool readKeysReductionFrame(dsp::ReductionFrame &frame) const noexcept;
    [[nodiscard]] std::uint64_t trackTelemetryGeneration(std::int32_t trackIndex) const noexcept;
    [[nodiscard]] std::size_t readSpectrumSamples(float *dest, std::size_t max,
                                                  std::int64_t *stamp = nullptr) noexcept;
    [[nodiscard]] static constexpr std::size_t spectrumFrameSamples() noexcept {
        return kMaxCallbackFrames * 2;
    }
    void setSpectrumTrackIndex(std::int32_t trackIndex) noexcept;
    void setAnalysisTrackIndex(std::int32_t trackIndex) noexcept;
    [[nodiscard]] std::int64_t spectrumFrameStamp() noexcept;
    [[nodiscard]] std::uint64_t spectrumDropCount() const noexcept;
    void requestSpectrumReset() noexcept;
    // Spec 014 diagnostics: [0] spectrum blocks published by the callback,
    // [1] spectra computed on the analysis thread, [2] reduction updates published.
    [[nodiscard]] std::array<std::int64_t, 3> analysisCounters() const noexcept;
    void notifySpectrumComputed() noexcept;
    [[nodiscard]] float unmaskReductionDb() const noexcept;
    [[nodiscard]] float masterGainReductionDb() const noexcept;
    // Requests a filter/limiter state reset on the next audio block (lock-free; used
    // by rewind and seek so no resonant filter tail survives the jump).
    void requestFxReset() noexcept;

    // Exact analytic magnitude response of a ChannelEq configuration in dB (Spec 008).
    // Runs on the UI/background thread only, never inside the audio callback.
    [[nodiscard]] static std::vector<float> sampleChannelEqCurve(double sampleRate,
                                                                 const dsp::ChannelEqParams &params,
                                                                 std::span<const double> freqsHz);

    // --- Spec 004: studio transport -------------------------------------------------
    // Starts the output stream even when no WAV take exists yet, so the metronome and
    // the playhead are live from the first second of the session.
    bool startTransport();
    void stopTransport();
    void rewindTransport();
    // Spec 006: control publishes an atomic seek command, which the callback and
    // metronome consume at the next block boundary.
    void setPlayheadFrames(std::int64_t frame);
    // Converts a 1-based Bar.Beat.Tick position into transport frames with the
    // same dsp::TempoGrid the timeline uses, so the manual input matches the grid.
    [[nodiscard]] std::int64_t barBeatTickToFrame(int bar, int beat, int tick) const;
    void setMetronomeEnabled(bool enabled) noexcept;
    [[nodiscard]] bool isMetronomeEnabled() const noexcept;
    void setBpm(double bpm);
    [[nodiscard]] double bpm() const noexcept;
    void setTimeSignature(int numerator, int denominator);
    void setMetronomeGain(float gain) noexcept;
    void setMasterGainDb(float gainDb) noexcept;
    void setOutputDeviceId(std::int32_t deviceId);
    void playReferenceTone(float freqHz, std::int32_t durationMs = 450) noexcept;
    [[nodiscard]] std::int64_t playheadFrames() const noexcept;
    [[nodiscard]] std::int64_t recordedFrames() const noexcept;
    [[nodiscard]] std::int64_t acceptedCaptureFrames() const noexcept {
        return acceptedCaptureFrames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::int64_t lostCaptureFrames() const noexcept {
        return lostCaptureFrames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::array<std::int32_t, 3> barBeatTick() const;
    [[nodiscard]] std::array<float, 2> masterPeaks() const noexcept;
    [[nodiscard]] bool isTransportActive() const noexcept;
    [[nodiscard]] bool hasLiveOutput() const noexcept;
    [[nodiscard]] bool hasOutputStreamError() const noexcept;

    [[nodiscard]] float rawInputPeakLeft() const noexcept;
    [[nodiscard]] float rawInputPeakRight() const noexcept;
    [[nodiscard]] float routedPeak() const noexcept;
    [[nodiscard]] float channelDifference() const noexcept;
    [[nodiscard]] bool channelDuplicationDetected() const noexcept;
    [[nodiscard]] static float channelIndependenceSelfTest() noexcept;
    [[nodiscard]] std::string inputStreamDiagnostics() const;
    [[nodiscard]] std::string outputStreamDiagnostics() const;
    [[nodiscard]] std::string recordingError() const;
    [[nodiscard]] double estimatedLatencyMs();
    [[nodiscard]] std::uint64_t captureOverrunCount() const noexcept;
    [[nodiscard]] std::int32_t outputXRunCount() const;
    [[nodiscard]] bool isRecordingActive() const noexcept;
    [[nodiscard]] bool isPlaybackActive() const noexcept;
    void setManualLatencyOffsetMs(float offsetMs) noexcept;
    void setAutoLatencyEnabled(bool enabled) noexcept;
    [[nodiscard]] bool isAutoLatencyEnabled() const noexcept;
    [[nodiscard]] std::int64_t autoLatencyOffsetFrames() const noexcept;
    [[nodiscard]] bool autoLatencyAvailable() const noexcept;
    [[nodiscard]] std::int64_t totalLatencyOffsetFrames() const noexcept;
    [[nodiscard]] std::int64_t recordingClipStartFrame();
    [[nodiscard]] std::array<std::int32_t, 3> calibrationRoute();
    void invalidateAlignment() noexcept;
    [[nodiscard]] std::int64_t
    computeClipStartFrame(std::int64_t engineFrameAtRecordStart) const noexcept;

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream *stream, void *audioData,
                                          int32_t numFrames) override;
    void onErrorBeforeClose(oboe::AudioStream *stream, oboe::Result error) override;
    void onErrorAfterClose(oboe::AudioStream *stream, oboe::Result error) override;

    struct ClipPayload;
    static constexpr std::size_t kMaxClipsPerTrack = 16;
    static std::shared_ptr<const ClipPayload> decodeClip(const std::string &wavPath);
    struct M5ProjectContext {
        std::string projectId;
        std::uint64_t projectKey = 0;
        std::uint64_t sessionGeneration = 0;
        std::uint64_t sourceRevision = 1;
        std::uint64_t settingsRevision = 1;
        std::uint64_t engineEpoch = 0;
    };
    // Non-RT; Studio brackets multi-command updates before touching native resources.
    void beginM5ResourceUpdate(bool preserveBackings = false);
    void finishM5ResourceUpdate(bool coherent, bool replacedProject);
    bool publishM5ProjectContext(std::string projectId, std::uint64_t sessionGeneration);
    void closeM5ProjectContext();
    [[nodiscard]] std::optional<M5ProjectContext>
    m5ProjectContext(bool forConfiguration = false) const;

    // Non-RT, value-owned authored preparation input, not a Ready/Active config.
    // Callers must revalidate context before any future publication/activation.
    struct M5VoiceProfileCapture {
        M5ProjectContext context;
        dsp::m5::VoiceProfileProjectionConfig candidate;
        // Committed M4 inputs from the same control snapshot, including original
        // bands, enable flags, intensity/bypass and reverb. No profile blending
        // or intensity scaling is applied here; candidate remains disabled.
        dsp::StyleSnapshotData baseStyle;
    };
    // Requires an exact coherent context, including the full authored settings
    // revision (not the independently reusable PCM preparation revision).
    [[nodiscard]] std::optional<M5VoiceProfileCapture>
    captureM5VoiceProfiles(const M5ProjectContext &expected) const;

    // Non-RT register measurement of the selected project's trimmed, pre-fader
    // Vocal clip. The result is separate from authored bands and never commits
    // configuration; callers must revalidate before publication. If supplied,
    // pcmFingerprint is written only on success.
    [[nodiscard]] dsp::m5::VoiceProfileCalibrationResult
    calibrateM5VoiceClip(const M5ProjectContext &expected, std::int32_t trackIndex,
                         std::int64_t clipId, dsp::m5::VoiceProfileIdentity identity,
                         std::uint64_t *pcmFingerprint = nullptr);

    // Non-RT. Session generation and worker request generation have distinct owners.
    // Capture supports one contributing Vocal track; its slot must be explicitly selected.
    [[nodiscard]] std::optional<dsp::m5::M5RenderWorkRequest> captureM5PreparationRequest(
        const dsp::m5::M5RenderIdentity &identity, std::string_view projectId,
        std::uint64_t sessionGeneration, std::uint64_t engineEpoch, std::uint64_t generation,
        std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
        dsp::m5::M5RenderBudget budget = {});

    enum class M5TransitionResult {
        RestartedM4,
        RestartProhibited,
        UnsupportedTransport,
        Superseded,
        OutputPreparationFailed,
        OutputStartFailed,
    };

    struct M5TransitionOutcome {
        M5TransitionResult result;
        // Next software project sample after draining the old stream and consuming its seek.
        std::int64_t projectSample;
    };

    enum class M5PreparationFailureReason : std::uint8_t {
        None,
        InvalidContext,
        InvalidStreams,
        InvalidRange,
        MissingBassPcm,
        MissingVocalPcm,
        MissingKeysSendPcm,
        InvalidPcmSource,
        InvalidVoicePolicy,
        ResourceLimited,
        WorkerFailed,
        ActivationUnavailable,
    };

    struct M5PreparationStatus {
        enum class VoiceMode { Base, Manual, Auto, Section };
        dsp::m5::M5RenderCoordinator::State state = dsp::m5::M5RenderCoordinator::State::Disabled;
        std::optional<dsp::m5::M5RenderCoordinator::PublishedBundle> ready{};
        std::optional<dsp::m5::M5RenderCoordinator::PublishedBundle> active{};
        // Caller-facing configuration has no borrowed render resource pointers.
        std::optional<dsp::m5::M5SignalPathConfig> requested{};
        // Last rendered chunk of the active stream; empty before the first one.
        std::optional<dsp::m5::M5PathStatus> blockResult{};
        dsp::m5::M5PathStatus selection = dsp::m5::M5PathStatus::Disabled;
        std::int64_t declaredLatencySamples = 0;
        std::int64_t effectiveLatencySamples = 0;
        // Last completed incompatible Active M5 transition, retained across ordinary M4 edits.
        std::optional<M5TransitionOutcome> lastTransition{};
        std::optional<dsp::m5::M5RenderIdentity> requestedIdentity{};
        std::optional<dsp::m5::M5SignalPathConfig> effective{};
        std::uint64_t effectiveConfigurationIdentity = 0;
        std::uint64_t sessionGeneration = 0;
        std::uint64_t sourceRevision = 0;
        std::uint64_t settingsRevision = 0;
        std::uint64_t preparationGeneration = 0;
        std::uint32_t completedStreams = 0;
        std::uint32_t requiredStreams = 0;
        M5PreparationFailureReason failureReason = M5PreparationFailureReason::None;
        VoiceMode effectiveVoiceMode = VoiceMode::Base;
        std::optional<dsp::m5::VoiceProfileObservation> voiceObservation{};
    };

    static constexpr std::uint32_t kM5ConfigurationVersion = 1;
    static constexpr std::uint32_t kM5ConfigurationWireVersion = 11;
    static constexpr std::uint32_t kM5PreparationAlgorithmVersion = 1;
    struct M4StyleRequest {
        std::span<const float> dynamic;
        std::span<const float> unmask;
        std::span<const float> reverb;
        bool dynamicEnabled;
        bool unmaskEnabled;
        std::int32_t unmaskMode;
        bool reverbEnabled;
    };
    // Authored portable bands/mode plus project-only sections. active=0 is
    // unspecified, never Auto. This record itself is never exported as a preset.
    // Not a renderer configuration or a source of calibration statistics.
    using M5VoiceProfileBands = daw::M5AuthoredVoiceProfiles;
    struct M5VoiceCalibrationInput {
        std::int32_t track = -1;
        std::int64_t clipId = -1, trim = 0, length = 0;
        std::uint64_t fingerprint = 0;
        std::int64_t eligibleFrames = 0, eligibleSpanSamples = 0;
        std::array<double, 4> medians{}, scales{};
        bool operator==(const M5VoiceCalibrationInput &) const = default;
    };
    using M5VoiceCalibrationInputs = std::array<std::optional<M5VoiceCalibrationInput>, 2>;
    struct M5ConfigurationRequest {
        std::string_view projectId;
        std::uint64_t sessionGeneration;
        std::uint64_t engineEpoch;
        std::uint64_t sourceRevision;
        std::uint64_t expectedSettingsRevision;
        std::uint32_t wireVersion;
        std::uint32_t algorithmVersion;
        std::uint32_t cacheVersion;
        bool enabled;
        bool keysTailEnabled;
        dsp::m5::GlueConfig glue;
        dsp::m5::BreathGrooveConfig breath{};
        dsp::m5::TremoloConfig tremolo{};
        dsp::m5::MicroDetuneConfig microDetune{};
        dsp::m5::GhostHarmonySelector::Config ghostSelector{};
        dsp::m5::GhostHarmony::Config ghost{};
        dsp::m5::MicroTunerConfig tuner{};
        dsp::m5::KeysTailReturnConfig keysTail{};
        bool keysRolesEnabled = false;
        float bassProtection01 = 1.0F;
        float riffMaxCutDb = 0.0F;
        float riffDuckDb = 0.0F;
        std::optional<M4StyleRequest> style{};
        std::optional<bool> bypass{};
        std::optional<float> intensity{};
        M5VoiceProfileBands voiceProfiles{};
        // Absent for style-only edits; an explicit empty batch clears the measurements.
        std::optional<M5VoiceCalibrationInputs> voiceCalibration{};
        std::uint32_t requiredVoiceCalibrationMask = 0;
    };
    enum class M5ConfigurationResult {
        Invalid,
        UnsupportedVersion,
        Stale,
        Busy,
        NoOp,
        Accepted,
        Validated
    };
    struct M5ConfigurationAck {
        M5ConfigurationResult result;
        std::uint64_t projectKey;
        std::uint64_t sessionGeneration;
        std::uint64_t sourceRevision;
        std::uint64_t expectedSettingsRevision;
        std::uint64_t acceptedSettingsRevision;
        std::uint64_t configurationIdentity;
        std::uint32_t voiceCalibrationMask = 0;
    };
    struct PreparedLaneClip {
        std::size_t track;
        std::int64_t id, start, trim, length;
        std::shared_ptr<const ClipPayload> payload;
    };
    struct ProjectTrackMix {
        std::size_t track;
        dsp::TrackMixParams mix;
        dsp::TrackRole role;
        float reverbSend;
        dsp::ChannelEqParams eq;
        dsp::M5KeysRole m5KeysRole = dsp::M5KeysRole::Riff;
    };
    struct ProjectMasterMix {
        double bpm;
        dsp::TimeSignature signature;
        float gain;
        dsp::MasterLimiterParams limiter;
        dsp::ReverbParams reverb;
    };
    struct M5TimelineUpdate {
        bool reload;
        std::uint32_t tracks;
        std::span<const PreparedLaneClip> clips;
        std::string projectId; // Empty for history within the same project.
        std::uint64_t generation;
        std::span<const ProjectTrackMix> trackMix{};
        std::optional<ProjectMasterMix> masterMix{};
    };
    [[nodiscard]] M5ConfigurationAck updateM5Configuration(const M5ConfigurationRequest &,
                                                           bool validateOnly = false,
                                                           M5TimelineUpdate *timeline = nullptr);
#ifdef AUDIO_ENGINE_HOST_TEST
    // Low-level fixture path for exercising DSP topology outside the authored projection.
    bool setM5Configuration(dsp::m5::M5SignalPathConfig, std::uint32_t version);
#endif
    // Canonical production request: identity and range are derived from the committed
    // native project snapshot. Only scalar context and the private cache root cross JNI.
    dsp::m5::M5RenderCoordinator::RequestResult
    submitCurrentM5Preparation(std::string_view projectId, std::uint64_t sessionGeneration,
                               std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
                               std::filesystem::path cacheRoot,
                               const M5ProjectContext *expected = nullptr);
    dsp::m5::M5RenderCoordinator::RequestResult retryM5Preparation();
    // Controlled native entry point. The engine assigns identity.request; the other
    // identity fields and the exact caller context must describe the current project.
    dsp::m5::M5RenderCoordinator::RequestResult
    submitM5Preparation(dsp::m5::M5RenderIdentity identity, std::string_view projectId,
                        std::uint64_t sessionGeneration, std::uint64_t engineEpoch,
                        std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
                        std::filesystem::path cacheRoot, dsp::m5::M5RenderBudget budget = {},
                        const M5ProjectContext *expected = nullptr);
    bool cancelM5Preparation();
    void shutdownM5Preparation();
    M5PreparationStatus advanceM5Preparation();
    [[nodiscard]] M5PreparationStatus m5PreparationStatus() const;
    [[nodiscard]] std::optional<dsp::m5::VoiceProfileObservation>
    captureM5VoiceDecisionAtStoppedPlayhead(const dsp::m5::M5RenderIdentity &identity) const;
#ifdef AUDIO_ENGINE_HOST_TEST
    bool waitForM5WorkerStoppedForTest(const dsp::m5::M5RenderIdentity &, std::uint64_t generation);
    static bool reconcileM5CacheRootForTest(const std::filesystem::path &root);
    static std::uint64_t m5DiskCacheBytesForTest();
    static dsp::m5::M5MemoryReservation::Ledger::Usage m5MemoryUsageForTest();
#endif
    bool addPreparedClip(std::int32_t trackIndex, std::int64_t clipId,
                         std::shared_ptr<const ClipPayload> payload, std::int64_t startFrame,
                         std::int64_t trimStartFrames, std::int64_t lengthFrames);

    struct ExportStyle {
        dsp::StyleSnapshotData snapshot;
        float intensity;
        bool bypass;
        std::uint64_t configurationIdentity;

        void apply(std::span<dsp::MixdownTrackSpec> tracks,
                   dsp::SmartReverbParams &reverb) const noexcept;
    };
    [[nodiscard]] ExportStyle exportStyle() const noexcept;
    [[nodiscard]] std::optional<dsp::M5ExportSnapshot>
    captureM5ExportSnapshot(bool *requested = nullptr);
    [[nodiscard]] static dsp::m5::M5MetadataAllocator<char> m5ExportAllocator();

  private:
#ifndef AUDIO_ENGINE_HOST_TEST
    explicit AudioEngine(std::shared_ptr<dsp::m5::M5DiskReservation::Ledger> diskLedger);
#endif
    static constexpr std::size_t kMaxCallbackFrames = 4096;
    static constexpr std::size_t kCaptureCapacity = 1U << 20U;
    static constexpr float kChannelProbePeakThreshold = 0.003F;
    static constexpr float kChannelDuplicateThreshold = 0.02F;
    static constexpr std::uint64_t kDuplicatedBlocksToFail = 8U;
    static constexpr std::int32_t kDefaultOutputSampleRate = 48000;
    static constexpr float kMaxMasterGainDb = 12.0F;
    // Budget of the control-thread WAV cache. The cache lets a split clip reuse the PCM
    // of its source file instead of reading the file again.
    static constexpr std::size_t kPayloadCacheBytes = 64U * 1024U * 1024U;

  public:
    // Immutable PCM payload of one clip.
    //
    // Completed off the realtime thread. The callback borrows the published payload;
    // control-side owners and preparation snapshots can retain it after slot retirement.
    struct ClipPayload {
        // Non-RT: copy one resource into independent storage, even for an rvalue.
        // The source must remain valid and unmodified for the duration of the copy.
        ClipPayload(const std::vector<float> &pcm, std::uint32_t rate, std::uint16_t channelCount,
                    std::size_t frames)
            : samples(pcm), sampleRate(rate), channels(channelCount), totalFrames(frames) {}

        const std::vector<float> samples;
        const std::uint32_t sampleRate;
        const std::uint16_t channels;
        const std::size_t totalFrames;

        [[nodiscard]] std::size_t byteSize() const noexcept {
            return samples.size() * sizeof(float);
        }
        // Non-RT: compare the selected decoded interval before admitting a saved measurement.
        [[nodiscard]] bool matchesVoicePcm(std::int64_t trim, std::int64_t length,
                                           std::uint64_t fingerprint) const noexcept;

      private:
        friend class AudioEngine;
        [[nodiscard]] std::span<const float> voicePcmSlice(std::int64_t trim,
                                                           std::int64_t length) const noexcept;
        // Non-RT ownership bookkeeping. Retired slots count until the callback drains.
        void addProjectOwner() const noexcept;
        void removeProjectOwner() const noexcept;
        struct PreparationPin;
        mutable std::mutex ownersMutex_;
        mutable std::size_t projectOwners_ = 0;
        mutable std::size_t preparationOwners_ = 0;
        mutable std::shared_ptr<dsp::m5::M5MemoryReservation> preparationReservation_;
        struct DecodedPcm {};
        // Only trusted decoding may transfer storage whose writable address never escaped.
        ClipPayload(DecodedPcm, std::vector<float> &&pcm, std::uint32_t rate,
                    std::uint16_t channelCount, std::size_t frames)
            : samples(std::move(pcm)), sampleRate(rate), channels(channelCount),
              totalFrames(frames) {}
    };

  private:
    // One clip slot of a track.
    //
    struct ClipDescriptor {
        const ClipPayload *payload = nullptr;
        std::int64_t start = 0;
        std::int64_t trim = 0;
        std::int64_t length = 0;

        [[nodiscard]] bool overlaps(std::int64_t first, std::int64_t last) const noexcept {
            return length > 0 && start < last && length > first - start;
        }
    };

    // The callback pins one descriptor at a time and announces PCM access via audioReaders_.
    struct TrackClipSlot {
        // Control-thread ownership of the published payload.
        std::shared_ptr<const ClipPayload> owner;
        // Id of the clip in the project model; the control thread only.
        std::int64_t clipId = 0;
        // Producer-side geometry; independent of the callback's publication slots.
        ClipDescriptor controlDescriptor;
        dsp::LatestPublication<ClipDescriptor> descriptor;

        void publish(ClipDescriptor value) noexcept {
            controlDescriptor = value;
            descriptor.writable() = value;
            descriptor.publish();
        }
    };

    using TrackClipSlots = std::array<TrackClipSlot, kMaxClipsPerTrack>;

    using ControlLock = std::unique_lock<std::mutex>;
    class StreamCallback;
    class CompetingTransportCommand;

    bool startRecordingLocked(ControlLock &, const std::string &filePath, dsp::InputSource source,
                              std::int32_t inputDeviceId, std::int32_t captureProfile,
                              bool allowDuplicatedCapture, std::int32_t trackIndex,
                              std::int64_t startFrame);
    void stopRecordingLocked(ControlLock &);
    bool startPlaybackLocked(ControlLock &, const std::string &filePath);
    std::int64_t stopPlaybackLocked(ControlLock &);

    // Spec 004/005 transport helpers. The transport owns the Oboe output stream: it mixes
    // the prepared track clips and the metronome click.
    bool startTransportLocked(ControlLock &);
    void publishPlaybackActiveLocked() noexcept;
    void stopTransportLocked(ControlLock &);
    void rewindTransportLocked();
    bool openTransportOutputLocked(ControlLock &, std::int32_t sampleRate);
    // Not noexcept: the retire list can allocate (std::bad_alloc) while a payload is
    // moved into it.
    void clearTrackClipsLocked(std::int32_t trackIndex, bool advanceSourceRevision = true);
    void publishTrackEq(std::size_t index, const dsp::ChannelEqParams &params) noexcept;
    [[nodiscard]] dsp::ChannelEqParams trackEqParams(std::size_t index) const noexcept;
    [[nodiscard]] bool
    trackHasClipsLocked(std::size_t index,
                        const dsp::m5::M5RenderIdentity *range = nullptr) const noexcept;
    [[nodiscard]] bool trackIsAudibleForPreparationLocked(std::size_t index) const noexcept;
    [[nodiscard]] bool trackFeedsM5KeysWetLocked(dsp::TrackRole role) const noexcept;
    [[nodiscard]] bool trackContributesToPreparationLocked(std::size_t index) const noexcept;
    void publishClipSlotLocked(TrackClipSlot &slot, std::shared_ptr<const ClipPayload> payload,
                               std::int64_t startFrame, std::int64_t trimStartFrames,
                               std::int64_t lengthFrames, bool advanceSourceRevision = true);
    std::shared_ptr<const ClipPayload> loadClipPayloadLocked(ControlLock &, const std::string &);
    [[nodiscard]] std::shared_ptr<const ClipPayload>
    pinM5SourcePcmLocked(const std::shared_ptr<const ClipPayload> &pcm) const;
    bool addPreparedClipLocked(ControlLock &, std::int32_t trackIndex, std::int64_t clipId,
                               std::shared_ptr<const ClipPayload> payload, std::int64_t startFrame,
                               std::int64_t trimStartFrames, std::int64_t lengthFrames);
    void reapRetiredPayloadsLocked() noexcept;
    [[nodiscard]] TrackClipSlot *findClipSlotLocked(std::int32_t trackIndex,
                                                    std::int64_t clipId) noexcept;
    [[nodiscard]] std::int32_t loadedTrackSampleRateLocked() const noexcept;

    void publishWorkerResult(bool succeeded) noexcept;
    bool waitForWorkerResult();
    oboe::Result openInputStream(std::int32_t deviceId, std::int32_t captureProfile,
                                 std::shared_ptr<oboe::AudioStream> &);
    oboe::Result openOutputStream(std::int32_t sampleRate,
                                  std::shared_ptr<oboe::AudioStream> &stream);
    void closeInputStream(ControlLock &) noexcept;
    void closeOutputStream(ControlLock &) noexcept;
    bool prepareTransportOutputLocked(ControlLock &, std::int32_t sampleRate);
    bool startPreparedOutputLocked(ControlLock &);
    void refreshAlignmentLocked();
    [[nodiscard]] std::int64_t recordingClipStartFrameLocked() const noexcept;

    struct CallbackFrames {
        std::atomic<std::int64_t> begin{0};
        std::atomic<std::int64_t> end{0};

        std::int64_t advance(std::int32_t frames) noexcept {
            const auto start = end.load(std::memory_order_relaxed);
            begin.store(start, std::memory_order_relaxed);
            end.store(start + frames, std::memory_order_release);
            return start;
        }

        void reset() noexcept {
            begin.store(0, std::memory_order_relaxed);
            end.store(0, std::memory_order_relaxed);
        }

        [[nodiscard]] bool matches(std::int64_t appFrame) const noexcept {
            return appFrame == end.load(std::memory_order_acquire) ||
                   appFrame == begin.load(std::memory_order_relaxed);
        }
    };

    enum class WorkerMode { None, Recording };
    enum class RecordingFailure : std::uint8_t {
        None,
        ChannelDuplication,
        CaptureOverflow,
        InputStream,
        Start,
        Open,
        Write,
        Close,
        Empty,
        Incomplete,
    };
    void failRecording(RecordingFailure failure) noexcept;
    void finishRecordingFile(ControlLock &);
    static_assert(std::atomic<RecordingFailure>::is_always_lock_free,
                  "Realtime recording failure state must be lock-free");

    mutable std::mutex controlMutex_;
    [[nodiscard]] bool hasM5ProjectContextLocked() const noexcept;
    [[nodiscard]] bool matchesM5VoiceContextLocked(const M5ProjectContext &) const noexcept;
    [[nodiscard]] bool stageM5VoicePolicyLocked(dsp::m5::VoiceProfileProjectionConfig &,
                                                std::uint64_t settingsRevision) const noexcept;
    [[nodiscard]] bool
    bindM5VoicePolicyLocked(dsp::m5::M5SignalPathConfig &, const dsp::m5::M5RenderIdentity &,
                            const dsp::m5::VoiceProfileDecisionTimeline *) const noexcept;
    [[nodiscard]] bool matchesM5ContextLocked(const dsp::m5::M5RenderIdentity &, std::string_view,
                                              std::uint64_t sessionGeneration,
                                              std::uint64_t engineEpoch) const noexcept;
    [[nodiscard]] bool validM5CaptureLocked(const dsp::m5::M5RenderIdentity &, std::string_view,
                                            std::uint64_t sessionGeneration,
                                            std::uint64_t engineEpoch,
                                            std::optional<std::size_t> vocalTrack) const noexcept;
    std::optional<dsp::m5::M5RenderWorkRequest> captureM5PreparationRequestLocked(
        const dsp::m5::M5RenderIdentity &, std::string_view, std::uint64_t sessionGeneration,
        std::uint64_t engineEpoch, std::uint64_t generation, std::uint32_t requiredStreams,
        std::optional<std::size_t> vocalTrack, dsp::m5::M5RenderBudget,
        M5PreparationFailureReason *failureReason = nullptr);
    void rememberM5BackingsLocked() noexcept;
    void invalidateM5PreparationLocked(bool keepBackings = false) noexcept;
    void bumpM5SourceRevisionLocked() noexcept;
    void bumpM5SettingsRevisionLocked(bool keepBackings = false) noexcept;
    void stopActiveM5Locked(ControlLock &);
    enum class M5RestartPolicy { KeepStopped, PlaybackOnly };
    struct M5TransitionIntent {
        std::uint64_t serial;
        std::uint64_t project;
        std::uint64_t session;
        std::uint64_t engine;
        std::int64_t projectSample;
    };
    std::optional<M5TransitionIntent> beginM5TransitionLocked(ControlLock &, bool incompatible,
                                                              M5RestartPolicy);
    // Call after committing the edit and invalidating its incompatible preparation.
    void finishM5TransitionLocked(ControlLock &, const std::optional<M5TransitionIntent> &);
    [[nodiscard]] bool canRestartM5TransitionLocked(const M5TransitionIntent &) const noexcept;
    void detachM5Locked() noexcept;
    void selectM5Locked(ControlLock &);
    [[nodiscard]] bool currentM5PreparationIsFreshLocked() const noexcept;
    [[nodiscard]] M5PreparationStatus m5PreparationStatusLocked() const noexcept;
    const std::uint64_t m5EngineEpoch_;
    M5ProjectContext m5ProjectContext_;
    // Last configuration revision which changed a preparation input.
    std::uint64_t m5PreparationSettingsRevision_ = 0;
    std::size_t m5ResourceUpdates_ = 0;
    bool m5PreserveBackingsDuringUpdate_ = false;
    bool m5ResourcesCoherent_ = true;
    bool m5ProjectClosed_ = false;
    struct M5CurrentPreparation {
        dsp::m5::M5RenderIdentity identity;
        std::uint64_t generation;
        std::uint64_t engineEpoch;
        std::uint64_t sessionGeneration;
        std::size_t vocalTrack;
        bool tuneKeys;
    };
    struct M5PreparationIntent {
        dsp::m5::M5RenderIdentity identity;
        std::uint64_t sessionGeneration;
        std::uint64_t engineEpoch;
        std::uint32_t requiredStreams;
        std::size_t vocalTrack;
        dsp::m5::M5RenderBudget budget;
        dsp::m5::MicroTunerConfig tuner{};
        // Native Linux/Android path, including its terminator. No borrowed pathname.
        std::array<char, 4096> cacheRoot{};
    };
    static_assert(sizeof(M5PreparationIntent) <= 4608);
    [[nodiscard]] bool compatibleM5RefreshLocked(const M5PreparationIntent &) const noexcept;
    dsp::m5::M5RenderCoordinator::RequestResult
    admitM5PreparationLocked(const M5PreparationIntent &, ControlLock &, bool allowTransportChange);
    std::optional<M5CurrentPreparation> m5CurrentPreparation_;
    std::optional<M5PreparationIntent> m5CurrentPreparationIntent_;
    std::optional<M5CurrentPreparation> m5ActivePreparation_;
    dsp::m5::M5PreparedBackings m5ReusableBackings_;
    std::uint64_t m5ActiveConfigurationIdentity_ = 0;
    std::optional<M5PreparationIntent> m5DeferredPreparation_;
    std::optional<M5PreparationIntent> m5FailedPreparation_;
    dsp::m5::M5RenderCoordinator::State m5UnavailableState_ =
        dsp::m5::M5RenderCoordinator::State::Disabled;
    M5PreparationFailureReason m5FailureReason_ = M5PreparationFailureReason::None;
    // Lock order: m5OperationMutex_ -> streamOperationMutex_ -> controlMutex_.
    // Submit and pump retain the preparation lock through deferred reclamation.
    std::mutex m5OperationMutex_;
    // Stream transitions and project edits serialize here before controlMutex_.
    // Callbacks never acquire either mutex.
    std::mutex streamOperationMutex_;
    // Non-RT leaf lock. Commands publish/release it before acquiring operation locks.
    // Transition authorization and completion take it inside controlMutex_.
    std::mutex transportIntentMutex_;
    std::uint64_t transportCommandSerial_ = 0;
    std::size_t competingTransportCommands_ = 0;
    std::optional<M5TransitionOutcome> m5LastTransition_;
    std::shared_ptr<StreamCallback> inputCallback_;
    std::shared_ptr<StreamCallback> outputCallback_;
    dsp::m5::M5SignalPathConfig m5RequestedConfig_{};
    M5VoiceProfileBands m5AuthoredVoiceProfiles_{};
    struct M5VoiceCalibrationBinding {
        M5VoiceCalibrationInput input;
        std::size_t totalFrames;
        std::weak_ptr<const ClipPayload> pcm;
    };
    using M5VoiceCalibrationBindings = std::array<std::optional<M5VoiceCalibrationBinding>, 2>;
    M5VoiceCalibrationBindings m5VoiceCalibration_{};
    [[nodiscard]] M5VoiceCalibrationBindings
    stageM5VoiceCalibrationLocked(const M5VoiceCalibrationInputs &, const M5TimelineUpdate *,
                                  ControlLock &);
    dsp::m5::MicroTunerConfig m5RequestedTuner_{};
    dsp::m5::KeysTailReturnConfig m5RequestedKeysTail_{};
    dsp::m5::M5Quota m5Quota_{dsp::m5::M5RenderBudget::kDiskCache};
    dsp::m5::M5PathStatus m5Selection_ = dsp::m5::M5PathStatus::Disabled;
    std::int64_t m5DeclaredLatency_ = 0;
    static constexpr int kNoM5Block = -1;
    std::atomic<int> m5LastBlock_{kNoM5Block};
    // Retired slot mix values remain available to M4; M5 must ignore their solo flags.
    std::array<bool, dsp::kMaxTracks> m5RetiredTracks_{};
    std::shared_ptr<oboe::AudioStream> inputStream_;
    std::shared_ptr<oboe::AudioStream> outputStream_;
    std::thread workerThread_;
    WorkerMode workerMode_ = WorkerMode::None;

    dsp::SpscRingBuffer<float> captureBuffer_{kCaptureCapacity};
    // Separate scratch buffers: the input and the output callbacks may run on different
    // threads at the same time (duplex capture + metronome monitoring).
    std::array<float, kMaxCallbackFrames * 2> callbackScratch_{};
    // Per-track de-interleaved scratch. It lets the callback present a partial block that
    // starts or ends inside a clip to dsp::Mixer with a fixed numFrames contract.
    std::array<std::array<float, kMaxCallbackFrames * 2>, dsp::kMaxTracks> trackScratch_{};

    std::mutex workerMutex_;
    std::condition_variable workerCondition_;
    bool workerReady_ = false;
    bool workerSucceeded_ = false;

    std::atomic<bool> recordingActive_{false};
    std::atomic<RecordingFailure> recordingFailure_{RecordingFailure::None};
    std::atomic<bool> captureFinished_{true};
    std::atomic<std::int64_t> acceptedCaptureFrames_{0};
    std::atomic<std::int64_t> lostCaptureFrames_{0};
    std::string ownedRecordingPath_;
    std::error_code recordingCleanupError_;
    std::atomic<bool> playbackActive_{false};
    std::atomic<bool> inputStreamError_{false};
    std::atomic<oboe::AudioStream *> captureStream_{nullptr};
    static_assert(std::atomic<oboe::AudioStream *>::is_always_lock_free);
    std::atomic<std::uint64_t> captureErrorReaders_{0};
    // A live Oboe object's address identifies its lifetime; an outstanding error
    // callback keeps that object alive. Zero is closed, one is failed.
    static constexpr std::uintptr_t kFailedOutput = 1;
    static_assert(std::atomic<std::uintptr_t>::is_always_lock_free);
    std::atomic<std::uintptr_t> outputIdentity_{0};
    std::atomic<int> outputStreamErrorCode_{0};
    std::int32_t outputDeviceId_ = oboe::kUnspecified;
    std::atomic<float> rawInputPeakLeft_{0.0F};
    std::atomic<float> rawInputPeakRight_{0.0F};
    std::atomic<float> routedPeak_{0.0F};
    std::atomic<float> channelDifference_{0.0F};
    std::atomic<std::uint64_t> duplicatedChannelBlocks_{0};
    std::atomic<std::uint64_t> captureOverrunCount_{0};
    std::atomic<float> manualLatencyOffsetMs_{0.0F};
    std::atomic<std::int32_t> referenceOutputRate_{kDefaultOutputSampleRate};
    std::atomic<bool> autoLatencyEnabled_{true};
    std::atomic<std::int64_t> autoLatencyOffsetFrames_{0};
    std::atomic<std::uint64_t> clockGeneration_{1};
    std::atomic<std::uint64_t> alignedGeneration_{0};
    // Each callback owns its stream counter. Control resets it only with the stream closed.
    CallbackFrames inputCallbackFrames_;
    CallbackFrames outputCallbackFrames_;
    std::atomic<std::int64_t> firstCaptureFrame_{-1};
    std::atomic<std::int64_t> firstCaptureProjectFrame_{0};
    std::atomic<std::uint64_t> firstCaptureGeneration_{0};
    std::atomic<std::uint64_t> outputAnchorSequence_{0};
    std::atomic<std::uint64_t> outputAnchorGeneration_{0};
    std::atomic<std::int64_t> outputAnchorFrame_{0};
    std::atomic<std::int64_t> outputAnchorProjectFrame_{0};
    // Control-only take and timestamp state.
    bool recordingOwnsOutput_{false};
    bool recordingFromStop_{false};
    std::int64_t recordStartFrame_{0};
    std::int64_t finishedClipStartFrame_{0};
    std::optional<std::int64_t> takeAutoOffset_;
    std::optional<dsp::StreamTimestamp> previousInputTimestamp_;
    std::optional<dsp::StreamTimestamp> previousOutputTimestamp_;
    std::uint64_t timestampGeneration_{0};
    bool clockDiscontinuous_{false};
    std::int32_t inputClockDeviceId_{0};
    std::int32_t outputClockDeviceId_{0};

    // Spec 004/005: realtime transport state. Every value below is exchanged with the
    // audio thread through lock-free atomics only.
    dsp::Metronome metronome_;
    dsp::TempoGrid tempoGrid_{static_cast<double>(kDefaultOutputSampleRate), dsp::kDefaultBpm,
                              dsp::TimeSignature{}};
    std::atomic<std::int64_t> playheadFrames_{0};
    std::atomic<std::int64_t> pendingSeekFrame_{-1};
    std::atomic<std::int64_t> recordedFrames_{0};
    std::atomic<bool> isPlaying_{false};
    std::atomic<float> masterPeakLeft_{0.0F};
    std::atomic<float> masterPeakRight_{0.0F};
    std::atomic<float> masterGainLinear_{1.0F};
    std::atomic<std::int32_t> recordingTrackIndex_{0};

    // Track clips are prepared by the control thread and read by the audio callback.
    // The geometry is atomic (live Move / Trim), the PCM payload is published through an
    // atomic pointer and is retired through retiredPayloads_.
    std::array<TrackClipSlots, dsp::kMaxTracks> trackClips_{};
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    std::array<std::atomic<std::size_t>, dsp::kMaxTracks> trackGeneration_{};
    // Payloads that the audio thread may still read. They are freed as soon as no
    // callback holds a reference any more.
    std::vector<std::shared_ptr<const ClipPayload>> retiredPayloads_;
    // Control-thread cache of the WAV files that are already decoded, so a split clip can
    // reuse the PCM of its source file without touching the disk again.
    std::vector<std::pair<std::string, std::shared_ptr<const ClipPayload>>> payloadCache_;
    std::size_t payloadCacheBytes_ = 0;
    // Number of callbacks that currently read the clip payloads. The control thread only
    // frees a retired payload while this counter is zero.
    std::atomic<std::uint32_t> audioReaders_{0};
    std::array<std::atomic<float>, dsp::kMaxTracks> trackGain_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> trackPan_{};
    std::array<std::atomic<bool>, dsp::kMaxTracks> trackMuted_{};
    std::array<std::atomic<bool>, dsp::kMaxTracks> trackSolo_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> trackPeak_{};
    std::array<std::atomic<std::uint64_t>, dsp::kMaxTracks> trackPeakOwner_{};

    // Spec 008: real-time channel EQ and master limiter. The DSP objects live only on
    // the audio thread (they are touched by setParams()/process...()/reset() there);
    // the parameters are exchanged with the control thread through lock-free atomics.
    // fxResetRequested_ is set by stopTransport()/rewind/seek and consumed at the next
    // block boundary, so a seek never leaves a filter tail behind.
    // (ChannelEq instances now live inside SignalPath; per-track state persists there.)
    std::array<std::atomic<bool>, dsp::kMaxTracks> eqEnabled_{};
    std::array<std::atomic<bool>, dsp::kMaxTracks> eqHpfEnabled_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> eqHpfFreqHz_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> eqLowGainDb_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> eqMidGainDb_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> eqMidFreqHz_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> eqHighGainDb_{};
    dsp::MasterLimiter masterLimiter_;
    std::atomic<bool> limiterEnabled_{false};
    std::atomic<float> limiterCeilingDb_{-0.3F};
    std::atomic<float> limiterReleaseMs_{80.0F};
    std::atomic<float> masterGainReductionDb_{0.0F};
    std::atomic<bool> fxResetRequested_{false};

    // Master reverb parameters are published through styleSnapshot_.
    std::array<std::atomic<float>, dsp::kMaxTracks> trackReverbSend_{};
    std::array<std::atomic<std::uint8_t>, dsp::kMaxTracks> trackRole_{};
    std::array<std::atomic<std::uint8_t>, dsp::kMaxTracks> trackM5KeysRole_{};
    std::atomic<float> unmaskReductionDb_{0.0F};

    // Spec 014 style preset parameters are published as one atomic POD snapshot
    // (double-buffered) instead of many loose atomics/arrays.
    dsp::StyleSnapshot styleSnapshot_;
    dsp::StyleSnapshotData currentStyleSnapshot_{};

    std::atomic<float> styleIntensity_{1.0F};
    std::atomic<bool> styleBypass_{false};

    std::array<std::atomic<float>, 2 * dsp::DynamicBiquadEQ::kMaxBands> styleDynamicReductionDb_{};
    std::array<std::atomic<float>, dsp::SidechainUnmasker::kMaxBands> styleUnmaskReductionDb_{};

    struct SpectrumFrame {
        std::array<float, kMaxCallbackFrames * 2> pcm{};
        std::int64_t stamp = 0;
        std::uint64_t epoch = 0;
        std::uint64_t generation = 0;
        std::int32_t track = -1;
        std::int32_t sampleRate = 0;
    };
    [[nodiscard]] bool isCurrentSpectrumFrame(const SpectrumFrame &frame) const noexcept;
    dsp::LatestPublication<SpectrumFrame> spectrumBuffer_;
    std::mutex spectrumReaderMutex_;
    std::size_t spectrumFramesFilled_ = 0; // Output callback only.
    std::int64_t spectrumNextFrame_ = 0;
    std::atomic<std::uint64_t> spectrumDroppedBlocks_{0};
    // Low byte is track + 1; upper bits advance on selection and invalidation.
    static constexpr std::uint64_t kSpectrumTrackMask = 0xff;
    static_assert(dsp::kMaxTracks < kSpectrumTrackMask);
    std::atomic<std::uint64_t> spectrumSelection_{0};
    std::array<float, kMaxCallbackFrames * 2> analysisTrackBuffer_{};
    std::atomic<std::uint64_t> spectrumPublishedBlocks_{0};
    std::atomic<std::uint64_t> spectrumComputedBlocks_{0};
    std::atomic<std::uint64_t> reductionUpdateBlocks_{0};
    dsp::ReductionPublication reductionPublication_{};
    std::array<float, kMaxCallbackFrames * 2> reverbSendBuffer_{};
    dsp::SignalPath signalPath_{};

    // Spec 013: lock-free reference tone generator state.
    struct ReferenceToneCommand {
        float frequency = 0.0F;
        std::int32_t frames = 0;
    };
    dsp::LatestPublication<ReferenceToneCommand> refToneCommand_;
    ReferenceToneCommand activeRefTone_{};
    std::int32_t refToneFramesRemaining_ = 0;
    float refTonePhase_ = 0.0F;
    bool allowDuplicatedCapture_ = false;
    dsp::InputSource recordingSource_ = dsp::InputSource::MonoIn1;
    std::uint16_t recordingChannels_ = 1;
    std::string inputStreamDiagnostics_ = "Input stream not opened";
    std::string outputStreamDiagnostics_ = "Output stream not opened";
    std::string recordingError_;

    // Last member: joins its M5 worker before any other engine members are destroyed.
    dsp::m5::M5RenderCoordinator m5Coordinator_;
};

} // namespace daw
