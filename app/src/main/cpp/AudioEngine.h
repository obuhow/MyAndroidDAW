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

class AudioEngine final : public oboe::AudioStreamDataCallback,
                          public oboe::AudioStreamErrorCallback {
  public:
    AudioEngine();
    ~AudioEngine() override;

    AudioEngine(const AudioEngine &) = delete;
    AudioEngine &operator=(const AudioEngine &) = delete;

    bool startRecording(const std::string &filePath, dsp::InputSource source);
    void stopRecording();
    bool startPlayback(const std::string &filePath);
    void stopPlayback();
    void setInputDeviceId(std::int32_t deviceId);

    [[nodiscard]] float inputPeak() const noexcept;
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

    bool startRecordingLocked(const std::string &filePath, dsp::InputSource source);
    void stopRecordingLocked();
    bool startPlaybackLocked(const std::string &filePath);
    void stopPlaybackLocked();
    void publishWorkerResult(bool succeeded) noexcept;
    bool waitForWorkerResult();
    oboe::Result openInputStream(std::int32_t deviceId);
    oboe::Result openOutputStream(std::int32_t sampleRate);
    void closeInputStream() noexcept;
    void closeOutputStream() noexcept;

    enum class WorkerMode { None, Recording, Playback };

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
    std::atomic<bool> playbackActive_{false};
    std::atomic<bool> inputStreamError_{false};
    std::atomic<bool> outputStreamError_{false};
    std::atomic<float> inputPeak_{0.0F};
    std::atomic<std::uint64_t> captureOverrunCount_{0};
    std::atomic<std::uint64_t> playbackUnderrunCount_{0};
    std::atomic<float> manualLatencyOffsetMs_{0.0F};
    std::atomic<std::uint16_t> playbackChannels_{2};
    std::atomic<std::int32_t> playbackSampleRate_{0};

    dsp::InputSource recordingSource_ = dsp::InputSource::MonoIn1;
    std::uint16_t recordingChannels_ = 1;
    std::int32_t inputDeviceId_ = oboe::kUnspecified;
};

} // namespace daw
