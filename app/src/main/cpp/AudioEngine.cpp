#include "AudioEngine.h"

#include <oboe/AudioStreamBuilder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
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

const char *inputSourceName(dsp::InputSource source) noexcept {
    switch (source) {
    case dsp::InputSource::MonoIn1:
        return "MonoIn1";
    case dsp::InputSource::MonoIn2:
        return "MonoIn2";
    case dsp::InputSource::StereoIn12:
        return "StereoIn12";
    }
    return "Unknown";
}

const char *audioApiName(oboe::AudioApi api) noexcept {
    switch (api) {
    case oboe::AudioApi::AAudio:
        return "AAudio";
    case oboe::AudioApi::OpenSLES:
        return "OpenSL";
    default:
        return "Unspecified/Other";
    }
}

const char *sharingModeName(oboe::SharingMode mode) noexcept {
    switch (mode) {
    case oboe::SharingMode::Exclusive:
        return "Exclusive";
    case oboe::SharingMode::Shared:
        return "Shared";
    default:
        return "Unspecified";
    }
}

const char *channelMaskName(oboe::ChannelMask mask) noexcept {
    switch (mask) {
    case oboe::ChannelMask::FrontLeft:
        return "Mono/FrontLeft";
    case oboe::ChannelMask::FrontRight:
        return "FrontRight";
    case oboe::ChannelMask::Stereo:
        return "Stereo";
    case oboe::ChannelMask::Unspecified:
        return "Unspecified";
    default:
        return "Other";
    }
}

const char *audioFormatName(oboe::AudioFormat format) noexcept {
    switch (format) {
    case oboe::AudioFormat::I16:
        return "I16";
    case oboe::AudioFormat::Float:
        return "Float";
    case oboe::AudioFormat::I24:
        return "I24";
    case oboe::AudioFormat::I32:
        return "I32";
    default:
        return "Unspecified/Other";
    }
}

const char *performanceModeName(oboe::PerformanceMode mode) noexcept {
    switch (mode) {
    case oboe::PerformanceMode::None:
        return "None";
    case oboe::PerformanceMode::PowerSaving:
        return "PowerSaving";
    case oboe::PerformanceMode::LowLatency:
        return "LowLatency";
    default:
        return "Unspecified";
    }
}

const char *inputPresetName(oboe::InputPreset preset) noexcept {
    switch (preset) {
    case oboe::InputPreset::Generic:
        return "Generic";
    case oboe::InputPreset::Camcorder:
        return "Camcorder";
    case oboe::InputPreset::VoiceRecognition:
        return "VoiceRecognition";
    case oboe::InputPreset::VoiceCommunication:
        return "VoiceCommunication";
    case oboe::InputPreset::Unprocessed:
        return "Unprocessed";
    case oboe::InputPreset::VoicePerformance:
        return "VoicePerformance";
    default:
        return "Unspecified/Other";
    }
}

struct ChannelIndependenceSums {
    float diffSum = 0.0F;
    float absSum = 0.0F;
};

// Single source of truth for the L/R metric: the realtime callback AND the
// in-app self-test both go through these two functions.
ChannelIndependenceSums accumulateChannelIndependence(const float *interleaved,
                                                      std::size_t frames) noexcept {
    ChannelIndependenceSums sums{};
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const float left = interleaved[frame * 2];
        const float right = interleaved[frame * 2 + 1];
        sums.diffSum += std::abs(left - right);
        sums.absSum += std::abs(left) + std::abs(right);
    }
    return sums;
}

float channelIndependence(ChannelIndependenceSums sums) noexcept {
    return sums.absSum > 0.0F ? sums.diffSum / sums.absSum : 0.0F;
}
} // namespace

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    stopPlaybackLocked();
    stopRecordingLocked();
}

bool AudioEngine::startRecording(const std::string &filePath, dsp::InputSource source,
                                 std::int32_t inputDeviceId, std::int32_t captureProfile,
                                 bool allowDuplicatedCapture) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return startRecordingLocked(filePath, source, inputDeviceId, captureProfile,
                                allowDuplicatedCapture);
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

bool AudioEngine::startRecordingLocked(const std::string &filePath, dsp::InputSource source,
                                       std::int32_t inputDeviceId, std::int32_t captureProfile,
                                       bool allowDuplicatedCapture) {
    const std::int32_t requestedDeviceId = inputDeviceId == 0 ? oboe::kUnspecified : inputDeviceId;
    stopPlaybackLocked();
    stopRecordingLocked();
    captureBuffer_.reset();
    rawInputPeakLeft_.store(0.0F, std::memory_order_relaxed);
    rawInputPeakRight_.store(0.0F, std::memory_order_relaxed);
    routedPeak_.store(0.0F, std::memory_order_relaxed);
    channelDifference_.store(0.0F, std::memory_order_relaxed);
    duplicatedChannelBlocks_.store(0, std::memory_order_relaxed);
    recordingError_.clear();
    inputStreamDiagnostics_ = "Input stream not opened";
    recordingSource_ = source;
    allowDuplicatedCapture_ = allowDuplicatedCapture;
    recordingChannels_ = channelsFor(source);
    recordingFailure_.store(RecordingFailure::None, std::memory_order_relaxed);
    captureOverrunCount_.store(0, std::memory_order_relaxed);
    inputStreamError_.store(false, std::memory_order_relaxed);

    const oboe::Result openResult = openInputStream(requestedDeviceId, captureProfile);
    if (openResult != oboe::Result::OK || !inputStream_) {
        recordingError_ = "Could not open input stream (Oboe result " +
                          std::to_string(static_cast<int>(openResult)) + ")";
        closeInputStream();
        return false;
    }
    const oboe::ChannelMask inputMask = inputStream_->getChannelMask();
    const std::int32_t actualChannels = inputStream_->getChannelCount();
    const std::int32_t actualDeviceId = inputStream_->getDeviceId();
    const std::int32_t actualSampleRate = inputStream_->getSampleRate();
    const oboe::AudioApi actualApi = inputStream_->getAudioApi();
    const oboe::SharingMode actualSharingMode = inputStream_->getSharingMode();
    const std::int32_t actualFramesPerBurst = inputStream_->getFramesPerBurst();
    const std::int32_t hardwareChannels = inputStream_->getHardwareChannelCount();
    const std::string hardwareChannelsText =
        hardwareChannels > 0 ? std::to_string(hardwareChannels) : "n/a";
    inputStreamDiagnostics_ =
        "Device ID=" + std::to_string(actualDeviceId) + " · API=" + audioApiName(actualApi) +
        " · Source=" + inputSourceName(source) + " · Channels=" + std::to_string(actualChannels) +
        " · HardwareChannels=" + hardwareChannelsText +
        " · SampleRate=" + std::to_string(actualSampleRate) +
        " · SharingMode=" + sharingModeName(actualSharingMode) +
        " · FramesPerBurst=" + std::to_string(actualFramesPerBurst) +
        " · ChannelMask=" + channelMaskName(inputMask) + " · ChannelConversion=" +
        (inputStream_->isChannelConversionAllowed() ? "Allowed" : "Forbidden") +
        " · FormatConversion=" +
        (inputStream_->isFormatConversionAllowed() ? "Allowed" : "Forbidden") +
        " · Format=" + audioFormatName(inputStream_->getFormat()) +
        " · HardwareFormat=" + audioFormatName(inputStream_->getHardwareFormat()) +
        " · PerformanceMode=" + performanceModeName(inputStream_->getPerformanceMode()) +
        " · Profile=" + std::to_string(captureProfile) +
        " · InputPreset=" + inputPresetName(inputStream_->getInputPreset()) +
        " · DuplicateOverride=" + (allowDuplicatedCapture ? "Allowed" : "Forbidden");

    if (actualChannels != 2) {
        recordingError_ = "Stream opened with " + std::to_string(actualChannels) +
                          " channel(s) instead of 2 (Stereo USB required); "
                          "per-input channel isolation cannot be guaranteed";
        closeInputStream();
        return false;
    }
    if (requestedDeviceId != oboe::kUnspecified && actualDeviceId != requestedDeviceId) {
        recordingError_ = "Opened device ID " + std::to_string(actualDeviceId) +
                          " instead of requested input device ID " +
                          std::to_string(requestedDeviceId);
        closeInputStream();
        return false;
    }
    if (inputStream_->getFormat() != oboe::AudioFormat::Float || actualSampleRate <= 0) {
        recordingError_ = "Input stream format or sample rate is unsupported";
        closeInputStream();
        return false;
    }
    if (actualApi == oboe::AudioApi::AAudio) {
        // Mono In 1/2 are selected in software from the stereo USB pair. If the
        // HAL cannot preserve a real stereo mask there is no way to recover the
        // missing channel, so refuse the route instead of recording a duplicated one.
        if (inputMask != oboe::ChannelMask::Stereo) {
            recordingError_ = "Input channel mask is " + std::string(channelMaskName(inputMask)) +
                              ", not Stereo; Mono In 1/2 isolation cannot be guaranteed";
            closeInputStream();
            return false;
        }
        if (hardwareChannels > 0 && hardwareChannels < actualChannels) {
            recordingError_ = "Hardware delivers " + std::to_string(hardwareChannels) +
                              " channel(s) while Oboe reports " + std::to_string(actualChannels) +
                              "; Android HAL is duplicating the capture instead of "
                              "providing independent input channels";
            closeInputStream();
            return false;
        }
    }

    const auto sampleRate = static_cast<std::uint32_t>(actualSampleRate);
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
        while ((recordingActive_.load(std::memory_order_acquire) ||
                captureBuffer_.availableToRead() > 0) &&
               recordingFailure_.load(std::memory_order_acquire) == RecordingFailure::None) {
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
        if (recordingFailure_.load(std::memory_order_acquire) != RecordingFailure::None) {
            // A failed capture must not leave a playable take behind: the WAV would
            // contain the wrong input even though the UI reports an error.
            static_cast<void>(std::remove(filePath.c_str()));
        }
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
    rawInputPeakLeft_.store(0.0F, std::memory_order_relaxed);
    rawInputPeakRight_.store(0.0F, std::memory_order_relaxed);
    routedPeak_.store(0.0F, std::memory_order_relaxed);
    channelDifference_.store(0.0F, std::memory_order_relaxed);
    duplicatedChannelBlocks_.store(0, std::memory_order_relaxed);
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

oboe::Result AudioEngine::openInputStream(std::int32_t deviceId, std::int32_t captureProfile) {
    // BUG-001 diagnostics: the vendor HAL (Qualcomm PAL) enables an EC chain on
    // MIC-source deep-buffer capture streams and duplicates the channel. P4-P7
    // probe whether a different input source avoids that processing; all other
    // stream parameters stay identical to the P0 reference profile.
    oboe::InputPreset inputPreset = oboe::InputPreset::Generic;
    switch (captureProfile) {
    case 4:
        inputPreset = oboe::InputPreset::Unprocessed;
        break;
    case 5:
        inputPreset = oboe::InputPreset::Camcorder;
        break;
    case 6:
        inputPreset = oboe::InputPreset::VoiceRecognition;
        break;
    case 7:
        inputPreset = oboe::InputPreset::VoicePerformance;
        break;
    default:
        break;
    }

    oboe::AudioStreamBuilder builder;
    // Common: float callback, but let Oboe open the USB device's NATIVE PCM format
    // and convert to float. A real stereo pair is required: Mono In 1/2 are selected
    // from that pair in software, so a mono/downmixed HAL cannot provide isolation.
    builder.setDirection(oboe::Direction::Input)
        ->setFormat(oboe::AudioFormat::Float)
        ->setFormatConversionAllowed(true)
        ->setSampleRate(48000)
        ->setChannelConversionAllowed(false)
        ->setDeviceId(deviceId)
        ->setInputPreset(inputPreset)
        ->setDataCallback(this)
        ->setErrorCallback(this);

    if (captureProfile == 2) {
        // OpenSL ES has no channel-mask API. Kept only for A/B diagnostics.
        builder.setAudioApi(oboe::AudioApi::OpenSLES)
            ->setSharingMode(oboe::SharingMode::Shared)
            ->setPerformanceMode(oboe::PerformanceMode::None)
            ->setChannelCount(2);
        return builder.openStream(inputStream_);
    }

    builder.setChannelMask(oboe::ChannelMask::Stereo);
    switch (captureProfile) {
    case 1: // Native PCM -> float, still request the low-latency/exclusive path.
        builder.setSharingMode(oboe::SharingMode::Exclusive)
            ->setPerformanceMode(oboe::PerformanceMode::LowLatency);
        break;
    case 3: // Previous build config, kept for A/B comparison on the same APK.
        builder.setSharingMode(oboe::SharingMode::Exclusive)
            ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
            ->setFormatConversionAllowed(false);
        break;
    case 4: // Source-override probes; stream config identical to P0.
    case 5:
    case 6:
    case 7:
    default: // 0: native PCM -> float without forcing LowLatency/Exclusive.
        builder.setSharingMode(oboe::SharingMode::Shared)
            ->setPerformanceMode(oboe::PerformanceMode::None);
        break;
    }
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
        float rawPeakLeft = 0.0F;
        float rawPeakRight = 0.0F;
        float routedPeak = 0.0F;
        ChannelIndependenceSums channelSums{};
        while (offset < totalFrames) {
            const std::size_t frameCount = std::min(kMaxCallbackFrames, totalFrames - offset);
            const float *inputChunk = input + offset * 2;
            for (std::size_t frame = 0; frame < frameCount; ++frame) {
                rawPeakLeft = std::max(rawPeakLeft, std::abs(inputChunk[frame * 2]));
                rawPeakRight = std::max(rawPeakRight, std::abs(inputChunk[frame * 2 + 1]));
            }
            const auto chunkSums = accumulateChannelIndependence(inputChunk, frameCount);
            channelSums.diffSum += chunkSums.diffSum;
            channelSums.absSum += chunkSums.absSum;
            dsp::InputRouter::routeToInterleaved(inputChunk, frameCount, recordingSource_,
                                                 callbackScratch_.data(), recordingChannels_);
            const std::size_t sampleCount = frameCount * recordingChannels_;
            for (std::size_t i = 0; i < sampleCount; ++i) {
                routedPeak = std::max(routedPeak, std::abs(callbackScratch_[i]));
            }
            const std::size_t written = captureBuffer_.write(callbackScratch_.data(), sampleCount);
            if (written < sampleCount) {
                captureOverrunCount_.fetch_add(1, std::memory_order_relaxed);
            }
            offset += frameCount;
        }
        const float channelDifference = channelIndependence(channelSums);
        channelDifference_.store(channelDifference, std::memory_order_relaxed);
        const bool hasSignal = std::max(rawPeakLeft, rawPeakRight) > kChannelProbePeakThreshold;
        if (hasSignal && channelDifference < kChannelDuplicateThreshold) {
            if (duplicatedChannelBlocks_.load(std::memory_order_relaxed) <
                kDuplicatedBlocksToFail) {
                const std::uint64_t duplicatedBlocks =
                    duplicatedChannelBlocks_.fetch_add(1, std::memory_order_relaxed) + 1;
                if (duplicatedBlocks >= kDuplicatedBlocksToFail && !allowDuplicatedCapture_) {
                    // Fail closed: a duplicated USB capture cannot be separated in DSP.
                    // Stop the callback and let the writer discard the invalid take.
                    recordingFailure_.store(RecordingFailure::ChannelDuplication,
                                            std::memory_order_release);
                    recordingActive_.store(false, std::memory_order_release);
                }
            }
        } else {
            duplicatedChannelBlocks_.store(0, std::memory_order_relaxed);
        }
        rawInputPeakLeft_.store(rawPeakLeft, std::memory_order_relaxed);
        rawInputPeakRight_.store(rawPeakRight, std::memory_order_relaxed);
        routedPeak_.store(routedPeak, std::memory_order_relaxed);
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

float AudioEngine::rawInputPeakLeft() const noexcept {
    return rawInputPeakLeft_.load(std::memory_order_relaxed);
}

float AudioEngine::rawInputPeakRight() const noexcept {
    return rawInputPeakRight_.load(std::memory_order_relaxed);
}

float AudioEngine::routedPeak() const noexcept {
    return routedPeak_.load(std::memory_order_relaxed);
}

float AudioEngine::channelDifference() const noexcept {
    return channelDifference_.load(std::memory_order_relaxed);
}

bool AudioEngine::channelDuplicationDetected() const noexcept {
    return duplicatedChannelBlocks_.load(std::memory_order_relaxed) >= kDuplicatedBlocksToFail;
}

float AudioEngine::channelIndependenceSelfTest() noexcept {
    constexpr std::array<float, 8> kStereoProbe{0.5F, -0.5F, 0.25F, 0.75F, -0.8F, 0.2F, 0.0F, 1.0F};
    return channelIndependence(
        accumulateChannelIndependence(kStereoProbe.data(), kStereoProbe.size() / 2));
}

std::string AudioEngine::inputStreamDiagnostics() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return inputStreamDiagnostics_;
}

std::string AudioEngine::recordingError() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    if (recordingFailure_.load(std::memory_order_acquire) == RecordingFailure::ChannelDuplication) {
        return "Recording blocked: Android HAL delivers identical L/R samples, so Mono In 1/2 "
               "cannot be isolated. The invalid take was discarded.";
    }
    return recordingError_;
}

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
