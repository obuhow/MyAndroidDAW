#pragma once

#include <cstring>
#include <oboe/Oboe.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "dsp/InputRouter.h"
#include "dsp/Metronome.h"
#include "dsp/Mixer.h"
#include "dsp/RingBuffer.h"
#include "dsp/TempoGrid.h"

namespace daw {

static_assert(std::atomic<float>::is_always_lock_free,
              "Realtime input peak meters must use lock-free float atomics");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Realtime xrun/duplication counters must use lock-free atomics");
static_assert(std::atomic<std::int64_t>::is_always_lock_free,
              "Realtime transport playhead must use lock-free 64-bit atomics");

class AudioEngine final : public oboe::AudioStreamDataCallback,
                          public oboe::AudioStreamErrorCallback {
  public:
    AudioEngine();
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

    // --- Spec 005: multi-track session ------------------------------------------------
    // Loads (or clears) a track clip. This call performs the WAV file I/O and is only
    // accepted while the transport is stopped; the realtime callback only reads the
    // prepared PCM buffer. startFrame/trimStartFrames/lengthFrames are in frames.
    bool setTrackClip(std::int32_t trackIndex, const std::string &wavPath, std::int64_t startFrame,
                      std::int64_t trimStartFrames, std::int64_t lengthFrames);
    void clearTrackClip(std::int32_t trackIndex);
    void setTrackMixParams(std::int32_t trackIndex, float gain, float pan, bool muted,
                           bool solo) noexcept;
    void setMasterGain(float gain) noexcept;
    [[nodiscard]] std::array<float, dsp::kMaxTracks> trackPeaks() const noexcept;

    // --- Spec 004: studio transport -------------------------------------------------
    // Starts the output stream even when no WAV take exists yet, so the metronome and
    // the playhead are live from the first second of the session.
    bool startTransport();
    void stopTransport();
    void rewindTransport();
    void setMetronomeEnabled(bool enabled) noexcept;
    [[nodiscard]] bool isMetronomeEnabled() const noexcept;
    void setBpm(double bpm);
    [[nodiscard]] double bpm() const noexcept;
    void setTimeSignature(int numerator, int denominator);
    void setMetronomeGain(float gain) noexcept;
    void setMasterGainDb(float gainDb) noexcept;
    [[nodiscard]] std::int64_t playheadFrames() const noexcept;
    [[nodiscard]] std::int64_t recordedFrames() const noexcept;
    [[nodiscard]] std::array<std::int32_t, 3> barBeatTick() const;
    [[nodiscard]] std::array<float, 2> masterPeaks() const noexcept;
    [[nodiscard]] bool isTransportActive() const noexcept;
    [[nodiscard]] bool hasOutputStreamError() const noexcept;

    [[nodiscard]] float rawInputPeakLeft() const noexcept;
    [[nodiscard]] float rawInputPeakRight() const noexcept;
    [[nodiscard]] float routedPeak() const noexcept;
    [[nodiscard]] float channelDifference() const noexcept;
    [[nodiscard]] bool channelDuplicationDetected() const noexcept;
    [[nodiscard]] static float channelIndependenceSelfTest() noexcept;
    [[nodiscard]] std::string inputStreamDiagnostics() const;
    [[nodiscard]] std::string recordingError() const;
    [[nodiscard]] double estimatedLatencyMs();
    [[nodiscard]] std::uint64_t captureOverrunCount() const noexcept;
    [[nodiscard]] std::uint64_t playbackUnderrunCount() const noexcept;
    [[nodiscard]] bool isRecordingActive() const noexcept;
    [[nodiscard]] bool isPlaybackActive() const noexcept;
    void setManualLatencyOffsetMs(float offsetMs) noexcept;

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream *stream, void *audioData,
                                          int32_t numFrames) override;
    void onErrorAfterClose(oboe::AudioStream *stream, oboe::Result error) override;

  private:
    static constexpr std::size_t kMaxCallbackFrames = 4096;
    static constexpr std::size_t kCaptureCapacity = 1U << 20U;
    static constexpr float kChannelProbePeakThreshold = 0.003F;
    static constexpr float kChannelDuplicateThreshold = 0.02F;
    static constexpr std::uint64_t kDuplicatedBlocksToFail = 8U;
    static constexpr std::int32_t kDefaultOutputSampleRate = 48000;
    static constexpr float kMaxMasterGainDb = 12.0F;

    // Fully prepared clip of one track. The control thread fills it before the transport
    // starts; the audio callback only reads it through a TrackBufferView.
    struct TrackClip {
        std::vector<float> samples;
        std::string wavPath;
        std::uint32_t sampleRate = 0;
        std::uint16_t channels = 0;
        std::size_t totalFrames = 0;
        std::size_t startFrame = 0;
        std::size_t trimStartFrames = 0;
        std::size_t lengthFrames = 0;
        bool loaded = false;
    };

    bool startRecordingLocked(const std::string &filePath, dsp::InputSource source,
                              std::int32_t inputDeviceId, std::int32_t captureProfile,
                              bool allowDuplicatedCapture, std::int32_t trackIndex,
                              std::int64_t startFrame);
    void stopRecordingLocked();
    bool startPlaybackLocked(const std::string &filePath);
    void stopPlaybackLocked();

    // Spec 004/005 transport helpers. The transport owns the Oboe output stream: it mixes
    // the prepared track clips and the metronome click.
    bool startTransportLocked();
    void stopTransportLocked();
    void rewindTransportLocked();
    bool openTransportOutputLocked(std::int32_t sampleRate);
    bool loadTrackClipLocked(std::int32_t trackIndex, const std::string &wavPath,
                             std::int64_t startFrame, std::int64_t trimStartFrames,
                             std::int64_t lengthFrames);
    void clearTrackClipLocked(std::int32_t trackIndex) noexcept;
    [[nodiscard]] std::int32_t loadedTrackSampleRateLocked() const noexcept;

    void publishWorkerResult(bool succeeded) noexcept;
    bool waitForWorkerResult();
    oboe::Result openInputStream(std::int32_t deviceId, std::int32_t captureProfile);
    oboe::Result openOutputStream(std::int32_t sampleRate);
    void closeInputStream() noexcept;
    void closeOutputStream() noexcept;

    enum class WorkerMode { None, Recording };
    enum class RecordingFailure : std::uint8_t { None, ChannelDuplication };
    static_assert(std::atomic<RecordingFailure>::is_always_lock_free,
                  "Realtime recording failure state must be lock-free");

    mutable std::mutex controlMutex_;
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
    std::atomic<bool> playbackActive_{false};
    std::atomic<bool> inputStreamError_{false};
    std::atomic<bool> outputStreamError_{false};
    std::atomic<float> rawInputPeakLeft_{0.0F};
    std::atomic<float> rawInputPeakRight_{0.0F};
    std::atomic<float> routedPeak_{0.0F};
    std::atomic<float> channelDifference_{0.0F};
    std::atomic<std::uint64_t> duplicatedChannelBlocks_{0};
    std::atomic<std::uint64_t> captureOverrunCount_{0};
    std::atomic<std::uint64_t> playbackUnderrunCount_{0};
    std::atomic<float> manualLatencyOffsetMs_{0.0F};

    // Spec 004/005: realtime transport state. Every value below is exchanged with the
    // audio thread through lock-free atomics only.
    dsp::Metronome metronome_;
    dsp::TempoGrid tempoGrid_{static_cast<double>(kDefaultOutputSampleRate), dsp::kDefaultBpm,
                              dsp::TimeSignature{}};
    std::atomic<std::int64_t> playheadFrames_{0};
    std::atomic<std::int64_t> recordedFrames_{0};
    std::atomic<bool> isPlaying_{false};
    std::atomic<float> masterPeakLeft_{0.0F};
    std::atomic<float> masterPeakRight_{0.0F};
    std::atomic<float> masterGainLinear_{1.0F};
    std::atomic<std::int32_t> recordingTrackIndex_{0};

    // Track clips are prepared by the control thread and read by the audio callback.
    // Modification is only allowed while the transport is stopped.
    std::array<TrackClip, dsp::kMaxTracks> trackClips_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> trackGain_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> trackPan_{};
    std::array<std::atomic<bool>, dsp::kMaxTracks> trackMuted_{};
    std::array<std::atomic<bool>, dsp::kMaxTracks> trackSolo_{};
    std::array<std::atomic<float>, dsp::kMaxTracks> trackPeak_{};

    dsp::InputSource recordingSource_ = dsp::InputSource::MonoIn1;
    bool allowDuplicatedCapture_ = false;
    std::uint16_t recordingChannels_ = 1;
    std::string inputStreamDiagnostics_ = "Input stream not opened";
    std::string recordingError_;
};

} // namespace daw
