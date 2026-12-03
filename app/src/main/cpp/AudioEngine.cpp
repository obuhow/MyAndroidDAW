#include "AudioEngine.h"

#include <oboe/AudioStreamBuilder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <utility>

#include <android/log.h>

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

constexpr float kPi = 3.14159265358979323846F;

std::pair<float, float> panGains(float pan) noexcept {
    const float theta = (std::clamp(pan, -1.0F, 1.0F) + 1.0F) * kPi / 4.0F;
    return {std::cos(theta), std::sin(theta)};
}

bool trackIsAudible(const dsp::TrackMixParams &params, bool anySolo) noexcept {
    return anySolo ? params.solo : !params.muted;
}
} // namespace

AudioEngine::AudioEngine() {
    for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
        trackGain_[track].store(1.0F, std::memory_order_relaxed);
        trackPan_[track].store(0.0F, std::memory_order_relaxed);
        trackMuted_[track].store(false, std::memory_order_relaxed);
        trackSolo_[track].store(false, std::memory_order_relaxed);
        trackPeak_[track].store(0.0F, std::memory_order_relaxed);
    }
}

AudioEngine::~AudioEngine() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    stopPlaybackLocked();
    stopRecordingLocked();
}

bool AudioEngine::startRecording(const std::string &filePath, dsp::InputSource source,
                                 std::int32_t inputDeviceId, std::int32_t captureProfile,
                                 bool allowDuplicatedCapture, std::int32_t trackIndex,
                                 std::int64_t startFrame) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return startRecordingLocked(filePath, source, inputDeviceId, captureProfile,
                                allowDuplicatedCapture, trackIndex, startFrame);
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
                                       bool allowDuplicatedCapture, std::int32_t trackIndex,
                                       std::int64_t startFrame) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        recordingError_ = "Invalid recording track index";
        return false;
    }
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
    recordedFrames_.store(0, std::memory_order_relaxed);
    inputStreamError_.store(false, std::memory_order_relaxed);
    recordingTrackIndex_.store(trackIndex, std::memory_order_relaxed);
    playheadFrames_.store(std::max<std::int64_t>(0, startFrame), std::memory_order_relaxed);
    metronome_.reset();
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }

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
    // Mark the target track as recording before the output stream starts: its previous
    // clip must not be audible while the new take is being captured.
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
            recordedFrames_.fetch_add(static_cast<std::int64_t>(frameCount),
                                      std::memory_order_relaxed);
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

    // Overdubbing monitor: mix every other track and the metronome while capturing. The
    // monitor runs at the capture sample rate, so the recorded frames line up with the
    // transport playhead one-to-one. The output stream is optional; a failure is reported
    // but must not block the capture.
    openTransportOutputLocked(static_cast<std::int32_t>(sampleRate));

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
    // The output stream only carries the metronome while the capture is running.
    closeOutputStream();
    isPlaying_.store(false, std::memory_order_release);
    rawInputPeakLeft_.store(0.0F, std::memory_order_relaxed);
    rawInputPeakRight_.store(0.0F, std::memory_order_relaxed);
    routedPeak_.store(0.0F, std::memory_order_relaxed);
    channelDifference_.store(0.0F, std::memory_order_relaxed);
    duplicatedChannelBlocks_.store(0, std::memory_order_relaxed);
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }
}

bool AudioEngine::startPlaybackLocked(const std::string &filePath) {
    // Legacy single-take entry point: load it as the first timeline track. The studio UI
    // drives the mixer through setTrackClip() and startTransport() instead.
    clearTrackClipLocked(0);
    if (!filePath.empty() && !loadTrackClipLocked(0, filePath, 0, 0, 0)) {
        return false;
    }
    return startTransportLocked();
}

void AudioEngine::stopPlaybackLocked() {
    playbackActive_.store(false, std::memory_order_release);
    isPlaying_.store(false, std::memory_order_release);
    workerCondition_.notify_all();
    closeOutputStream();
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }
}

bool AudioEngine::startTransport() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return startTransportLocked();
}

void AudioEngine::stopTransport() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    stopTransportLocked();
}

void AudioEngine::rewindTransport() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    rewindTransportLocked();
}

bool AudioEngine::startTransportLocked() {
    stopRecordingLocked();
    stopPlaybackLocked();
    playbackUnderrunCount_.store(0, std::memory_order_relaxed);
    outputStreamError_.store(false, std::memory_order_relaxed);
    playbackActive_.store(false, std::memory_order_relaxed);
    masterPeakLeft_.store(0.0F, std::memory_order_relaxed);
    masterPeakRight_.store(0.0F, std::memory_order_relaxed);
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }
    playheadFrames_.store(0, std::memory_order_relaxed);
    metronome_.reset();

    const std::int32_t sampleRate = loadedTrackSampleRateLocked();
    if (sampleRate <= 0) {
        recordingError_ = "Track clips use different sample rates; export or convert them first";
        return false;
    }
    if (!openTransportOutputLocked(sampleRate)) {
        return false;
    }

    bool anyLoaded = false;
    for (const auto &clip : trackClips_) {
        anyLoaded = anyLoaded || clip.loaded;
    }
    playbackActive_.store(anyLoaded, std::memory_order_release);
    return true;
}

void AudioEngine::stopTransportLocked() {
    stopRecordingLocked();
    stopPlaybackLocked();
    isPlaying_.store(false, std::memory_order_release);
}

void AudioEngine::rewindTransportLocked() {
    // The clips stay prepared in memory, so rewinding is just a transport-clock reset.
    playheadFrames_.store(0, std::memory_order_relaxed);
    metronome_.reset();
}

bool AudioEngine::openTransportOutputLocked(std::int32_t sampleRate) {
    closeOutputStream();
    if (openOutputStream(sampleRate) != oboe::Result::OK || !outputStream_) {
        closeOutputStream();
        outputStreamError_.store(true, std::memory_order_release);
        isPlaying_.store(false, std::memory_order_release);
        return false;
    }
    const auto actualSampleRate = outputStream_->getSampleRate();
    const std::int32_t actualChannels = outputStream_->getChannelCount();
    const oboe::AudioFormat actualFormat = outputStream_->getFormat();
    const std::int32_t actualFramesPerBurst = outputStream_->getFramesPerBurst();
    __android_log_print(
        ANDROID_LOG_INFO, "DAW",
        "Output stream: rate=%d channels=%d format=%s framesPerBurst=%d (requested rate=%d)",
        actualSampleRate, actualChannels, audioFormatName(actualFormat), actualFramesPerBurst,
        sampleRate);
    if (actualSampleRate != sampleRate || actualChannels != 2 ||
        actualFormat != oboe::AudioFormat::Float) {
        // Oboe converts between the callback contract (float/stereo) and the device, but
        // a mismatch is always worth seeing in logcat when chasing playback artefacts.
        __android_log_print(ANDROID_LOG_WARN, "DAW",
                            "Output stream differs from the requested transport format");
    }
    // Keep a safety margin of two bursts so HyperOS scheduler jitter cannot drain the
    // queue between callbacks: a starving stream underruns into constant crackle.
    if (actualFramesPerBurst > 0) {
        static_cast<void>(outputStream_->setBufferSizeInFrames(2 * actualFramesPerBurst));
    }
    const double preparedRate = actualSampleRate > 0
                                    ? static_cast<double>(actualSampleRate)
                                    : static_cast<double>(kDefaultOutputSampleRate);
    metronome_.prepare(preparedRate);
    tempoGrid_.setSampleRate(preparedRate);
    isPlaying_.store(true, std::memory_order_release);
    if (outputStream_->requestStart() != oboe::Result::OK) {
        closeOutputStream();
        outputStreamError_.store(true, std::memory_order_release);
        isPlaying_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

std::int32_t AudioEngine::loadedTrackSampleRateLocked() const noexcept {
    std::uint32_t sampleRate = 0;
    for (const auto &clip : trackClips_) {
        if (!clip.loaded) {
            continue;
        }
        if (sampleRate == 0) {
            sampleRate = clip.sampleRate;
        } else if (clip.sampleRate != sampleRate) {
            return 0;
        }
    }
    return sampleRate == 0 ? kDefaultOutputSampleRate : static_cast<std::int32_t>(sampleRate);
}

void AudioEngine::clearTrackClipLocked(std::int32_t trackIndex) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    auto &clip = trackClips_[static_cast<std::size_t>(trackIndex)];
    clip.samples.clear();
    clip.wavPath.clear();
    clip.sampleRate = 0;
    clip.channels = 0;
    clip.totalFrames = 0;
    clip.startFrame = 0;
    clip.trimStartFrames = 0;
    clip.lengthFrames = 0;
    clip.loaded = false;
    trackPeak_[static_cast<std::size_t>(trackIndex)].store(0.0F, std::memory_order_relaxed);
}

bool AudioEngine::loadTrackClipLocked(std::int32_t trackIndex, const std::string &wavPath,
                                      std::int64_t startFrame, std::int64_t trimStartFrames,
                                      std::int64_t lengthFrames) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks) ||
        wavPath.empty() || isPlaying_.load(std::memory_order_acquire) ||
        recordingActive_.load(std::memory_order_acquire)) {
        return false;
    }

    dsp::WavReader reader;
    if (!reader.open(wavPath) || (reader.channels() != 1 && reader.channels() != 2) ||
        reader.sampleRate() == 0 || reader.totalFrames() == 0) {
        return false;
    }

    const std::size_t channels = reader.channels();
    const std::size_t totalFrames = reader.totalFrames();
    const std::uint32_t sampleRate = reader.sampleRate();
    std::vector<float> samples(totalFrames * channels);
    const std::size_t framesRead = reader.readFrames(samples.data(), totalFrames);
    reader.close();
    if (framesRead != totalFrames) {
        return false;
    }

    const std::size_t trim = static_cast<std::size_t>(std::max<std::int64_t>(0, trimStartFrames));
    if (trim >= totalFrames) {
        return false;
    }
    const std::size_t available = totalFrames - trim;
    const std::size_t requested =
        lengthFrames > 0 ? static_cast<std::size_t>(lengthFrames) : available;
    const std::size_t length = std::min(requested, available);

    auto &clip = trackClips_[static_cast<std::size_t>(trackIndex)];
    clip.samples = std::move(samples);
    clip.wavPath = wavPath;
    clip.sampleRate = sampleRate;
    clip.channels = static_cast<std::uint16_t>(channels);
    clip.totalFrames = totalFrames;
    clip.startFrame = static_cast<std::size_t>(std::max<std::int64_t>(0, startFrame));
    clip.trimStartFrames = trim;
    clip.lengthFrames = length;
    clip.loaded = length > 0;
    return clip.loaded;
}

bool AudioEngine::setTrackClip(std::int32_t trackIndex, const std::string &wavPath,
                               std::int64_t startFrame, std::int64_t trimStartFrames,
                               std::int64_t lengthFrames) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    if (isPlaying_.load(std::memory_order_acquire) ||
        recordingActive_.load(std::memory_order_acquire)) {
        return false;
    }
    if (wavPath.empty()) {
        clearTrackClipLocked(trackIndex);
        return true;
    }
    return loadTrackClipLocked(trackIndex, wavPath, startFrame, trimStartFrames, lengthFrames);
}

void AudioEngine::clearTrackClip(std::int32_t trackIndex) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    clearTrackClipLocked(trackIndex);
}

void AudioEngine::setTrackMixParams(std::int32_t trackIndex, float gain, float pan, bool muted,
                                    bool solo) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    const auto index = static_cast<std::size_t>(trackIndex);
    const float safeGain = (std::isfinite(gain) && gain >= 0.0F) ? gain : 0.0F;
    const float safePan = std::isfinite(pan) ? std::clamp(pan, -1.0F, 1.0F) : 0.0F;
    trackGain_[index].store(safeGain, std::memory_order_relaxed);
    trackPan_[index].store(safePan, std::memory_order_relaxed);
    trackMuted_[index].store(muted, std::memory_order_relaxed);
    trackSolo_[index].store(solo, std::memory_order_relaxed);
}

void AudioEngine::setMasterGain(float gain) noexcept {
    const float safeGain = (std::isfinite(gain) && gain >= 0.0F) ? gain : 1.0F;
    masterGainLinear_.store(safeGain, std::memory_order_relaxed);
}

std::array<float, dsp::kMaxTracks> AudioEngine::trackPeaks() const noexcept {
    std::array<float, dsp::kMaxTracks> peaks{};
    for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
        peaks[track] = trackPeak_[track].load(std::memory_order_relaxed);
    }
    return peaks;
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
        // The realtime callback only produces float samples. If the device path cannot
        // provide float natively, let Oboe convert (e.g. I16) in its own flowgraph
        // instead of failing to open - or worse, handing the callback a foreign format.
        ->setFormatConversionAllowed(true)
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
        // Never leave the requested buffer undecided: an untouched callback buffer would
        // replay stale memory as noise. Zero bit patterns are silence in every PCM
        // format, so zero-filling is valid even for a non-float stream.
        const std::size_t frames = static_cast<std::size_t>(numFrames);
        std::fill_n(output, frames * 2, 0.0F);
        return oboe::DataCallbackResult::Continue;
    }
    const std::size_t totalFrames = static_cast<std::size_t>(numFrames);
    if (!isPlaying_.load(std::memory_order_acquire)) {
        std::fill(output, output + totalFrames * 2, 0.0F);
        return oboe::DataCallbackResult::Continue;
    }

    // 1. The transport owns the output buffer: every block starts from silence.
    std::fill(output, output + totalFrames * 2, 0.0F);

    const bool recording = recordingActive_.load(std::memory_order_acquire);
    const std::int32_t recordingTrack = recordingTrackIndex_.load(std::memory_order_relaxed);
    const float masterGain = masterGainLinear_.load(std::memory_order_relaxed);

    bool anySolo = false;
    for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
        anySolo = anySolo || trackSolo_[track].load(std::memory_order_relaxed);
    }

    // 2. Stack-only views over the preloaded clips. The armed recording track is silent
    //    while its input is captured, so it cannot feed back into the monitor. The block
    //    is processed in bounded chunks: Oboe may request more frames than the scratch
    //    buffers hold, and the realtime path must never grow or allocate them.
    std::array<dsp::TrackBufferView, dsp::kMaxTracks> views{};
    std::array<dsp::TrackMixParams, dsp::kMaxTracks> mixParams{};
    std::array<float, dsp::kMaxTracks> peaks{};
    dsp::Mixer mixer;
    mixer.setMasterGain(masterGain);

    std::int64_t currentPlayhead = playheadFrames_.load(std::memory_order_relaxed);
    std::size_t offset = 0;
    while (offset < totalFrames) {
        const std::size_t chunkFrames = std::min(kMaxCallbackFrames, totalFrames - offset);
        float *chunkOutput = output + offset * 2;
        const std::int64_t blockEnd = currentPlayhead + static_cast<std::int64_t>(chunkFrames);
        std::size_t activeTracks = 0;

        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            if (recording && static_cast<std::int32_t>(track) == recordingTrack) {
                continue;
            }
            const auto &clip = trackClips_[track];
            if (!clip.loaded || clip.channels == 0 || clip.lengthFrames == 0) {
                continue;
            }

            const auto clipStart = static_cast<std::int64_t>(clip.startFrame);
            const auto clipEnd = clipStart + static_cast<std::int64_t>(clip.lengthFrames);
            if (clipEnd <= currentPlayhead || clipStart >= blockEnd) {
                continue;
            }

            auto &scratch = trackScratch_[track];
            std::fill_n(scratch.data(), chunkFrames * 2, 0.0F);

            const std::int64_t overlapStart = std::max(currentPlayhead, clipStart);
            const std::int64_t overlapEnd = std::min(blockEnd, clipEnd);
            const std::size_t destFrame = static_cast<std::size_t>(overlapStart - currentPlayhead);
            const std::size_t sourceFrame =
                clip.trimStartFrames + static_cast<std::size_t>(overlapStart - clipStart);
            const std::size_t framesToCopy = static_cast<std::size_t>(overlapEnd - overlapStart);

            if (clip.channels == 1) {
                for (std::size_t frame = 0; frame < framesToCopy; ++frame) {
                    scratch[(destFrame + frame) * 2] = clip.samples[sourceFrame + frame];
                    scratch[(destFrame + frame) * 2 + 1] = clip.samples[sourceFrame + frame];
                }
            } else {
                for (std::size_t frame = 0; frame < framesToCopy; ++frame) {
                    scratch[(destFrame + frame) * 2] = clip.samples[(sourceFrame + frame) * 2];
                    scratch[(destFrame + frame) * 2 + 1] =
                        clip.samples[(sourceFrame + frame) * 2 + 1];
                }
            }

            dsp::TrackMixParams params;
            params.gain = trackGain_[track].load(std::memory_order_relaxed);
            params.pan = trackPan_[track].load(std::memory_order_relaxed);
            params.muted = trackMuted_[track].load(std::memory_order_relaxed);
            params.solo = trackSolo_[track].load(std::memory_order_relaxed);

            if (trackIsAudible(params, anySolo) && params.gain > 0.0F) {
                const auto [panLeft, panRight] = panGains(params.pan);
                float trackPeak = peaks[track];
                if (clip.channels == 1) {
                    for (std::size_t frame = 0; frame < chunkFrames; ++frame) {
                        const float sample = scratch[frame * 2];
                        trackPeak = std::max(trackPeak, std::abs(sample) * params.gain * panLeft);
                        trackPeak = std::max(trackPeak, std::abs(sample) * params.gain * panRight);
                    }
                } else {
                    for (std::size_t frame = 0; frame < chunkFrames; ++frame) {
                        trackPeak = std::max(trackPeak,
                                             std::abs(scratch[frame * 2]) * params.gain * panLeft);
                        trackPeak = std::max(trackPeak, std::abs(scratch[frame * 2 + 1]) *
                                                            params.gain * panRight);
                    }
                }
                peaks[track] = trackPeak;
            }

            // The scratch buffer is always stereo-interleaved (mono clips were duplicated
            // into L/R above), so the mixer view must always declare 2 channels. A mono
            // view over the interleaved scratch made dsp::Mixer read L/R pairs as a flat
            // mono sample array: every mono take played back as half-rate duplicated
            // samples (heavy crackle), while the offline mixdown stayed clean because it
            // feeds the mixer real mono buffers.
            views[activeTracks] = dsp::TrackBufferView{scratch.data(), 2, chunkFrames};
            mixParams[activeTracks] = params;
            ++activeTracks;
        }

        mixer.mixBlock(std::span<const dsp::TrackBufferView>(views.data(), activeTracks),
                       std::span<const dsp::TrackMixParams>(mixParams.data(), activeTracks),
                       chunkOutput, chunkFrames);

        // 3. Sample-accurate metronome click, generated on the exact transport frames.
        metronome_.mixIntoStereo(chunkOutput, chunkFrames, currentPlayhead);

        // 3a. Hard safety before the DAC: the summed mix (tracks + click + master gain)
        // can exceed the nominal float range and Oboe/HAL clips it hard into crackle.
        for (std::size_t sample = 0; sample < chunkFrames * 2; ++sample) {
            chunkOutput[sample] = std::clamp(chunkOutput[sample], -1.0F, 1.0F);
        }

        currentPlayhead += static_cast<std::int64_t>(chunkFrames);
        offset += chunkFrames;
    }

    // 4. Advance the transport clock once per callback.
    playheadFrames_.store(currentPlayhead, std::memory_order_relaxed);

    // 5. Publish the per-track and master peaks for the UI meters.
    float peakLeft = 0.0F;
    float peakRight = 0.0F;
    for (std::size_t frame = 0; frame < totalFrames; ++frame) {
        peakLeft = std::max(peakLeft, std::abs(output[frame * 2]));
        peakRight = std::max(peakRight, std::abs(output[frame * 2 + 1]));
    }
    for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
        trackPeak_[track].store(peaks[track], std::memory_order_relaxed);
    }
    masterPeakLeft_.store(peakLeft, std::memory_order_relaxed);
    masterPeakRight_.store(peakRight, std::memory_order_relaxed);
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
        isPlaying_.store(false, std::memory_order_release);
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

void AudioEngine::setMetronomeEnabled(bool enabled) noexcept { metronome_.setEnabled(enabled); }

bool AudioEngine::isMetronomeEnabled() const noexcept { return metronome_.isEnabled(); }

void AudioEngine::setBpm(double bpm) {
    const double safeBpm =
        std::isfinite(bpm) ? std::clamp(bpm, dsp::kMinBpm, dsp::kMaxBpm) : dsp::kDefaultBpm;
    metronome_.setBpm(safeBpm);
    std::lock_guard<std::mutex> lock(controlMutex_);
    tempoGrid_.setBpm(safeBpm);
}

double AudioEngine::bpm() const noexcept { return metronome_.bpm(); }

void AudioEngine::setTimeSignature(int numerator, int denominator) {
    dsp::TimeSignature signature{};
    signature.numerator = static_cast<std::uint32_t>(std::clamp(numerator, 1, 16));
    signature.denominator = static_cast<std::uint32_t>(std::clamp(denominator, 1, 16));
    metronome_.setTimeSignature(signature);
    std::lock_guard<std::mutex> lock(controlMutex_);
    tempoGrid_.setTimeSignature(signature);
}

void AudioEngine::setMetronomeGain(float gain) noexcept { metronome_.setGain(gain); }

void AudioEngine::setMasterGainDb(float gainDb) noexcept {
    const float safeGainDb = std::clamp(gainDb, -60.0F, kMaxMasterGainDb);
    masterGainLinear_.store(std::pow(10.0F, safeGainDb / 20.0F), std::memory_order_relaxed);
}

std::int64_t AudioEngine::playheadFrames() const noexcept {
    return playheadFrames_.load(std::memory_order_relaxed);
}

std::int64_t AudioEngine::recordedFrames() const noexcept {
    return recordedFrames_.load(std::memory_order_relaxed);
}

std::array<std::int32_t, 3> AudioEngine::barBeatTick() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    const dsp::BarBeatTick position =
        tempoGrid_.frameToBarBeatTick(playheadFrames_.load(std::memory_order_relaxed));
    return {static_cast<std::int32_t>(position.bar), position.beat, position.tick};
}

std::array<float, 2> AudioEngine::masterPeaks() const noexcept {
    return {masterPeakLeft_.load(std::memory_order_relaxed),
            masterPeakRight_.load(std::memory_order_relaxed)};
}

bool AudioEngine::isTransportActive() const noexcept {
    return isPlaying_.load(std::memory_order_acquire);
}

bool AudioEngine::hasOutputStreamError() const noexcept {
    return outputStreamError_.load(std::memory_order_acquire);
}

} // namespace daw
