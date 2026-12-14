#pragma once

#include <cstdint>
#include <ctime>
#include <memory>
#include <mutex>
#include <optional>

namespace oboe {
constexpr int kUnspecified = 0;
enum class Direction { Input, Output };
enum class AudioApi { AAudio, OpenSLES, Unspecified };
enum class AudioFormat { Float, I16, I24, I32, Unspecified };
enum class SharingMode { Exclusive, Shared };
enum class PerformanceMode { None, LowLatency, PowerSaving };
enum class ChannelMask { Unspecified, FrontLeft, FrontRight, Stereo };
enum class InputPreset {
    Generic,
    Camcorder,
    Unprocessed,
    VoiceRecognition,
    VoiceCommunication,
    VoicePerformance
};
enum class Result { OK, ErrorDisconnected };
enum class DataCallbackResult { Continue, Stop };

class AudioStream;
struct AudioStreamDataCallback {
    virtual ~AudioStreamDataCallback() = default;
    virtual DataCallbackResult onAudioReady(AudioStream *, void *, std::int32_t) = 0;
};
struct AudioStreamErrorCallback {
    virtual ~AudioStreamErrorCallback() = default;
    virtual void onErrorBeforeClose(AudioStream *, Result) {}
    virtual void onErrorAfterClose(AudioStream *, Result) = 0;
};

// Only the device boundary is faked. Tests issue actual AudioEngine commands
// and drive its production callback with explicit blocks.
struct AudioStream {
    static inline void (*beforeOutputStartCompletion)() = nullptr;
    struct Timestamp {
        std::int64_t position;
        std::int64_t timestamp;
    };
    Direction direction = Direction::Output;
    AudioApi api = AudioApi::AAudio;
    AudioFormat format = AudioFormat::Float;
    SharingMode sharing = SharingMode::Shared;
    PerformanceMode performance = PerformanceMode::None;
    ChannelMask mask = ChannelMask::Stereo;
    InputPreset preset = InputPreset::Generic;
    int rate = 48000;
    int channels = 2;
    int device = 1;
    bool channelConversion = false;
    bool formatConversion = false;
    bool started = false;
    bool failStart = false;
    bool serializeOutputStop = true;
    int starts = 0;
    int closes = 0;
    std::int64_t appFrames = 0;
    AudioStreamDataCallback *callback = nullptr;
    std::shared_ptr<AudioStreamDataCallback> dataCallbackOwner;
    std::shared_ptr<AudioStreamErrorCallback> errorCallbackOwner;
    std::optional<Timestamp> timestamp;
    std::optional<std::int32_t> xruns{0};
    std::shared_ptr<std::mutex> outputCallbackMutex = std::make_shared<std::mutex>();

    auto getDirection() const { return direction; }
    auto getAudioApi() const { return api; }
    auto getFormat() const { return format; }
    auto getHardwareFormat() const { return format; }
    auto getSharingMode() const { return sharing; }
    auto getPerformanceMode() const { return performance; }
    auto getChannelMask() const { return mask; }
    auto getInputPreset() const { return preset; }
    auto getSampleRate() const { return rate; }
    auto getChannelCount() const { return channels; }
    auto getHardwareChannelCount() const { return channels; }
    auto getDeviceId() const { return device; }
    auto isFormatConversionAllowed() const { return formatConversion; }
    auto isChannelConversionAllowed() const { return channelConversion; }
    auto getFramesPerBurst() const { return 192; }
    auto getTimestamp(clockid_t) const { return timestamp; }
    std::optional<double> calculateLatencyMillis() const { return std::nullopt; }
    auto getFramesRead() const { return appFrames; }
    auto getFramesWritten() const { return appFrames; }
    auto getXRunCount() const { return xruns; }
    auto setBufferSizeInFrames(int size) { return size; }
    Result requestStart() {
        if (failStart)
            return Result::ErrorDisconnected;
        started = true;
        ++starts;
        if (direction == Direction::Output && beforeOutputStartCompletion)
            beforeOutputStartCompletion();
        return Result::OK;
    }
    Result requestStop() {
        std::unique_lock lock(*outputCallbackMutex, std::defer_lock);
        if (direction == Direction::Output && serializeOutputStop)
            lock.lock();
        started = false;
        return Result::OK;
    }
    Result close() {
        ++closes;
        return requestStop();
    }
    void process(float *samples, std::int32_t frames) {
        std::unique_lock lock(*outputCallbackMutex, std::defer_lock);
        if (direction == Direction::Output)
            lock.lock();
        callback->onAudioReady(this, samples, frames);
        appFrames += frames;
    }
};
} // namespace oboe
