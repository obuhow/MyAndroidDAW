#include "AudioEngine.h"

#include <oboe/AudioStreamBuilder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <limits>

#include "dsp/WavFile.h"

namespace daw {
namespace {
constexpr std::size_t kWorkerChunkFrames = 4096;
constexpr auto kWorkerSleep = std::chrono::milliseconds(2);

std::uint16_t channelsFor(dsp::InputSource source) noexcept {
    return source == dsp::InputSource::StereoIn12 ? 2 : 1;
}
} // namespace

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    stopPlaybackLocked();
    stopRecordingLocked();
}

bool AudioEngine::startRecording(const std::string &filePath, dsp::InputSource source) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return startRecordingLocked(filePath, source);
}

void AudioEngine::setInputDeviceId(std::int32_t deviceId) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    inputDeviceId_ = deviceId;
}

void AudioEngine::stopRecording() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    stopRecordingLocked();
}

bool AudioEngine::startPlayback(const std::string &filePath) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return startPlaybackLocked(filePath);
}

void AudioEngine::stopPlayback() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    stopPlaybackLocked();
}

bool AudioEngine::startRecordingLocked(const std::string &filePath, dsp::InputSource source) {
    stopPlaybackLocked();
    stopRecordingLocked();
    captureBuffer_.reset();
    inputPeak_.store(0.0F, std::memory_order_relaxed);
    recordingSource_ = source;
    recordingChannels_ = channelsFor(source);
    captureOverrunCount_.store(0, std::memory_order_relaxed);
    inputStreamError_.store(false, std::memory_order_relaxed);

    if (openInputStream(inputDeviceId_) != oboe::Result::OK || !inputStream_) {
        closeInputStream();
        return false;
    }
    const oboe::ChannelMask inputMask = inputStream_->getChannelMask();
    if (inputStream_->getFormat() != oboe::AudioFormat::Float ||
        inputStream_->getChannelCount() != 2 || inputStream_->getSampleRate() <= 0 ||
        (inputMask != oboe::ChannelMask::Unspecified && inputMask != oboe::ChannelMask::Stereo)) {
        closeInputStream();
        return false;
    }

    const auto sampleRate = static_cast<std::uint32_t>(inputStream_->getSampleRate());
    const auto channels = recordingChannels_;
    {
        std::lock_guard<std::mutex> workerLock(workerMutex_);
        workerReady_ = false;
        workerSucceeded_ = false;
    }
    recordingActive_.store(true, std::memory_order_release);
    workerThread_ = std::thread([this, filePath, sampleRate, channels]() {
        dsp::WavWriter writer;
        const bool opened = writer.open(filePath, sampleRate, channels, dsp::WavFormat::Pcm24);
        publishWorkerResult(opened);
        if (!opened) {
            return;
        }

        std::array<float, kWorkerChunkFrames * 2> buffer{};
        while (recordingActive_.load(std::memory_order_acquire) ||
               captureBuffer_.availableToRead() > 0) {
            const std::size_t sampleCount = captureBuffer_.read(buffer.data(), buffer.size());
            if (sampleCount == 0) {
                std::this_thread::sleep_for(kWorkerSleep);
                continue;
            }
            const std::size_t frameCount = sampleCount / channels;
            if (frameCount == 0 || !writer.writeFrames(buffer.data(), frameCount)) {
                recordingActive_.store(false, std::memory_order_release);
                break;
            }
        }
        static_cast<void>(writer.close());
    });
    workerMode_ = WorkerMode::Recording;

    if (!waitForWorkerResult()) {
        recordingActive_.store(false, std::memory_order_release);
        if (workerThread_.joinable())
            workerThread_.join();
        workerMode_ = WorkerMode::None;
        closeInputStream();
        return false;
    }

    if (inputStream_->requestStart() != oboe::Result::OK) {
        recordingActive_.store(false, std::memory_order_release);
        stopRecordingLocked();
        return false;
    }
    return true;
}

void AudioEngine::stopRecordingLocked() {
    recordingActive_.store(false, std::memory_order_release);
    closeInputStream();
    if (workerMode_ == WorkerMode::Recording) {
        if (workerThread_.joinable())
            workerThread_.join();
        workerMode_ = WorkerMode::None;
        captureBuffer_.reset();
    }
    inputPeak_.store(0.0F, std::memory_order_relaxed);
}

bool AudioEngine::startPlaybackLocked(const std::string &filePath) {
    stopPlaybackLocked();
    stopRecordingLocked();
    playbackBuffer_.reset();
    playbackUnderrunCount_.store(0, std::memory_order_relaxed);
    outputStreamError_.store(false, std::memory_order_relaxed);
    playbackActive_.store(false, std::memory_order_relaxed);
    playbackSampleRate_.store(0, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> workerLock(workerMutex_);
        workerReady_ = false;
        workerSucceeded_ = false;
    }
    workerThread_ = std::thread([this, filePath]() {
        dsp::WavReader reader;
        const bool opened = reader.open(filePath) &&
                            (reader.channels() == 1 || reader.channels() == 2) &&
                            reader.sampleRate() > 0;
        if (opened) {
            playbackChannels_.store(reader.channels(), std::memory_order_relaxed);
            playbackSampleRate_.store(static_cast<std::int32_t>(reader.sampleRate()),
                                      std::memory_order_relaxed);
        }
        publishWorkerResult(opened);
        if (!opened) {
            return;
        }

        std::array<float, kWorkerChunkFrames * 2> buffer{};
        while (!playbackActive_.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(kWorkerSleep);
        }
        while (playbackActive_.load(std::memory_order_acquire)) {
            const std::size_t frameCount = reader.readFrames(buffer.data(), kWorkerChunkFrames);
            if (frameCount == 0)
                break;
            const std::size_t sampleCount = frameCount * reader.channels();
            std::size_t written = 0;
            while (written < sampleCount && playbackActive_.load(std::memory_order_acquire)) {
                written += playbackBuffer_.write(buffer.data() + written, sampleCount - written);
                if (written < sampleCount)
                    std::this_thread::sleep_for(kWorkerSleep);
            }
        }
        reader.close();
    });
    workerMode_ = WorkerMode::Playback;

    if (!waitForWorkerResult()) {
        if (workerThread_.joinable())
            workerThread_.join();
        workerMode_ = WorkerMode::None;
        return false;
    }

    playbackActive_.store(true, std::memory_order_release);
    if (openOutputStream(playbackSampleRate_.load(std::memory_order_relaxed)) != oboe::Result::OK ||
        !outputStream_) {
        playbackActive_.store(false, std::memory_order_release);
        workerCondition_.notify_all();
        if (workerThread_.joinable())
            workerThread_.join();
        workerMode_ = WorkerMode::None;
        playbackBuffer_.reset();
        closeOutputStream();
        return false;
    }
    if (outputStream_->requestStart() != oboe::Result::OK) {
        playbackActive_.store(false, std::memory_order_release);
        workerCondition_.notify_all();
        closeOutputStream();
        if (workerThread_.joinable())
            workerThread_.join();
        workerMode_ = WorkerMode::None;
        playbackBuffer_.reset();
        return false;
    }
    return true;
}

void AudioEngine::stopPlaybackLocked() {
    playbackActive_.store(false, std::memory_order_release);
    workerCondition_.notify_all();
    closeOutputStream();
    if (workerMode_ == WorkerMode::Playback) {
        if (workerThread_.joinable())
            workerThread_.join();
        workerMode_ = WorkerMode::None;
        playbackBuffer_.reset();
    }
}

void AudioEngine::publishWorkerResult(bool succeeded) noexcept {
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        workerSucceeded_ = succeeded;
        workerReady_ = true;
    }
    workerCondition_.notify_all();
}

bool AudioEngine::waitForWorkerResult() {
    std::unique_lock<std::mutex> lock(workerMutex_);
    workerCondition_.wait(lock, [this]() { return workerReady_; });
    return workerSucceeded_;
}

oboe::Result AudioEngine::openInputStream(std::int32_t deviceId) {
    oboe::AudioStreamBuilder builder;
    builder.setDirection(oboe::Direction::Input)
        ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
        ->setSharingMode(oboe::SharingMode::Exclusive)
        ->setFormat(oboe::AudioFormat::Float)
        ->setChannelCount(2)
        ->setDeviceId(deviceId)
        ->setInputPreset(oboe::InputPreset::Unprocessed)
        ->setDataCallback(this)
        ->setErrorCallback(this);
    return builder.openStream(inputStream_);
}

oboe::Result AudioEngine::openOutputStream(std::int32_t sampleRate) {
    oboe::AudioStreamBuilder builder;
    builder.setDirection(oboe::Direction::Output)
        ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
        ->setFormat(oboe::AudioFormat::Float)
        ->setChannelCount(2)
        ->setSampleRate(sampleRate)
        ->setDataCallback(this)
        ->setErrorCallback(this);
    return builder.openStream(outputStream_);
}

void AudioEngine::closeInputStream() noexcept {
    if (inputStream_) {
        static_cast<void>(inputStream_->requestStop());
        static_cast<void>(inputStream_->close());
        inputStream_.reset();
    }
}

void AudioEngine::closeOutputStream() noexcept {
    if (outputStream_) {
        static_cast<void>(outputStream_->requestStop());
        static_cast<void>(outputStream_->close());
        outputStream_.reset();
    }
}

oboe::DataCallbackResult AudioEngine::onAudioReady(oboe::AudioStream *stream, void *audioData,
                                                   int32_t numFrames) {
    if (stream == nullptr || audioData == nullptr || numFrames <= 0) {
        return oboe::DataCallbackResult::Continue;
    }

    if (stream->getDirection() == oboe::Direction::Input) {
        if (!recordingActive_.load(std::memory_order_acquire) ||
            stream->getFormat() != oboe::AudioFormat::Float || stream->getChannelCount() != 2) {
            return oboe::DataCallbackResult::Continue;
        }

        const auto *input = static_cast<const float *>(audioData);
        const std::size_t totalFrames = static_cast<std::size_t>(numFrames);
        std::size_t offset = 0;
        float peak = 0.0F;
        while (offset < totalFrames) {
            const std::size_t frameCount = std::min(kMaxCallbackFrames, totalFrames - offset);
            dsp::InputRouter::routeToInterleaved(input + offset * 2, frameCount, recordingSource_,
                                                 callbackScratch_.data(), recordingChannels_);
            const std::size_t sampleCount = frameCount * recordingChannels_;
            for (std::size_t i = 0; i < sampleCount; ++i) {
                peak = std::max(peak, std::abs(callbackScratch_[i]));
            }
            const std::size_t written = captureBuffer_.write(callbackScratch_.data(), sampleCount);
            if (written < sampleCount) {
                captureOverrunCount_.fetch_add(1, std::memory_order_relaxed);
            }
            offset += frameCount;
        }
        inputPeak_.store(peak, std::memory_order_relaxed);
        return oboe::DataCallbackResult::Continue;
    }

    if (stream->getDirection() != oboe::Direction::Output) {
        return oboe::DataCallbackResult::Continue;
    }
    auto *output = static_cast<float *>(audioData);
    if (stream->getFormat() != oboe::AudioFormat::Float || stream->getChannelCount() != 2) {
        return oboe::DataCallbackResult::Continue;
    }
    if (!playbackActive_.load(std::memory_order_acquire)) {
        std::fill(output, output + static_cast<std::size_t>(numFrames) * 2, 0.0F);
        return oboe::DataCallbackResult::Continue;
    }

    const std::size_t totalFrames = static_cast<std::size_t>(numFrames);
    const std::uint16_t sourceChannels = playbackChannels_.load(std::memory_order_relaxed);
    std::size_t offset = 0;
    while (offset < totalFrames) {
        const std::size_t frameCount = std::min(kMaxCallbackFrames, totalFrames - offset);
        if (sourceChannels == 1) {
            const std::size_t framesRead =
                playbackBuffer_.read(callbackScratch_.data(), frameCount);
            for (std::size_t frame = 0; frame < framesRead; ++frame) {
                output[(offset + frame) * 2] = callbackScratch_[frame];
                output[(offset + frame) * 2 + 1] = callbackScratch_[frame];
            }
            std::fill(output + (offset + framesRead) * 2, output + (offset + frameCount) * 2, 0.0F);
            if (framesRead < frameCount) {
                playbackUnderrunCount_.fetch_add(1, std::memory_order_relaxed);
            }
        } else {
            const std::size_t samplesRead =
                playbackBuffer_.read(output + offset * 2, frameCount * 2);
            const std::size_t framesRead = samplesRead / 2;
            std::fill(output + (offset + framesRead) * 2, output + (offset + frameCount) * 2, 0.0F);
            if (framesRead < frameCount) {
                playbackUnderrunCount_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        offset += frameCount;
    }
    return oboe::DataCallbackResult::Continue;
}

void AudioEngine::onErrorAfterClose(oboe::AudioStream *stream, oboe::Result error) {
    static_cast<void>(error);
    if (stream == nullptr)
        return;
    if (stream->getDirection() == oboe::Direction::Input) {
        inputStreamError_.store(true, std::memory_order_release);
        recordingActive_.store(false, std::memory_order_release);
    } else {
        outputStreamError_.store(true, std::memory_order_release);
        playbackActive_.store(false, std::memory_order_release);
    }
    workerCondition_.notify_all();
}

float AudioEngine::inputPeak() const noexcept { return inputPeak_.load(std::memory_order_relaxed); }

std::uint64_t AudioEngine::captureOverrunCount() const noexcept {
    return captureOverrunCount_.load(std::memory_order_relaxed);
}

std::uint64_t AudioEngine::playbackUnderrunCount() const noexcept {
    return playbackUnderrunCount_.load(std::memory_order_relaxed);
}

bool AudioEngine::isRecordingActive() const noexcept {
    return recordingActive_.load(std::memory_order_acquire);
}

bool AudioEngine::isPlaybackActive() const noexcept {
    return playbackActive_.load(std::memory_order_acquire);
}

double AudioEngine::estimatedLatencyMs() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    const auto stream = outputStream_ ? outputStream_ : inputStream_;
    double estimate = 0.0;
    if (stream) {
        const auto latency = stream->calculateLatencyMillis();
        if (latency) {
            estimate = latency.value();
        } else {
            const auto timestamp = stream->getTimestamp(CLOCK_MONOTONIC);
            const std::int32_t sampleRate = stream->getSampleRate();
            timespec now{};
            if (timestamp && sampleRate > 0 && clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
                const std::int64_t nowNs =
                    static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000LL + now.tv_nsec;
                const std::int64_t elapsedNs = nowNs - timestamp.value().timestamp;
                if (elapsedNs >= 0) {
                    const std::int64_t elapsedFrames =
                        static_cast<std::int64_t>(sampleRate) * elapsedNs / 1'000'000'000LL;
                    const std::int64_t currentFrame = timestamp.value().position + elapsedFrames;
                    const std::int64_t latencyFrames =
                        stream->getDirection() == oboe::Direction::Output
                            ? stream->getFramesWritten() - currentFrame
                            : currentFrame - stream->getFramesRead();
                    if (latencyFrames >= 0) {
                        estimate = static_cast<double>(latencyFrames) * 1000.0 / sampleRate;
                    }
                }
            }
        }
    }
    return estimate + static_cast<double>(manualLatencyOffsetMs_.load(std::memory_order_relaxed));
}

void AudioEngine::setManualLatencyOffsetMs(float offsetMs) noexcept {
    manualLatencyOffsetMs_.store(std::clamp(offsetMs, -50.0F, 100.0F), std::memory_order_relaxed);
}

} // namespace daw
