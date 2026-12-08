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
        // Spec 008: the default EQ/limiter state is a complete bypass (Spec 007), so a
        // session without FX keeps the previous behaviour bit-exactly.
        eqEnabled_[track].store(false, std::memory_order_relaxed);
        eqHpfEnabled_[track].store(false, std::memory_order_relaxed);
        eqHpfFreqHz_[track].store(80.0F, std::memory_order_relaxed);
        eqLowGainDb_[track].store(0.0F, std::memory_order_relaxed);
        eqMidGainDb_[track].store(0.0F, std::memory_order_relaxed);
        eqMidFreqHz_[track].store(1000.0F, std::memory_order_relaxed);
        eqHighGainDb_[track].store(0.0F, std::memory_order_relaxed);
    }
    limiterEnabled_.store(false, std::memory_order_relaxed);
    limiterCeilingDb_.store(-0.3F, std::memory_order_relaxed);
    limiterReleaseMs_.store(80.0F, std::memory_order_relaxed);
    masterGainReductionDb_.store(0.0F, std::memory_order_relaxed);
    fxResetRequested_.store(false, std::memory_order_relaxed);
    // Master reverb defaults live in the shared style snapshot.
    for (auto &send : trackReverbSend_) {
        send.store(0.0F, std::memory_order_relaxed);
    }
    for (auto &role : trackRole_) {
        role.store(static_cast<std::uint8_t>(dsp::TrackRole::Other), std::memory_order_relaxed);
    }
    unmaskReductionDb_.store(0.0F, std::memory_order_relaxed);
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
    latencySampleRate_.store(actualSampleRate > 0 ? actualSampleRate : kDefaultOutputSampleRate,
                             std::memory_order_relaxed);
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
    // drives the mixer through addTrackClip() and startTransport() instead.
    clearTrackClipsLocked(0);
    if (!filePath.empty() && !addTrackClipLocked(0, 0, filePath, 0, 0, 0)) {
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
    // The output stream is closed: no callback reads the clip payloads any more, so the
    // retired ones can be released.
    reapRetiredPayloadsLocked();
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

void AudioEngine::setPlayheadFrames(std::int64_t frame) noexcept {
    // Lock-free seek: no allocation, no mutex, no I/O - only the preallocated
    // atomic playhead is exchanged, so the audio thread picks the new position
    // up at the next block boundary. The metronome click scheduler is driven by
    // the transport frames as well and therefore stays in sync with the new
    // position without any extra state.
    playheadFrames_.store(std::max<std::int64_t>(0, frame), std::memory_order_relaxed);
    // Spec 008: a seek must not leave a filter/limiter tail ringing from the old
    // position; the reset itself happens on the audio thread at the next block.
    requestFxReset();
}

std::int64_t AudioEngine::barBeatTickToFrame(int bar, int beat, int tick) const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    const dsp::BarBeatTick position{
        static_cast<std::int64_t>(bar),
        static_cast<std::int32_t>(beat),
        static_cast<std::int32_t>(tick),
    };
    return tempoGrid_.barBeatTickToFrame(position);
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
    // Spec 006 playhead scrubbing: the transport keeps the position the user set
    // (ruler scrub, manual Bar.Beat.Tick jump), so Play and Record start exactly
    // there. The Rewind button is the explicit way back to frame 0.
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
    for (const auto &slots : trackClips_) {
        for (const auto &slot : slots) {
            anyLoaded = anyLoaded || (slot.owner != nullptr);
        }
    }
    playbackActive_.store(anyLoaded, std::memory_order_release);
    return true;
}

void AudioEngine::stopTransportLocked() {
    stopRecordingLocked();
    stopPlaybackLocked();
    isPlaying_.store(false, std::memory_order_release);
    reductionPublication_.invalidate();
    // Spec 008: the GR meter reads 0 dB while the transport is stopped.
    masterGainReductionDb_.store(0.0F, std::memory_order_relaxed);
    unmaskReductionDb_.store(0.0F, std::memory_order_relaxed);
    for (auto &value : styleDynamicReductionDb_) {
        value.store(0.0F, std::memory_order_relaxed);
    }
    for (auto &value : styleUnmaskReductionDb_) {
        value.store(0.0F, std::memory_order_relaxed);
    }
    requestFxReset();
    // Spec 014 T4: clear the spectrum buffer once the stream is stopped.
    spectrumBuffer_.reset();
    spectrumFrameStamp_.store(0, std::memory_order_relaxed);
    spectrumResetRequested_.store(false, std::memory_order_relaxed);
}

void AudioEngine::rewindTransportLocked() {
    // The clips stay prepared in memory, so rewinding is just a transport-clock reset.
    playheadFrames_.store(0, std::memory_order_relaxed);
    metronome_.reset();
    // Spec 008: drop the EQ/limiter tails on the next audio block.
    requestFxReset();
    // Spec 014 T4: clear stale spectrum data on rewind.
    requestSpectrumReset();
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
    if (actualSampleRate > 0) {
        latencySampleRate_.store(actualSampleRate, std::memory_order_relaxed);
    }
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
    // Spec 008: prepare the master limiter for the actual stream rate.
    masterLimiter_.prepare(preparedRate);
    // Spec 009: the reverb delay buffers are allocated before the stream starts, never
    // inside the realtime callback.
    signalPath_.prepare(preparedRate);
    reductionPublication_.invalidate();
    fxResetRequested_.store(false, std::memory_order_relaxed);
    isPlaying_.store(true, std::memory_order_release);
    if (outputStream_->requestStart() != oboe::Result::OK) {
        closeOutputStream();
        outputStreamError_.store(true, std::memory_order_release);
        isPlaying_.store(false, std::memory_order_release);
        reductionPublication_.invalidate();
        return false;
    }
    return true;
}

std::int32_t AudioEngine::loadedTrackSampleRateLocked() const noexcept {
    std::uint32_t sampleRate = 0;
    for (const auto &slots : trackClips_) {
        for (const auto &slot : slots) {
            if (!slot.owner) {
                continue;
            }
            const std::uint32_t clipRate = slot.owner->sampleRate;
            if (sampleRate == 0) {
                sampleRate = clipRate;
            } else if (clipRate != sampleRate) {
                return 0;
            }
        }
    }
    return sampleRate == 0 ? kDefaultOutputSampleRate : static_cast<std::int32_t>(sampleRate);
}

void AudioEngine::clearTrackClipsLocked(std::int32_t trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    auto &slots = trackClips_[static_cast<std::size_t>(trackIndex)];
    for (auto &slot : slots) {
        if (slot.owner) {
            // Stop the audio thread from picking the payload up before it is retired.
            slot.payload.store(nullptr, std::memory_order_seq_cst);
            retiredPayloads_.push_back(std::move(slot.owner));
        }
        slot.startFrame.store(0, std::memory_order_relaxed);
        slot.trimStartFrames.store(0, std::memory_order_relaxed);
        slot.lengthFrames.store(0, std::memory_order_relaxed);
        slot.clipId = 0;
    }
    trackPeak_[static_cast<std::size_t>(trackIndex)].store(0.0F, std::memory_order_relaxed);
    reapRetiredPayloadsLocked();
}

void AudioEngine::publishClipSlotLocked(TrackClipSlot &slot,
                                        std::shared_ptr<const ClipPayload> payload,
                                        std::int64_t startFrame, std::int64_t trimStartFrames,
                                        std::int64_t lengthFrames) {
    // The payload pointer is cleared first: from that moment on the audio thread cannot
    // reach the retired payload any more. The geometry is published before the payload,
    // so the callback never sees a payload with a stale geometry.
    slot.payload.store(nullptr, std::memory_order_seq_cst);
    if (slot.owner) {
        retiredPayloads_.push_back(std::move(slot.owner));
    }

    std::int64_t trim = std::max<std::int64_t>(0, trimStartFrames);
    std::int64_t length = std::max<std::int64_t>(0, lengthFrames);
    if (payload) {
        const std::int64_t total = static_cast<std::int64_t>(payload->totalFrames);
        trim = std::min(trim, total);
        if (length <= 0) {
            length = total - trim;
        }
        length = std::min(length, total - trim);
    } else {
        length = 0;
    }

    slot.startFrame.store(std::max<std::int64_t>(0, startFrame), std::memory_order_relaxed);
    slot.trimStartFrames.store(trim, std::memory_order_relaxed);
    slot.lengthFrames.store(length, std::memory_order_relaxed);

    slot.owner = std::move(payload);
    slot.payload.store(slot.owner.get(), std::memory_order_seq_cst);
}

std::shared_ptr<const AudioEngine::ClipPayload>
AudioEngine::loadClipPayloadLocked(const std::string &wavPath) {
    if (wavPath.empty()) {
        return {};
    }

    // A split clip reuses the PCM of its source file: the cache turns the second half
    // into a metadata-only operation (no disk access, no second copy of the audio).
    for (const auto &entry : payloadCache_) {
        if (entry.first == wavPath) {
            return entry.second;
        }
    }

    dsp::WavReader reader;
    if (!reader.open(wavPath) || (reader.channels() != 1 && reader.channels() != 2) ||
        reader.sampleRate() == 0 || reader.totalFrames() == 0) {
        return {};
    }

    const std::size_t channels = reader.channels();
    const std::size_t totalFrames = reader.totalFrames();
    auto payload = std::make_shared<ClipPayload>();
    payload->sampleRate = reader.sampleRate();
    payload->channels = static_cast<std::uint16_t>(channels);
    payload->totalFrames = totalFrames;
    payload->samples.resize(totalFrames * channels);
    const std::size_t framesRead = reader.readFrames(payload->samples.data(), totalFrames);
    reader.close();
    if (framesRead != totalFrames) {
        return {};
    }

    payloadCache_.emplace_back(wavPath, payload);
    payloadCacheBytes_ += payload->byteSize();
    while (payloadCache_.size() > 1 && payloadCacheBytes_ > kPayloadCacheBytes) {
        payloadCacheBytes_ -= payloadCache_.front().second->byteSize();
        payloadCache_.erase(payloadCache_.begin());
    }
    return payload;
}

void AudioEngine::reapRetiredPayloadsLocked() noexcept {
    // The payloads are freed only while no callback reads them. A callback announces
    // itself with audioReaders_, so a non-zero counter means "keep the payload alive".
    if (audioReaders_.load(std::memory_order_seq_cst) != 0) {
        return;
    }
    retiredPayloads_.clear();
}

bool AudioEngine::addTrackClipLocked(std::int32_t trackIndex, std::int64_t clipId,
                                     const std::string &wavPath, std::int64_t startFrame,
                                     std::int64_t trimStartFrames, std::int64_t lengthFrames) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return false;
    }
    auto &slots = trackClips_[static_cast<std::size_t>(trackIndex)];

    // A clip id that is already loaded keeps its slot, so a clip never changes its
    // identity when the timeline is re-synchronised.
    std::size_t freeIndex = slots.size();
    for (std::size_t index = 0; index < slots.size(); ++index) {
        if (slots[index].owner && slots[index].clipId == clipId) {
            freeIndex = index;
            break;
        }
        if (!slots[index].owner && freeIndex == slots.size()) {
            freeIndex = index;
        }
    }
    if (freeIndex == slots.size()) {
        return false;
    }

    // The WAV is decoded here, on the control thread - never inside the audio callback.
    auto payload = loadClipPayloadLocked(wavPath);
    publishClipSlotLocked(slots[freeIndex], payload, startFrame, trimStartFrames, lengthFrames);
    slots[freeIndex].clipId = clipId;
    reapRetiredPayloadsLocked();
    return payload != nullptr;
}

void AudioEngine::clearTrackClips(std::int32_t trackIndex) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    clearTrackClipsLocked(trackIndex);
}

void AudioEngine::retireTrack(std::int32_t trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    std::lock_guard<std::mutex> lock(controlMutex_);
    clearTrackClipsLocked(trackIndex);
    // Publish retirement after unpublishing old clips and before publishing new clips.
    trackGeneration_[static_cast<std::size_t>(trackIndex)].fetch_add(1);
}

bool AudioEngine::addTrackClip(std::int32_t trackIndex, std::int64_t clipId,
                               const std::string &wavPath, std::int64_t startFrame,
                               std::int64_t trimStartFrames, std::int64_t lengthFrames) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return addTrackClipLocked(trackIndex, clipId, wavPath, startFrame, trimStartFrames,
                              lengthFrames);
}

AudioEngine::TrackClipSlot *AudioEngine::findClipSlotLocked(std::int32_t trackIndex,
                                                            std::int64_t clipId) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return nullptr;
    }
    auto &slots = trackClips_[static_cast<std::size_t>(trackIndex)];
    for (auto &slot : slots) {
        if (slot.owner && slot.clipId == clipId) {
            return &slot;
        }
    }
    return nullptr;
}

bool AudioEngine::updateTrackClip(std::int32_t trackIndex, std::int64_t clipId,
                                  std::int64_t startFrame, std::int64_t trimStartFrames,
                                  std::int64_t lengthFrames) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    auto *slot = findClipSlotLocked(trackIndex, clipId);
    if (slot == nullptr) {
        return false;
    }

    const std::int64_t total = static_cast<std::int64_t>(slot->owner->totalFrames);
    std::int64_t trim = std::clamp<std::int64_t>(trimStartFrames, 0, total);
    std::int64_t length = lengthFrames > 0 ? lengthFrames : (total - trim);
    length = std::clamp<std::int64_t>(length, 0, total - trim);

    // Live Move / Trim: the geometry is atomic, so the audio thread picks the new
    // position up without restarting the transport.
    slot->startFrame.store(std::max<std::int64_t>(0, startFrame), std::memory_order_relaxed);
    slot->trimStartFrames.store(trim, std::memory_order_relaxed);
    slot->lengthFrames.store(length, std::memory_order_relaxed);
    return true;
}

bool AudioEngine::removeTrackClip(std::int32_t trackIndex, std::int64_t clipId) {
    std::lock_guard<std::mutex> lock(controlMutex_);
    auto *slot = findClipSlotLocked(trackIndex, clipId);
    if (slot == nullptr) {
        return false;
    }
    slot->payload.store(nullptr, std::memory_order_seq_cst);
    retiredPayloads_.push_back(std::move(slot->owner));
    slot->clipId = 0;
    slot->startFrame.store(0, std::memory_order_relaxed);
    slot->trimStartFrames.store(0, std::memory_order_relaxed);
    slot->lengthFrames.store(0, std::memory_order_relaxed);
    reapRetiredPayloadsLocked();
    return true;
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

// --- Spec 008: real-time channel EQ and master limiter --------------------------------

void AudioEngine::setTrackEqParams(std::int32_t trackIndex,
                                   const dsp::ChannelEqParams &params) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    const auto index = static_cast<std::size_t>(trackIndex);
    // The DSP-side setters clamp every field; the atomics only carry the raw values.
    eqEnabled_[index].store(params.enabled, std::memory_order_relaxed);
    eqHpfEnabled_[index].store(params.hpfEnabled, std::memory_order_relaxed);
    eqHpfFreqHz_[index].store(params.hpfFreqHz, std::memory_order_relaxed);
    eqLowGainDb_[index].store(params.lowGainDb, std::memory_order_relaxed);
    eqMidGainDb_[index].store(params.midGainDb, std::memory_order_relaxed);
    eqMidFreqHz_[index].store(params.midFreqHz, std::memory_order_relaxed);
    eqHighGainDb_[index].store(params.highGainDb, std::memory_order_relaxed);
}

void AudioEngine::setMasterLimiterParams(const dsp::MasterLimiterParams &params) noexcept {
    limiterEnabled_.store(params.enabled, std::memory_order_relaxed);
    limiterCeilingDb_.store(params.ceilingDb, std::memory_order_relaxed);
    limiterReleaseMs_.store(params.releaseMs, std::memory_order_relaxed);
}

// --- Spec 009: master send reverb ------------------------------------------------------

void AudioEngine::setTrackReverbSend(std::int32_t trackIndex, float send) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    trackReverbSend_[static_cast<std::size_t>(trackIndex)].store(send, std::memory_order_relaxed);
}

void AudioEngine::setMasterReverbParams(const dsp::ReverbParams &params) noexcept {
    currentStyleSnapshot_.masterReverb = params;
    styleSnapshot_.publish(currentStyleSnapshot_);
}

float AudioEngine::masterGainReductionDb() const noexcept {
    return masterGainReductionDb_.load(std::memory_order_relaxed);
}

void AudioEngine::setTrackRole(std::int32_t trackIndex, dsp::TrackRole role) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    trackRole_[static_cast<std::size_t>(trackIndex)].store(static_cast<std::uint8_t>(role),
                                                           std::memory_order_relaxed);
}

bool AudioEngine::applyStylePreset(std::span<const float> dynamic, std::span<const float> unmask,
                                   std::span<const float> reverb, bool dynamicEnabled,
                                   bool unmaskEnabled, std::int32_t mode,
                                   bool reverbEnabled) noexcept {
    constexpr std::size_t kDynamicRecord = 8;
    constexpr std::size_t kUnmaskRecord = 8;
    const auto finite = [](std::span<const float> values) {
        return std::all_of(values.begin(), values.end(),
                           [](float value) { return std::isfinite(value); });
    };
    if (dynamic.size() % kDynamicRecord != 0 || unmask.size() % kUnmaskRecord != 0 ||
        dynamic.size() > dsp::DynamicBiquadEQ::kMaxBands * kDynamicRecord ||
        unmask.size() > dsp::SidechainUnmasker::kMaxBands * kUnmaskRecord || reverb.size() != 11 ||
        (mode != 1 && mode != 2) || !finite(dynamic) || !finite(unmask) || !finite(reverb))
        return false;
    const auto inRange = [](float v, float lo, float hi) { return v >= lo && v <= hi; };
    for (std::size_t i = 0; i < dynamic.size(); i += kDynamicRecord) {
        if (!inRange(dynamic[i], 20, 20000) || !inRange(dynamic[i + 1], .1f, 20) ||
            !inRange(dynamic[i + 2], -60, 0) || !inRange(dynamic[i + 3], .1f, 20) ||
            !inRange(dynamic[i + 4], .1f, 200) || !inRange(dynamic[i + 5], 1, 2000) ||
            !inRange(dynamic[i + 6], -24, 12) || (dynamic[i + 7] != 0 && dynamic[i + 7] != 1))
            return false;
    }
    for (std::size_t i = 0; i < unmask.size(); i += kUnmaskRecord) {
        if (!inRange(unmask[i], 20, 20000) || !inRange(unmask[i + 1], .1f, 20) ||
            !inRange(unmask[i + 2], -60, 0) || !inRange(unmask[i + 3], .1f, 20) ||
            !inRange(unmask[i + 4], .1f, 200) || !inRange(unmask[i + 5], 1, 2000) ||
            !inRange(unmask[i + 6], -24, 0) || (unmask[i + 7] != 0 && unmask[i + 7] != 1))
            return false;
    }
    const std::array<std::pair<float, float>, 11> ranges{{{20, 2000},
                                                          {1000, 20000},
                                                          {0, 200},
                                                          {-60, 0},
                                                          {.1f, 20},
                                                          {.1f, 200},
                                                          {1, 2000},
                                                          {.1f, 20},
                                                          {0, 1},
                                                          {-60, 12},
                                                          {-60, 12}}};
    for (std::size_t i = 0; i < ranges.size(); ++i)
        if (!inRange(reverb[i], ranges[i].first, ranges[i].second))
            return false;

    auto next = currentStyleSnapshot_;
    next.dynamicEqEnabled = next.styleDynamicEqEnabled = dynamicEnabled;
    next.dynamicEqBandCount = next.styleDynamicEqBandCount = dynamic.size() / kDynamicRecord;
    next.dynamicBandCount = next.numDynamicBands = next.numDynamicEqBands =
        dynamic.size() / kDynamicRecord;
    next.unmaskMode = next.mode = next.unmaskingMode = next.styleUnmaskMode =
        unmaskEnabled ? mode : 0;
    next.unmaskBandCount = next.styleUnmaskBandCount = next.sidechainBandCount =
        next.numSidechainBands = next.numUnmaskBands = unmask.size() / kUnmaskRecord;
    next.staticCarveBandCount = next.styleStaticCarveBandCount = next.numStaticBands =
        next.numStaticCarveBands =
            (unmaskEnabled && mode == static_cast<std::int32_t>(dsp::UnmaskingMode::StaticCarve))
                ? unmask.size() / kUnmaskRecord
                : 0;
    for (auto &band : next.staticCarveBands)
        band = {};
    for (auto &band : next.styleStaticCarveBands)
        band = {};
    for (auto &band : next.dynamicEqBands)
        band = {};
    for (auto &band : next.styleDynamicEqBands)
        band = {};
    for (auto &band : next.unmaskBands)
        band = {};
    for (auto &band : next.styleUnmaskBands)
        band = {};
    for (auto &band : next.sidechainBands)
        band = {};
    for (auto &band : next.sideBands)
        band = {};
    for (std::size_t i = 0; i < next.dynamicEqBandCount; ++i) {
        const auto p = i * kDynamicRecord;
        dsp::DynamicBandConfig b{dynamic[p],     dynamic[p + 1],     dynamic[p + 2],
                                 dynamic[p + 3], dynamic[p + 4],     dynamic[p + 5],
                                 dynamic[p + 6], dynamic[p + 7] != 0};
        next.dynamicEqBands[i] = next.styleDynamicEqBands[i] = b;
    }
    for (std::size_t i = 0; i < next.unmaskBandCount; ++i) {
        const auto p = i * kUnmaskRecord;
        dsp::SidechainBandConfig b{unmask[p],     unmask[p + 1],      unmask[p + 2],
                                   unmask[p + 3], unmask[p + 4],      unmask[p + 5],
                                   unmask[p + 6], unmask[p + 7] != 0, 1.0f};
        next.unmaskBands[i] = next.styleUnmaskBands[i] = next.sidechainBands[i] =
            next.sideBands[i] = b;
        if (next.staticCarveBandCount != 0) {
            const dsp::StaticCarveBand carve{b.frequencyHz, b.maxReductionDb, b.q, b.isActive};
            next.staticCarveBands[i] = next.styleStaticCarveBands[i] = carve;
        }
    }
    next.smartReverbEnabled = next.reverbEnabled = next.styleSmartReverbEnabled = reverbEnabled;
    next.wetHpfFreqHz = next.styleWetHpfFreqHz = reverb[0];
    next.wetLpfFreqHz = next.styleWetLpfFreqHz = reverb[1];
    next.preDelayMs = next.stylePreDelayMs = reverb[2];
    next.duckThresholdDb = next.styleDuckThresholdDb = reverb[3];
    next.duckRatio = next.styleDuckRatio = reverb[4];
    next.duckAttackMs = next.styleDuckAttackMs = reverb[5];
    next.duckReleaseMs = next.styleDuckReleaseMs = reverb[6];
    next.decayTime = next.styleDecayTime = reverb[7];
    next.damping = next.styleDamping = reverb[8];
    next.wetGainDb = next.styleWetGainDb = reverb[9];
    next.dryGainDb = next.styleDryGainDb = reverb[10];
    currentStyleSnapshot_ = next;
    styleSnapshot_.publish(next);
    return true;
}

void AudioEngine::setStyleDynamicEq(bool enabled, const dsp::DynamicBandConfig *bands,
                                    std::size_t count) noexcept {
    currentStyleSnapshot_.dynamicEqEnabled = enabled;
    currentStyleSnapshot_.styleDynamicEqEnabled = enabled;
    const std::size_t n = std::min(count, dsp::DynamicBiquadEQ::kMaxBands);
    currentStyleSnapshot_.dynamicEqBandCount = n;
    currentStyleSnapshot_.styleDynamicEqBandCount = n;
    for (std::size_t i = 0; i < dsp::DynamicBiquadEQ::kMaxBands; ++i) {
        currentStyleSnapshot_.dynamicEqBands[i] = dsp::DynamicBandConfig{};
        currentStyleSnapshot_.styleDynamicEqBands[i] = dsp::DynamicBandConfig{};
    }
    if (bands != nullptr) {
        for (std::size_t i = 0; i < n; ++i) {
            currentStyleSnapshot_.dynamicEqBands[i] = bands[i];
            currentStyleSnapshot_.styleDynamicEqBands[i] = bands[i];
        }
    }
    styleSnapshot_.publish(currentStyleSnapshot_);
}

void AudioEngine::setStyleUnmasking(std::int32_t mode, const dsp::StaticCarveBand *staticBands,
                                    std::size_t staticCount,
                                    const dsp::SidechainBandConfig *sideBands,
                                    std::size_t sideCount) noexcept {
    currentStyleSnapshot_.unmaskMode = mode;
    currentStyleSnapshot_.mode = mode;
    currentStyleSnapshot_.unmaskingMode = mode;
    currentStyleSnapshot_.styleUnmaskMode = mode;
    std::size_t sc = std::min(staticCount, dsp::SidechainUnmasker::kMaxBands);
    const std::size_t si = std::min(sideCount, dsp::SidechainUnmasker::kMaxBands);
    currentStyleSnapshot_.staticCarveBandCount = sc;
    currentStyleSnapshot_.styleStaticCarveBandCount = sc;
    currentStyleSnapshot_.unmaskBandCount = si;
    currentStyleSnapshot_.styleUnmaskBandCount = si;
    for (std::size_t i = 0; i < dsp::SidechainUnmasker::kMaxBands; ++i) {
        currentStyleSnapshot_.staticCarveBands[i] = dsp::StaticCarveBand{};
        currentStyleSnapshot_.styleStaticCarveBands[i] = dsp::StaticCarveBand{};
        currentStyleSnapshot_.unmaskBands[i] = dsp::SidechainBandConfig{};
        currentStyleSnapshot_.styleUnmaskBands[i] = dsp::SidechainBandConfig{};
        currentStyleSnapshot_.sidechainBands[i] = dsp::SidechainBandConfig{};
        currentStyleSnapshot_.sideBands[i] = dsp::SidechainBandConfig{};
    }
    if (staticBands != nullptr) {
        for (std::size_t i = 0; i < sc; ++i) {
            currentStyleSnapshot_.staticCarveBands[i] = staticBands[i];
            currentStyleSnapshot_.styleStaticCarveBands[i] = staticBands[i];
        }
    } else if (mode == static_cast<std::int32_t>(dsp::UnmaskingMode::StaticCarve) &&
               sideBands != nullptr) {
        sc = si;
        for (std::size_t i = 0; i < si; ++i) {
            currentStyleSnapshot_.staticCarveBands[i] = {sideBands[i].frequencyHz,
                                                         sideBands[i].maxReductionDb,
                                                         sideBands[i].q, sideBands[i].isActive};
            currentStyleSnapshot_.styleStaticCarveBands[i] =
                currentStyleSnapshot_.staticCarveBands[i];
        }
        currentStyleSnapshot_.staticCarveBandCount = sc;
        currentStyleSnapshot_.styleStaticCarveBandCount = sc;
    }
    if (sideBands != nullptr) {
        for (std::size_t i = 0; i < si; ++i) {
            currentStyleSnapshot_.unmaskBands[i] = sideBands[i];
            currentStyleSnapshot_.styleUnmaskBands[i] = sideBands[i];
            currentStyleSnapshot_.sidechainBands[i] = sideBands[i];
            currentStyleSnapshot_.sideBands[i] = sideBands[i];
        }
    }
    styleSnapshot_.publish(currentStyleSnapshot_);
}

void AudioEngine::setStyleSmartReverb(bool enabled, float wetHpfFreqHz, float wetLpfFreqHz,
                                      float preDelayMs, float duckThresholdDb, float duckRatio,
                                      float duckAttackMs, float duckReleaseMs, float decayTime,
                                      float damping, float wetGainDb, float dryGainDb) noexcept {
    currentStyleSnapshot_.smartReverbEnabled = enabled;
    currentStyleSnapshot_.reverbEnabled = enabled;
    currentStyleSnapshot_.styleSmartReverbEnabled = enabled;
    currentStyleSnapshot_.wetHpfFreqHz = wetHpfFreqHz;
    currentStyleSnapshot_.styleWetHpfFreqHz = wetHpfFreqHz;
    currentStyleSnapshot_.wetLpfFreqHz = wetLpfFreqHz;
    currentStyleSnapshot_.styleWetLpfFreqHz = wetLpfFreqHz;
    currentStyleSnapshot_.preDelayMs = preDelayMs;
    currentStyleSnapshot_.stylePreDelayMs = preDelayMs;
    currentStyleSnapshot_.duckThresholdDb = duckThresholdDb;
    currentStyleSnapshot_.styleDuckThresholdDb = duckThresholdDb;
    currentStyleSnapshot_.duckRatio = duckRatio;
    currentStyleSnapshot_.styleDuckRatio = duckRatio;
    currentStyleSnapshot_.duckAttackMs = duckAttackMs;
    currentStyleSnapshot_.styleDuckAttackMs = duckAttackMs;
    currentStyleSnapshot_.duckReleaseMs = duckReleaseMs;
    currentStyleSnapshot_.styleDuckReleaseMs = duckReleaseMs;
    currentStyleSnapshot_.decayTime = decayTime;
    currentStyleSnapshot_.styleDecayTime = decayTime;
    currentStyleSnapshot_.damping = damping;
    currentStyleSnapshot_.styleDamping = damping;
    currentStyleSnapshot_.wetGainDb = wetGainDb;
    currentStyleSnapshot_.styleWetGainDb = wetGainDb;
    currentStyleSnapshot_.dryGainDb = dryGainDb;
    currentStyleSnapshot_.styleDryGainDb = dryGainDb;
    styleSnapshot_.publish(currentStyleSnapshot_);
}

void AudioEngine::setStyleIntensity(float intensity) noexcept {
    const float clamped = std::isfinite(intensity) ? std::clamp(intensity, 0.0F, 2.0F) : 1.0F;
    styleIntensity_.store(clamped, std::memory_order_relaxed);
}

float AudioEngine::styleIntensity() const noexcept {
    return styleIntensity_.load(std::memory_order_relaxed);
}

void AudioEngine::setStyleBypass(bool bypass) noexcept {
    styleBypass_.store(bypass, std::memory_order_relaxed);
}

bool AudioEngine::styleBypass() const noexcept {
    return styleBypass_.load(std::memory_order_relaxed);
}

void AudioEngine::applyStyleToMixdown(std::span<dsp::MixdownTrackSpec> tracks,
                                      dsp::SmartReverbParams &reverb) const noexcept {
    // JNI export and control setters are serialized by StudioSession.engineLock.
    // Only the audio callback consumes the SPSC publisher.
    const auto style = currentStyleSnapshot_;
    const bool dynamicEnabled = style.dynamicEqEnabled;
    const std::size_t dynamicCount =
        std::min(style.dynamicEqBandCount, dsp::DynamicBiquadEQ::kMaxBands);
    const auto unmaskMode = static_cast<dsp::UnmaskingMode>(style.unmaskMode);
    const std::size_t staticCount =
        std::min(style.staticCarveBandCount, dsp::SidechainUnmasker::kMaxBands);
    const std::size_t sideCount =
        std::min(style.unmaskBandCount, dsp::SidechainUnmasker::kMaxBands);

    for (auto &track : tracks) {
        if (track.role == dsp::TrackRole::Vocal && dynamicEnabled) {
            track.dynamicEqBandCount = dynamicCount;
            for (std::size_t i = 0; i < dynamicCount; ++i) {
                track.dynamicEqBands[i] = style.dynamicEqBands[i];
            }
        }
        if (track.role != dsp::TrackRole::Keys && track.role != dsp::TrackRole::Synth) {
            continue;
        }
        track.unmaskMode = unmaskMode;
        if (unmaskMode == dsp::UnmaskingMode::StaticCarve) {
            track.staticCarveBandCount = staticCount;
            for (std::size_t i = 0; i < staticCount; ++i) {
                track.staticCarveBands[i] = style.staticCarveBands[i];
            }
        } else if (unmaskMode == dsp::UnmaskingMode::SidechainDynamic) {
            track.unmaskBandCount = sideCount;
            for (std::size_t i = 0; i < sideCount; ++i) {
                track.unmaskBands[i] = style.unmaskBands[i];
            }
        }
    }

    reverb = dsp::reverbParamsFromSnapshot(style);
}

std::array<float, 2 * dsp::DynamicBiquadEQ::kMaxBands>
AudioEngine::styleDynamicReductions() const noexcept {
    std::array<float, 2 * dsp::DynamicBiquadEQ::kMaxBands> out{};
    for (std::size_t i = 0; i < dsp::DynamicBiquadEQ::kMaxBands; ++i) {
        out[i] = styleDynamicReductionDb_[i].load(std::memory_order_relaxed);
        out[dsp::DynamicBiquadEQ::kMaxBands + i] =
            styleDynamicReductionDb_[dsp::DynamicBiquadEQ::kMaxBands + i].load(
                std::memory_order_relaxed);
    }
    return out;
}

std::array<float, dsp::SidechainUnmasker::kMaxBands>
AudioEngine::styleUnmaskReductions() const noexcept {
    std::array<float, dsp::SidechainUnmasker::kMaxBands> out{};
    for (std::size_t i = 0; i < dsp::SidechainUnmasker::kMaxBands; ++i) {
        out[i] = styleUnmaskReductionDb_[i].load(std::memory_order_relaxed);
    }
    return out;
}

std::array<float, 2 * dsp::SidechainUnmasker::kMaxBands>
AudioEngine::styleUnmaskChannelReductions() const noexcept {
    std::array<float, 2 * dsp::SidechainUnmasker::kMaxBands> out{};
    for (std::size_t band = 0; band < dsp::SidechainUnmasker::kMaxBands; ++band) {
        const float sharedBusReduction =
            styleUnmaskReductionDb_[band].load(std::memory_order_relaxed);
        out[band] = sharedBusReduction;
        out[dsp::SidechainUnmasker::kMaxBands + band] = sharedBusReduction;
    }
    return out;
}

std::array<float, 2 * dsp::DynamicBiquadEQ::kMaxBands>
AudioEngine::trackDynamicReductions(std::int32_t trackIndex, std::uint64_t trackId) const noexcept {
    dsp::ReductionFrame frame{};
    if (readTrackReductionFrame(trackIndex, trackId, frame)) {
        return frame.dynamic;
    }
    return {};
}

bool AudioEngine::readTrackReductionFrame(std::int32_t trackIndex, std::uint64_t trackId,
                                          dsp::ReductionFrame &frame) const noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks) ||
        trackTelemetryGeneration(trackIndex) != trackId) {
        return false;
    }
    return reductionPublication_.read(static_cast<std::size_t>(trackIndex), trackId, frame) &&
           trackTelemetryGeneration(trackIndex) == trackId &&
           isPlaying_.load(std::memory_order_acquire);
}

bool AudioEngine::readKeysReductionFrame(dsp::ReductionFrame &frame) const noexcept {
    return reductionPublication_.read(dsp::ReductionPublication::kKeysBusSlot, 0, frame) &&
           isPlaying_.load(std::memory_order_acquire);
}

std::uint64_t AudioEngine::trackTelemetryGeneration(std::int32_t trackIndex) const noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks))
        return 0;
    return trackGeneration_[static_cast<std::size_t>(trackIndex)].load(std::memory_order_acquire);
}

std::size_t AudioEngine::readSpectrumSamples(float *dest, std::size_t max) noexcept {
    return spectrumBuffer_.read(dest, max);
}

void AudioEngine::setSpectrumTrackIndex(std::int32_t trackIndex) noexcept {
    const std::int32_t previous =
        analysisTrackIndex_.exchange(trackIndex, std::memory_order_relaxed);
    if (previous != trackIndex) {
        requestSpectrumReset();
    }
}

void AudioEngine::setAnalysisTrackIndex(std::int32_t trackIndex) noexcept {
    setSpectrumTrackIndex(trackIndex);
}

std::int64_t AudioEngine::spectrumFrameStamp() const noexcept {
    return spectrumFrameStamp_.load(std::memory_order_relaxed);
}

std::uint64_t AudioEngine::spectrumDropCount() const noexcept {
    return spectrumDroppedBlocks_.load(std::memory_order_relaxed);
}

void AudioEngine::requestSpectrumReset() noexcept {
    spectrumResetRequested_.store(true, std::memory_order_relaxed);
}

std::array<std::int64_t, 3> AudioEngine::analysisCounters() const noexcept {
    return {
        static_cast<std::int64_t>(spectrumPublishedBlocks_.load(std::memory_order_relaxed)),
        static_cast<std::int64_t>(spectrumComputedBlocks_.load(std::memory_order_relaxed)),
        static_cast<std::int64_t>(reductionUpdateBlocks_.load(std::memory_order_relaxed)),
    };
}

void AudioEngine::notifySpectrumComputed() noexcept {
    spectrumComputedBlocks_.fetch_add(1, std::memory_order_relaxed);
}

float AudioEngine::unmaskReductionDb() const noexcept {
    return unmaskReductionDb_.load(std::memory_order_relaxed);
}

void AudioEngine::requestFxReset() noexcept {
    // Lock-free flag consumed at the next block boundary: the audio thread resets the
    // EQ and limiter states itself, so the control thread never touches the DSP objects.
    fxResetRequested_.store(true, std::memory_order_release);
}

std::vector<float> AudioEngine::sampleChannelEqCurve(double sampleRate,
                                                     const dsp::ChannelEqParams &params,
                                                     std::span<const double> freqsHz) {
    // UI/background thread only: builds a throwaway EQ, no realtime constraints.
    dsp::ChannelEq eq;
    eq.prepare(sampleRate);
    eq.setParams(params);
    std::vector<float> curve(freqsHz.size());
    for (std::size_t index = 0; index < freqsHz.size(); ++index) {
        curve[index] = eq.magnitudeDbAt(freqsHz[index]);
    }
    return curve;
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
    const std::uint64_t telemetryEpoch = reductionPublication_.epoch();
    const bool transportActive = isPlaying_.load(std::memory_order_acquire);
    std::int64_t currentPlayhead =
        transportActive ? playheadFrames_.load(std::memory_order_relaxed) : 0;
    if (!transportActive) {
        std::fill(output, output + totalFrames * 2, 0.0F);
        // Spec 008: no limiter is running while the transport is stopped, so the GR
        // meter must not show a stale value.
        masterGainReductionDb_.store(0.0F, std::memory_order_relaxed);
    } else {

        // 1. The transport owns the output buffer: every block starts from silence.
        std::fill(output, output + totalFrames * 2, 0.0F);

        // Spec 008: consume a pending FX reset at the block boundary. All DSP objects live
        // on this thread, so the reset is lock-free flag exchange only (no locks, no I/O).
        if (fxResetRequested_.exchange(false, std::memory_order_acq_rel)) {
            masterLimiter_.reset();
            // Spec 009: no reverb tail survives a stop/rewind/seek/project switch.
            signalPath_.reset();
        }
        if (spectrumResetRequested_.exchange(false, std::memory_order_acq_rel)) {
            spectrumBuffer_.reset();
            spectrumFrameStamp_.store(0, std::memory_order_relaxed);
        }

        // Spec 008: latch the FX parameters once per block (relaxed loads; the DSP setters
        // recompute coefficients only when a value actually changed).
        std::array<dsp::ChannelEqParams, dsp::kMaxTracks> eqParams{};
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            dsp::ChannelEqParams &params = eqParams[track];
            params.enabled = eqEnabled_[track].load(std::memory_order_relaxed);
            params.hpfEnabled = eqHpfEnabled_[track].load(std::memory_order_relaxed);
            params.hpfFreqHz = eqHpfFreqHz_[track].load(std::memory_order_relaxed);
            params.lowGainDb = eqLowGainDb_[track].load(std::memory_order_relaxed);
            params.midGainDb = eqMidGainDb_[track].load(std::memory_order_relaxed);
            params.midFreqHz = eqMidFreqHz_[track].load(std::memory_order_relaxed);
            params.highGainDb = eqHighGainDb_[track].load(std::memory_order_relaxed);
        }
        dsp::MasterLimiterParams limiterParams{};
        limiterParams.enabled = limiterEnabled_.load(std::memory_order_relaxed);
        limiterParams.ceilingDb = limiterCeilingDb_.load(std::memory_order_relaxed);
        limiterParams.releaseMs = limiterReleaseMs_.load(std::memory_order_relaxed);
        masterLimiter_.setParams(limiterParams);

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
        std::array<dsp::SignalPathTrack, dsp::kMaxTracks> spTracks{};

        std::size_t offset = 0;
        const std::int32_t selectedAnalysisTrack =
            analysisTrackIndex_.load(std::memory_order_relaxed);
        signalPath_.setTapBuffer(
            selectedAnalysisTrack >= 0 ? analysisTrackBuffer_.data() : nullptr,
            static_cast<std::size_t>(selectedAnalysisTrack >= 0 ? selectedAnalysisTrack : -1));

        // The audio thread announces that it reads the clip payloads. The counter and the
        // payload pointers use seq_cst, so the control thread either sees a running callback
        // (and keeps the retired payload alive) or the callback sees the cleared slot pointer
        // (and never touches the freed payload).
        audioReaders_.fetch_add(1, std::memory_order_seq_cst);
        const auto styleSnapshot = styleSnapshot_.load();
        while (offset < totalFrames) {
            const std::size_t chunkFrames = std::min(kMaxCallbackFrames, totalFrames - offset);
            float *chunkOutput = output + offset * 2;
            const std::int64_t blockEnd = currentPlayhead + static_cast<std::int64_t>(chunkFrames);
            std::size_t activeTracks = 0;

            for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
                if (recording && static_cast<std::int32_t>(track) == recordingTrack) {
                    continue;
                }
                const auto generation = trackGeneration_[track].load();
                const auto &slots = trackClips_[track];

                // Cheap pre-scan: a track without an overlapping clip is not mixed at all.
                bool hasOverlap = false;
                for (const auto &slot : slots) {
                    if (slot.payload.load(std::memory_order_seq_cst) == nullptr) {
                        continue;
                    }
                    const std::int64_t clipStart = slot.startFrame.load(std::memory_order_relaxed);
                    const std::int64_t clipLength =
                        slot.lengthFrames.load(std::memory_order_relaxed);
                    if (clipLength <= 0) {
                        continue;
                    }
                    if (clipStart + clipLength <= currentPlayhead || clipStart >= blockEnd) {
                        continue;
                    }
                    hasOverlap = true;
                    break;
                }
                if (!hasOverlap) {
                    continue;
                }

                auto &scratch = trackScratch_[track];
                std::fill_n(scratch.data(), chunkFrames * 2, 0.0F);

                // Every clip of the track is summed into the same stereo scratch buffer.
                for (const auto &slot : slots) {
                    const ClipPayload *payload = slot.payload.load(std::memory_order_seq_cst);
                    if (payload == nullptr || payload->channels == 0) {
                        continue;
                    }
                    const std::int64_t clipStart = slot.startFrame.load(std::memory_order_relaxed);
                    const std::int64_t clipLength =
                        slot.lengthFrames.load(std::memory_order_relaxed);
                    if (clipLength <= 0) {
                        continue;
                    }
                    const std::int64_t clipEnd = clipStart + clipLength;
                    if (clipEnd <= currentPlayhead || clipStart >= blockEnd) {
                        continue;
                    }

                    const std::int64_t trim = slot.trimStartFrames.load(std::memory_order_relaxed);
                    const std::int64_t overlapStart = std::max(currentPlayhead, clipStart);
                    const std::int64_t overlapEnd = std::min(blockEnd, clipEnd);
                    const std::size_t destFrame =
                        static_cast<std::size_t>(overlapStart - currentPlayhead);
                    const std::size_t sourceFrame =
                        static_cast<std::size_t>(trim + (overlapStart - clipStart));
                    if (sourceFrame >= payload->totalFrames) {
                        continue;
                    }
                    const std::size_t framesToCopy =
                        std::min(static_cast<std::size_t>(overlapEnd - overlapStart),
                                 payload->totalFrames - sourceFrame);
                    if (framesToCopy == 0) {
                        continue;
                    }

                    if (payload->channels == 1) {
                        for (std::size_t frame = 0; frame < framesToCopy; ++frame) {
                            const float sample = payload->samples[sourceFrame + frame];
                            scratch[(destFrame + frame) * 2] += sample;
                            scratch[(destFrame + frame) * 2 + 1] += sample;
                        }
                    } else {
                        for (std::size_t frame = 0; frame < framesToCopy; ++frame) {
                            scratch[(destFrame + frame) * 2] +=
                                payload->samples[(sourceFrame + frame) * 2];
                            scratch[(destFrame + frame) * 2 + 1] +=
                                payload->samples[(sourceFrame + frame) * 2 + 1];
                        }
                    }
                }

                // Drop a clip scan that raced with retirement before touching DSP state.
                if (trackGeneration_[track].load() != generation) {
                    continue;
                }

                dsp::TrackMixParams params;
                params.gain = trackGain_[track].load(std::memory_order_relaxed);
                params.pan = trackPan_[track].load(std::memory_order_relaxed);
                params.muted = trackMuted_[track].load(std::memory_order_relaxed);
                params.solo = trackSolo_[track].load(std::memory_order_relaxed);

                const bool audible = trackIsAudible(params, anySolo);
                if (audible && params.gain > 0.0F) {
                    const auto [panLeft, panRight] = panGains(params.pan);
                    float trackPeak = peaks[track];
                    // The scratch buffer is always stereo-interleaved (mono clips were
                    // duplicated into L/R above), so the peak meter reads L and R separately.
                    for (std::size_t frame = 0; frame < chunkFrames; ++frame) {
                        trackPeak = std::max(trackPeak,
                                             std::abs(scratch[frame * 2]) * params.gain * panLeft);
                        trackPeak = std::max(trackPeak, std::abs(scratch[frame * 2 + 1]) *
                                                            params.gain * panRight);
                    }
                    peaks[track] = trackPeak;
                }

                // The global solo state is known on the audio thread, but a soloed track
                // without an overlapping clip is absent from this block's span. Normalise
                // solo into mute so SignalPath still silences every other track then.
                params.muted = !audible;
                params.solo = false;

                // Spec 014: hand the track to SignalPath (EQ, role, reverb send). The
                // scratch buffer is always stereo-interleaved.
                views[activeTracks] = dsp::TrackBufferView{scratch.data(), 2, chunkFrames};
                mixParams[activeTracks] = params;
                auto &spt = spTracks[activeTracks];
                spt.trackIndex = track;
                spt.trackId = generation;
                spt.data = scratch.data();
                spt.channels = 2;
                spt.numFrames = chunkFrames;
                spt.sourceTrackIndex = static_cast<std::int32_t>(track);
                spt.mix = params;
                spt.eq = eqParams[track];
                spt.eqActive = eqEnabled_[track].load(std::memory_order_relaxed);
                spt.role =
                    static_cast<dsp::TrackRole>(trackRole_[track].load(std::memory_order_relaxed));
                spt.reverbSend = trackReverbSend_[track].load(std::memory_order_relaxed);
                spt.dynamicEqBandCount = 0;
                spt.unmaskBandCount = 0;
                spt.staticCarveBandCount = 0;

                // Spec 014: apply the active style preset's bands based on track role.
                if (spt.role == dsp::TrackRole::Vocal && styleSnapshot.dynamicEqEnabled) {
                    const std::size_t n = styleSnapshot.dynamicEqBandCount;
                    spt.dynamicEqBandCount = n;
                    for (std::size_t b = 0; b < n; ++b) {
                        spt.dynamicEqBands[b] = styleSnapshot.dynamicEqBands[b];
                    }
                }
                if (spt.role == dsp::TrackRole::Keys) {
                    const std::int32_t mode = styleSnapshot.unmaskMode;
                    if (mode == 1) {
                        spt.unmaskMode = dsp::UnmaskingMode::StaticCarve;
                        const std::size_t n = styleSnapshot.staticCarveBandCount;
                        spt.staticCarveBandCount = n;
                        for (std::size_t b = 0; b < n; ++b) {
                            spt.staticCarveBands[b] = styleSnapshot.staticCarveBands[b];
                        }
                    } else if (mode == 2) {
                        spt.unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
                        const std::size_t n = styleSnapshot.unmaskBandCount;
                        spt.unmaskBandCount = n;
                        for (std::size_t b = 0; b < n; ++b) {
                            spt.unmaskBands[b] = styleSnapshot.unmaskBands[b];
                        }
                    }
                }

                ++activeTracks;
            }

            // Spec 014: one shared signal path.
            const auto smartReverbParams = dsp::reverbParamsFromSnapshot(styleSnapshot);
            signalPath_.process(
                std::span<const dsp::SignalPathTrack>(spTracks.data(), activeTracks), chunkOutput,
                chunkFrames, masterGain, limiterParams, smartReverbParams,
                styleIntensity_.load(std::memory_order_relaxed),
                styleBypass_.load(std::memory_order_relaxed));

            // Spec 014 T4: publish the selected track's post-EQ signal for spectrum analysis.
            if (transportActive && selectedAnalysisTrack >= 0 &&
                signalPath_.tappedFrames() == chunkFrames) {
                const std::size_t sampleCount = chunkFrames * 2;
                std::size_t dropped = 0;
                const std::size_t written = spectrumBuffer_.writeOverwrite(
                    analysisTrackBuffer_.data(), sampleCount, dropped);
                if (dropped > 0) {
                    spectrumDroppedBlocks_.fetch_add(1, std::memory_order_relaxed);
                }
                spectrumFrameStamp_.store(currentPlayhead, std::memory_order_relaxed);
                if (written == sampleCount) {
                    spectrumPublishedBlocks_.fetch_add(1, std::memory_order_relaxed);
                }
            }

            // Spec 008: GR published later.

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
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            trackPeak_[track].store(peaks[track], std::memory_order_relaxed);
        }
    }

    // Spec 013: reference tone generator (lock-free, no allocs).
    const std::int32_t remaining = refToneFramesRemaining_.load(std::memory_order_relaxed);
    if (remaining > 0) {
        const float freq = refToneFreqHz_.load(std::memory_order_relaxed);
        const std::int32_t srVal = latencySampleRate_.load(std::memory_order_relaxed);
        const std::int32_t sampleRate = srVal > 0 ? srVal : kDefaultOutputSampleRate;
        const std::int32_t total = refToneTotalFrames_.load(std::memory_order_relaxed);
        const std::int32_t done = total - remaining;
        // use actual sample rate
        const float sr = static_cast<float>(sampleRate);
        const float fade = (sr * 0.010F > 0.0F) ? (sr * 0.010F) : 480.0F;
        const float phaseInc = (freq * 6.2831853F) / sr;
        for (std::size_t i = 0; i < totalFrames; ++i) {
            float env = 1.0F;
            const float idx = static_cast<float>(done + static_cast<std::int32_t>(i));
            if (idx < fade)
                env = idx / fade;
            const float remainingIdx =
                static_cast<float>(total - (done + static_cast<std::int32_t>(i)));
            if (remainingIdx < fade)
                env = std::min(env, remainingIdx / fade);
            const float sample = std::sin(refTonePhase_) * env * 0.2511886F; // -12 dBFS
            refTonePhase_ += phaseInc;
            if (refTonePhase_ > 6.2831853F)
                refTonePhase_ -= 6.2831853F;
            output[i * 2] = std::clamp(output[i * 2] + sample, -1.0F, 1.0F);
            output[i * 2 + 1] = std::clamp(output[i * 2 + 1] + sample, -1.0F, 1.0F);
        }
        const std::int32_t newRemaining = remaining - static_cast<std::int32_t>(totalFrames);
        refToneFramesRemaining_.store(newRemaining > 0 ? newRemaining : 0,
                                      std::memory_order_relaxed);
    }

    // 4. Advance the transport clock once per callback.
    if (transportActive) {
        playheadFrames_.store(currentPlayhead, std::memory_order_relaxed);
    }

    // Spec 008: publish the limiter gain reduction of the last block (<= 0 dB; 0 dB
    // when the limiter is off or nothing was limited).
    if (transportActive && telemetryEpoch == reductionPublication_.epoch()) {
        masterGainReductionDb_.store(signalPath_.lastMasterGainReductionDb(),
                                     std::memory_order_relaxed);
        unmaskReductionDb_.store(signalPath_.lastUnmaskReductionDb(), std::memory_order_relaxed);
        for (std::size_t b = 0; b < dsp::DynamicBiquadEQ::kMaxBands; ++b) {
            styleDynamicReductionDb_[b].store(signalPath_.lastDynamicBandReductionDb(b, 0),
                                              std::memory_order_relaxed);
            styleDynamicReductionDb_[dsp::DynamicBiquadEQ::kMaxBands + b].store(
                signalPath_.lastDynamicBandReductionDb(b, 1), std::memory_order_relaxed);
        }
        for (std::size_t b = 0; b < dsp::SidechainUnmasker::kMaxBands; ++b) {
            styleUnmaskReductionDb_[b].store(signalPath_.lastUnmaskBandReductionDb(b),
                                             std::memory_order_relaxed);
        }
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            const auto generation = trackGeneration_[track].load(std::memory_order_relaxed);
            reductionPublication_.publish(telemetryEpoch,
                                          signalPath_.trackReductionFrame(track, generation));
        }
        reductionPublication_.publish(telemetryEpoch, signalPath_.keysReductionFrame());
        reductionUpdateBlocks_.fetch_add(1, std::memory_order_relaxed);
    } else {
        masterGainReductionDb_.store(0.0F, std::memory_order_relaxed);
        unmaskReductionDb_.store(0.0F, std::memory_order_relaxed);
        for (auto &value : styleDynamicReductionDb_) {
            value.store(0.0F, std::memory_order_relaxed);
        }
        for (auto &value : styleUnmaskReductionDb_) {
            value.store(0.0F, std::memory_order_relaxed);
        }
    }

    // 5. Publish the per-track and master peaks for the UI meters.
    float peakLeft = 0.0F;
    float peakRight = 0.0F;
    for (std::size_t frame = 0; frame < totalFrames; ++frame) {
        peakLeft = std::max(peakLeft, std::abs(output[frame * 2]));
        peakRight = std::max(peakRight, std::abs(output[frame * 2 + 1]));
    }
    if (!transportActive) {
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            trackPeak_[track].store(0.0F, std::memory_order_relaxed);
        }
    }
    masterPeakLeft_.store(peakLeft, std::memory_order_relaxed);
    masterPeakRight_.store(peakRight, std::memory_order_relaxed);

    // Spec 014 T4: spectrum now taps the selected track, not the master mix.
    (void)transportActive;

    // 6. The audio thread does not read the clip payloads any more: the control thread
    //    may free the retired ones now.
    if (transportActive) {
        audioReaders_.fetch_sub(1, std::memory_order_seq_cst);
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
    const std::int32_t sampleRate =
        stream ? stream->getSampleRate() : latencySampleRate_.load(std::memory_order_relaxed);
    if (stream && sampleRate > 0) {
        const std::int64_t autoFrames =
            static_cast<std::int64_t>(estimate * static_cast<double>(sampleRate) / 1000.0);
        autoLatencyOffsetFrames_.store(autoFrames, std::memory_order_relaxed);
        autoLatencyAvailable_.store(true, std::memory_order_relaxed);
        latencySampleRate_.store(sampleRate, std::memory_order_relaxed);
    }
    // Keep the core-dsp mirror consistent with the latest estimate.
    {
        dsp::LatencyState state = overdubEngine_.latencyState();
        state.autoOffsetFrames = autoLatencyOffsetFrames_.load(std::memory_order_relaxed);
        state.autoAvailable = autoLatencyAvailable_.load(std::memory_order_relaxed);
        state.autoEnabled = autoLatencyEnabled_.load(std::memory_order_relaxed);
        state.manualOffsetMs = manualLatencyOffsetMs_.load(std::memory_order_relaxed);
        state.sampleRate = latencySampleRate_.load(std::memory_order_relaxed);
        overdubEngine_.updateLatencyState(state);
    }
    return estimate + static_cast<double>(manualLatencyOffsetMs_.load(std::memory_order_relaxed));
}

void AudioEngine::setManualLatencyOffsetMs(float offsetMs) noexcept {
    manualLatencyOffsetMs_.store(std::clamp(offsetMs, -50.0F, 100.0F), std::memory_order_relaxed);
    dsp::LatencyState state = overdubEngine_.latencyState();
    state.manualOffsetMs = manualLatencyOffsetMs_.load(std::memory_order_relaxed);
    state.sampleRate = latencySampleRate_.load(std::memory_order_relaxed);
    state.autoOffsetFrames = autoLatencyOffsetFrames_.load(std::memory_order_relaxed);
    state.autoAvailable = autoLatencyAvailable_.load(std::memory_order_relaxed);
    state.autoEnabled = autoLatencyEnabled_.load(std::memory_order_relaxed);
    overdubEngine_.updateLatencyState(state);
}

void AudioEngine::setAutoLatencyEnabled(bool enabled) noexcept {
    autoLatencyEnabled_.store(enabled, std::memory_order_relaxed);
    // Keep the core-dsp mirror in sync on the control thread.
    dsp::LatencyState state = overdubEngine_.latencyState();
    state.autoEnabled = enabled;
    state.manualOffsetMs = manualLatencyOffsetMs_.load(std::memory_order_relaxed);
    state.autoOffsetFrames = autoLatencyOffsetFrames_.load(std::memory_order_relaxed);
    state.autoAvailable = autoLatencyAvailable_.load(std::memory_order_relaxed);
    state.sampleRate = latencySampleRate_.load(std::memory_order_relaxed);
    overdubEngine_.updateLatencyState(state);
}

bool AudioEngine::isAutoLatencyEnabled() const noexcept {
    return autoLatencyEnabled_.load(std::memory_order_relaxed);
}

std::int64_t AudioEngine::autoLatencyOffsetFrames() const noexcept {
    return autoLatencyOffsetFrames_.load(std::memory_order_relaxed);
}

bool AudioEngine::autoLatencyAvailable() const noexcept {
    return autoLatencyAvailable_.load(std::memory_order_relaxed);
}

std::int64_t AudioEngine::totalLatencyOffsetFrames() const noexcept {
    const std::int32_t sampleRate = latencySampleRate_.load(std::memory_order_relaxed) > 0
                                        ? latencySampleRate_.load(std::memory_order_relaxed)
                                        : kDefaultOutputSampleRate;
    const float manualMs = manualLatencyOffsetMs_.load(std::memory_order_relaxed);
    const std::int64_t manualFrames =
        std::llround(static_cast<double>(manualMs) * static_cast<double>(sampleRate) / 1000.0);
    std::int64_t automatic = 0;
    if (autoLatencyEnabled_.load(std::memory_order_relaxed) &&
        autoLatencyAvailable_.load(std::memory_order_relaxed)) {
        automatic = autoLatencyOffsetFrames_.load(std::memory_order_relaxed);
    }
    return automatic + manualFrames;
}

std::int64_t
AudioEngine::computeClipStartFrame(std::int64_t engineFrameAtRecordStart) const noexcept {
    return engineFrameAtRecordStart - totalLatencyOffsetFrames();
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

void AudioEngine::playReferenceTone(float freqHz, std::int32_t durationMs) noexcept {
    if (!std::isfinite(freqHz) || freqHz <= 0.0F) {
        refToneFramesRemaining_.store(0, std::memory_order_relaxed);
        return;
    }
    const std::int32_t sr = latencySampleRate_.load(std::memory_order_relaxed);
    const std::int32_t sampleRate = sr > 0 ? sr : kDefaultOutputSampleRate;
    // Ensure the output stream is running even when the transport is stopped, so the
    // reference tone is actually audible.
    {
        std::lock_guard<std::mutex> lock(controlMutex_);
        if (!outputStream_) {
            if (openOutputStream(sampleRate) == oboe::Result::OK && outputStream_) {
                const auto actualSampleRate = outputStream_->getSampleRate();
                if (actualSampleRate > 0) {
                    latencySampleRate_.store(actualSampleRate, std::memory_order_relaxed);
                }
                static_cast<void>(outputStream_->requestStart());
            }
        }
    }
    const std::int32_t actualSr = latencySampleRate_.load(std::memory_order_relaxed);
    const std::int32_t rate = actualSr > 0 ? actualSr : sampleRate;
    const std::int32_t total =
        static_cast<std::int32_t>(static_cast<std::int64_t>(durationMs) * rate / 1000);
    refToneFreqHz_.store(freqHz, std::memory_order_relaxed);
    refToneTotalFrames_.store(total, std::memory_order_relaxed);
    refTonePhase_ = 0.0F;
    refToneFramesRemaining_.store(total, std::memory_order_release);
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
