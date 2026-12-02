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

#include "dsp/InputRouter.h"
#include "dsp/RingBuffer.h"

namespace daw {

static_assert(std::atomic<float>::is_always_lock_free,
              "Realtime input peak meters must use lock-free float atomics");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Realtime xrun/duplication counters must use lock-free atomics");

class AudioEngine final : public oboe::AudioStreamDataCallback,
                          public oboe::AudioStreamErrorCallback {
  public:
    AudioEngine();
    ~AudioEngine() override;

    AudioEngine(const AudioEngine &) = delete;
    AudioEngine &operator=(const AudioEngine &) = delete;

    bool startRecording(const std::string &filePath, dsp::InputSource source,
                        std::int32_t inputDeviceId, std::int32_t captureProfile,
                        bool allowDuplicatedCapture);
    void stopRecording();
    bool startPlayback(const std::string &filePath);
    void stopPlayback();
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
    static constexpr std::size_t kPlaybackCapacity = 1U << 18U;
    static constexpr float kChannelProbePeakThreshold = 0.003F;
    static constexpr float kChannelDuplicateThreshold = 0.02F;
    static constexpr std::uint64_t kDuplicatedBlocksToFail = 8U;

    bool startRecordingLocked(const std::string &filePath, dsp::InputSource source,
                              std::int32_t inputDeviceId, std::int32_t captureProfile,
                              bool allowDuplicatedCapture);
    void stopRecordingLocked();
    bool startPlaybackLocked(const std::string &filePath);
    void stopPlaybackLocked();
    void publishWorkerResult(bool succeeded) noexcept;
    bool waitForWorkerResult();
    oboe::Result openInputStream(std::int32_t deviceId, std::int32_t captureProfile);
    oboe::Result openOutputStream(std::int32_t sampleRate);
    void closeInputStream() noexcept;
    void closeOutputStream() noexcept;

    enum class WorkerMode { None, Recording, Playback };
    enum class RecordingFailure : std::uint8_t { None, ChannelDuplication };
    static_assert(std::atomic<RecordingFailure>::is_always_lock_free,
                  "Realtime recording failure state must be lock-free");

    mutable std::mutex controlMutex_;
    std::shared_ptr<oboe::AudioStream> inputStream_;
    std::shared_ptr<oboe::AudioStream> outputStream_;
    std::thread workerThread_;
    WorkerMode workerMode_ = WorkerMode::None;

    dsp::SpscRingBuffer<float> captureBuffer_{kCaptureCapacity};
    dsp::SpscRingBuffer<float> playbackBuffer_{kPlaybackCapacity};
    std::array<float, kMaxCallbackFrames * 2> callbackScratch_{};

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
    std::atomic<std::uint16_t> playbackChannels_{2};
    std::atomic<std::int32_t> playbackSampleRate_{0};

    dsp::InputSource recordingSource_ = dsp::InputSource::MonoIn1;
    bool allowDuplicatedCapture_ = false;
    std::uint16_t recordingChannels_ = 1;
    std::string inputStreamDiagnostics_ = "Input stream not opened";
    std::string recordingError_;
};

} // namespace daw
