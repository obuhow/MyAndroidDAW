#include "AudioEngine.h"
#include "dsp/StylePresetTransaction.h"

#include <oboe/AudioStreamBuilder.h>

#include <algorithm>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <functional>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <tuple>
#include <unistd.h>
#include <utility>

#include <android/log.h>

#include "dsp/PitchTracker.h"
#include "dsp/WavFile.h"
#include "dsp/m5/M5FeatureExtractor.h"
#include "dsp/m5/M5RenderPreparation.h"
#include "dsp/m5/M5ResidentReader.h"

#ifdef M5_PREPARATION_MEMORY_WITNESS
#include "M5PreparationMemoryScope.h"
#else
#define M5_PREPARATION_MEMORY(name) static_cast<void>(0)
#endif

namespace daw {
#ifdef AUDIO_ENGINE_HOST_TEST
namespace test {
void (*beforeOutputTelemetry)() = nullptr;
void (*beforeM5PcmRead)() = nullptr;
void (*outputWaitingForReaders)() = nullptr;
void (*beforeM5ActivationCommit)() = nullptr;
void (*afterTransportStartOperation)() = nullptr;
void (*beforeM5Render)(const dsp::m5::M5RenderWorkRequest &, const std::atomic_bool &) = nullptr;
void (*beforeM5WorkerCompletion)(const dsp::m5::M5StreamCompletion &) = nullptr;
void (*afterM5Capture)(const dsp::m5::M5RenderWorkRequest &) = nullptr;
thread_local std::function<void()> beforeM5VoiceAnalysis;
thread_local std::function<bool(std::int64_t)> beforeM5RenderPcmRead;
void (*beforeM5PublicationLock)() = nullptr;
void (*beforeM5DeferredCapture)() = nullptr;
void (*afterM5WorkerDelivery)() = nullptr;
void (*insideM5PublicationLock)() = nullptr;
void (*afterM5ShutdownInvalidation)() = nullptr;
void (*afterTransportCommandPublication)() = nullptr;
void (*afterRunningSeekPublication)() = nullptr;
} // namespace test
#endif

namespace {
constexpr std::size_t kWorkerChunkFrames = 4096;
constexpr auto kWorkerSleep = std::chrono::milliseconds(2);

dsp::m5::M5PcmStatus readM5Pcm(void *context, std::int64_t sample,
                               std::span<float> output) noexcept {
    using namespace dsp::m5;
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::beforeM5PcmRead)
        test::beforeM5PcmRead();
#endif
    const auto &resource = *static_cast<const M5PcmResource *>(context);
    const auto &config = resource.store().config();
    const M5ResidentPcmReader reader(resource.pagePool(), config.identity, config.channels,
                                     config.pageFrames, config.startSample, config.endSample,
                                     resource.residentGeneration());
    switch (reader.read(sample, output, config.identity)) {
    case M5CacheStatus::Ready:
        return M5PcmStatus::Ready;
    case M5CacheStatus::Missing:
        return M5PcmStatus::Missing;
    case M5CacheStatus::Stale:
        return M5PcmStatus::Stale;
    case M5CacheStatus::Invalid:
        return M5PcmStatus::Invalid;
    default:
        return M5PcmStatus::Unavailable;
    }
}

dsp::m5::M5PreparedPcm bindM5Pcm(const dsp::m5::M5PcmResource &resource) noexcept {
    const auto &metadata = resource.metadata();
    return {const_cast<dsp::m5::M5PcmResource *>(&resource),
            readM5Pcm,
            metadata.dependencyIdentity,
            metadata.dependencyIdentity,
            metadata.sampleRate,
            metadata.startSample,
            metadata.endSample,
            true};
}

std::uint64_t nextM5Serial(std::atomic<std::uint64_t> &lastIssued) noexcept {
    auto previous = lastIssued.load(std::memory_order_relaxed);
    for (;;) {
        if (previous == std::numeric_limits<std::uint64_t>::max())
            return 0;
        if (lastIssued.compare_exchange_weak(previous, previous + 1, std::memory_order_relaxed))
            return previous + 1;
    }
}

std::uint64_t allocateM5EngineEpoch() {
    static std::atomic<std::uint64_t> lastIssued{0};
    if (const auto epoch = nextM5Serial(lastIssued); epoch != 0)
        return epoch;
    throw std::overflow_error("AudioEngine epochs exhausted");
}

std::shared_ptr<dsp::m5::M5MemoryReservation::Ledger> productionM5MemoryLedger() {
    static const auto ledger = std::make_shared<dsp::m5::M5MemoryReservation::Ledger>();
    return ledger;
}

std::shared_ptr<dsp::m5::M5DiskReservation::Ledger> productionM5DiskLedger() {
    using namespace dsp::m5;
    static const auto ledger = std::make_shared<M5DiskReservation::Ledger>(
        0, M5MetadataAllocator<char>{productionM5MemoryLedger(), M5RenderBudget::kAggregate});
    return ledger;
}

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

bool isM5TunedTrack(const dsp::m5::M5SignalPathConfig &config, dsp::TrackRole role,
                    dsp::M5KeysRole keysRole) noexcept {
    if (!config.enabled)
        return false;
    if (role == dsp::TrackRole::Keys)
        return keysRole == dsp::M5KeysRole::Riff ? config.requireTunedKeys
                                                 : config.requireTunedBass;
    return role == dsp::TrackRole::Bass && config.requireTunedBass;
}
} // namespace

AudioEngine::AudioEngine() : AudioEngine(productionM5DiskLedger()) {}

AudioEngine::AudioEngine(std::shared_ptr<dsp::m5::M5DiskReservation::Ledger> diskLedger)
    : m5EngineEpoch_(allocateM5EngineEpoch()),
      m5Coordinator_(&m5Quota_, 2, 1, {}, std::move(diskLedger), productionM5MemoryLedger()) {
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
    for (auto &role : trackM5KeysRole_)
        role.store(static_cast<std::uint8_t>(dsp::M5KeysRole::Riff), std::memory_order_relaxed);
    unmaskReductionDb_.store(0.0F, std::memory_order_relaxed);
}

class AudioEngine::StreamCallback final : public oboe::AudioStreamDataCallback,
                                          public oboe::AudioStreamErrorCallback {
  public:
    void admit(AudioEngine &engine) noexcept { engine_.store(&engine); }
    void revoke() noexcept { engine_.store(nullptr); }
    void drain(bool output = false) const noexcept {
#ifdef AUDIO_ENGINE_HOST_TEST
        if (output && readers_.load() != 0 && test::outputWaitingForReaders)
            test::outputWaitingForReaders();
#else
        static_cast<void>(output);
#endif
        while (readers_.load() != 0)
            std::this_thread::yield();
    }

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream *stream, void *data,
                                          int32_t frames) override {
        const Read read(*this);
        if (read.engine)
            return read.engine->onAudioReady(stream, data, frames);
        if (stream && stream->getDirection() == oboe::Direction::Output &&
            stream->getFormat() == oboe::AudioFormat::Float && stream->getChannelCount() == 2 &&
            data && frames > 0)
            std::fill_n(static_cast<float *>(data), static_cast<std::size_t>(frames) * 2, 0.0F);
        return oboe::DataCallbackResult::Stop;
    }

    void onErrorBeforeClose(oboe::AudioStream *stream, oboe::Result error) override {
        const Read read(*this);
        if (read.engine)
            read.engine->onErrorBeforeClose(stream, error);
    }

    void onErrorAfterClose(oboe::AudioStream *stream, oboe::Result error) override {
        const Read read(*this);
        if (read.engine)
            read.engine->onErrorAfterClose(stream, error);
    }

  private:
    // Both operations are sequentially consistent with revoke() and drain(). A
    // reader which saw the engine must have announced itself before revocation.
    // Later entries may still use this stream-owned proxy, but cannot use the engine.
    struct Read {
        explicit Read(StreamCallback &callback) noexcept : owner(callback) {
            owner.readers_.fetch_add(1);
            engine = owner.engine_.load();
        }
        ~Read() { owner.readers_.fetch_sub(1); }
        StreamCallback &owner;
        AudioEngine *engine;
    };
    static_assert(std::atomic<AudioEngine *>::is_always_lock_free);
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    std::atomic<AudioEngine *> engine_{nullptr};
    std::atomic<unsigned> readers_{0};
};

class AudioEngine::CompetingTransportCommand {
  public:
    explicit CompetingTransportCommand(AudioEngine &engine) : engine_(engine) {
        {
            const std::lock_guard intent(engine_.transportIntentMutex_);
            if (engine_.transportCommandSerial_ != std::numeric_limits<std::uint64_t>::max())
                ++engine_.transportCommandSerial_;
            ++engine_.competingTransportCommands_;
        }
#ifdef AUDIO_ENGINE_HOST_TEST
        if (test::afterTransportCommandPublication)
            test::afterTransportCommandPublication();
#endif
    }
    ~CompetingTransportCommand() {
        const std::lock_guard intent(engine_.transportIntentMutex_);
        --engine_.competingTransportCommands_;
    }
    CompetingTransportCommand(const CompetingTransportCommand &) = delete;
    CompetingTransportCommand &operator=(const CompetingTransportCommand &) = delete;

  private:
    AudioEngine &engine_;
};

AudioEngine::~AudioEngine() {
    shutdownM5Preparation();
    {
        const std::lock_guard operation(streamOperationMutex_);
        ControlLock lock(controlMutex_);
        m5ProjectClosed_ = true;
        stopRecordingLocked(lock);
        stopPlaybackLocked(lock);
        for (const auto &lane : trackClips_)
            for (const auto &slot : lane)
                if (slot.owner)
                    slot.owner->removeProjectOwner();
    }
}

bool AudioEngine::startRecording(const std::string &filePath, dsp::InputSource source,
                                 std::int32_t inputDeviceId, std::int32_t captureProfile,
                                 bool allowDuplicatedCapture, std::int32_t trackIndex,
                                 std::int64_t startFrame) {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    return startRecordingLocked(lock, filePath, source, inputDeviceId, captureProfile,
                                allowDuplicatedCapture, trackIndex, startFrame);
}

void AudioEngine::stopRecording() {
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    stopRecordingLocked(lock);
}

bool AudioEngine::startPlayback(const std::string &filePath) {
    std::unique_lock preparation(m5OperationMutex_, std::defer_lock);
    std::unique_lock operation(streamOperationMutex_, std::defer_lock);
    const CompetingTransportCommand command(*this);
    preparation.lock();
    operation.lock();
    ControlLock lock(controlMutex_);
    return startPlaybackLocked(lock, filePath);
}

void AudioEngine::stopPlayback() {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    stopPlaybackLocked(lock);
}

bool AudioEngine::startRecordingLocked(ControlLock &lock, const std::string &filePath,
                                       dsp::InputSource source, std::int32_t inputDeviceId,
                                       std::int32_t captureProfile, bool allowDuplicatedCapture,
                                       std::int32_t trackIndex, std::int64_t startFrame) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        recordingError_ = "Invalid recording track index";
        return false;
    }
    const std::int32_t requestedDeviceId = inputDeviceId == 0 ? oboe::kUnspecified : inputDeviceId;
    if (workerMode_ == WorkerMode::Recording) {
        recordingError_ = "A recording is already open";
        return false;
    }
    stopActiveM5Locked(lock);
    const auto stoppedPosition = playheadFrames();
    const bool transportRunning = isTransportActive();
    captureBuffer_.reset();
    rawInputPeakLeft_.store(0.0F, std::memory_order_relaxed);
    rawInputPeakRight_.store(0.0F, std::memory_order_relaxed);
    routedPeak_.store(0.0F, std::memory_order_relaxed);
    channelDifference_.store(0.0F, std::memory_order_relaxed);
    duplicatedChannelBlocks_.store(0, std::memory_order_relaxed);
    recordingError_.clear();
    recordingCleanupError_.clear();
    inputStreamDiagnostics_ = "Input stream not opened";
    recordingSource_ = source;
    allowDuplicatedCapture_ = allowDuplicatedCapture;
    recordingChannels_ = channelsFor(source);
    recordingFailure_.store(RecordingFailure::None, std::memory_order_relaxed);
    captureOverrunCount_.store(0, std::memory_order_relaxed);
    acceptedCaptureFrames_.store(0, std::memory_order_relaxed);
    lostCaptureFrames_.store(0, std::memory_order_relaxed);
    recordedFrames_.store(0, std::memory_order_relaxed);
    inputStreamError_.store(false, std::memory_order_relaxed);
    recordingTrackIndex_.store(trackIndex, std::memory_order_relaxed);
    std::shared_ptr<oboe::AudioStream> candidate;
    lock.unlock();
    const oboe::Result openResult = openInputStream(requestedDeviceId, captureProfile, candidate);
    lock.lock();
    inputStream_ = std::move(candidate);
    if (openResult != oboe::Result::OK || !inputStream_) {
        recordingError_ = "Could not open input stream (Oboe result " +
                          std::to_string(static_cast<int>(openResult)) + ")";
        closeInputStream(lock);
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
        closeInputStream(lock);
        return false;
    }
    if (requestedDeviceId != oboe::kUnspecified && actualDeviceId != requestedDeviceId) {
        recordingError_ = "Opened device ID " + std::to_string(actualDeviceId) +
                          " instead of requested input device ID " +
                          std::to_string(requestedDeviceId);
        closeInputStream(lock);
        return false;
    }
    if (inputStream_->getFormat() != oboe::AudioFormat::Float ||
        actualSampleRate != kDefaultOutputSampleRate) {
        recordingError_ = "Input must deliver float PCM at the 48000 Hz project rate";
        closeInputStream(lock);
        return false;
    }
    if (actualApi == oboe::AudioApi::AAudio) {
        // Mono In 1/2 are selected in software from the stereo USB pair. If the
        // HAL cannot preserve a real stereo mask there is no way to recover the
        // missing channel, so refuse the route instead of recording a duplicated one.
        if (inputMask != oboe::ChannelMask::Stereo) {
            recordingError_ = "Input channel mask is " + std::string(channelMaskName(inputMask)) +
                              ", not Stereo; Mono In 1/2 isolation cannot be guaranteed";
            closeInputStream(lock);
            return false;
        }
        if (hardwareChannels > 0 && hardwareChannels < actualChannels) {
            recordingError_ = "Hardware delivers " + std::to_string(hardwareChannels) +
                              " channel(s) while Oboe reports " + std::to_string(actualChannels) +
                              "; Android HAL is duplicating the capture instead of "
                              "providing independent input channels";
            closeInputStream(lock);
            return false;
        }
    }

    if (!transportRunning && !prepareTransportOutputLocked(lock, kDefaultOutputSampleRate)) {
        closeInputStream(lock);
        return false;
    }
    recordingOwnsOutput_ = !transportRunning;
    recordingFromStop_ = !transportRunning;
    recordStartFrame_ = transportRunning ? stoppedPosition : std::max<std::int64_t>(0, startFrame);
    firstCaptureFrame_.store(-1, std::memory_order_relaxed);
    takeAutoOffset_.reset();
    inputCallbackFrames_.reset();
    inputClockDeviceId_ = actualDeviceId;
    outputClockDeviceId_ = outputStream_->getDeviceId();
    invalidateAlignment();
    const auto sampleRate = static_cast<std::uint32_t>(actualSampleRate);
    const auto channels = recordingChannels_;
    {
        std::lock_guard<std::mutex> workerLock(workerMutex_);
        workerReady_ = false;
        workerSucceeded_ = false;
    }
    // Mark the target track as recording before the output stream starts: its previous
    // clip must not be audible while the new take is being captured.
    captureStream_.store(inputStream_.get(), std::memory_order_release);
    recordingActive_.store(true, std::memory_order_release);
    captureFinished_.store(false, std::memory_order_relaxed);
    workerMode_ = WorkerMode::Recording;
    workerThread_ = std::thread([this, filePath, sampleRate, channels]() {
        dsp::WavWriter writer;
        // Claim the name before opening with WavWriter (which truncates). Only
        // this take's newly created file may be removed on failure.
        const int fd = ::open(filePath.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        bool opened = false;
        if (fd >= 0) {
            ownedRecordingPath_ = filePath;
            opened = ::close(fd) == 0 &&
                     writer.open(filePath, sampleRate, channels, dsp::WavFormat::Pcm24);
        }
        if (!opened)
            failRecording(RecordingFailure::Open);
        publishWorkerResult(opened);
        if (!opened) {
            return;
        }

        std::array<float, kWorkerChunkFrames * 2> buffer{};
        while ((!captureFinished_.load(std::memory_order_acquire) ||
                captureBuffer_.availableToRead() > 0) &&
               recordingFailure_.load(std::memory_order_acquire) == RecordingFailure::None) {
            const std::size_t sampleCount = captureBuffer_.read(buffer.data(), buffer.size());
            if (sampleCount == 0) {
                std::this_thread::sleep_for(kWorkerSleep);
                continue;
            }
            const std::size_t frameCount = sampleCount / channels;
            if (sampleCount % channels != 0 || !writer.writeFrames(buffer.data(), frameCount)) {
                failRecording(RecordingFailure::Write);
                break;
            }
            recordedFrames_.fetch_add(static_cast<std::int64_t>(frameCount),
                                      std::memory_order_relaxed);
        }
        if (!writer.close())
            failRecording(RecordingFailure::Close);
    });
    lock.unlock();
    const bool workerReady = waitForWorkerResult();
    if (!workerReady && workerThread_.joinable())
        workerThread_.join();
    lock.lock();
    if (!workerReady) {
        recordingActive_.store(false, std::memory_order_release);
        finishRecordingFile(lock);
        workerMode_ = WorkerMode::None;
        closeInputStream(lock);
        if (recordingOwnsOutput_) {
            closeOutputStream(lock);
            recordingOwnsOutput_ = false;
        }
        return false;
    }

    if (recordingOwnsOutput_) {
        playheadFrames_.store(recordStartFrame_, std::memory_order_relaxed);
    }
    const bool outputStarted = !recordingOwnsOutput_ || startPreparedOutputLocked(lock);
    if (outputStarted)
        inputCallback_->admit(*this);
    lock.unlock();
    const bool inputStarted = outputStarted && inputStream_->requestStart() == oboe::Result::OK;
    lock.lock();
    if (!inputStarted) {
        failRecording(RecordingFailure::Start);
        stopRecordingLocked(lock);
        if (!transportRunning) {
            playheadFrames_.store(stoppedPosition, std::memory_order_relaxed);
        }
        return false;
    }
    return true;
}

void AudioEngine::stopRecordingLocked(ControlLock &lock) {
    if (workerMode_ != WorkerMode::Recording) {
        return;
    }
    refreshAlignmentLocked();
    finishedClipStartFrame_ = recordingClipStartFrameLocked();
    recordingActive_.store(false, std::memory_order_release);
    closeInputStream(lock);
    // No producer can still be inside a callback after closing the input.
    captureFinished_.store(true, std::memory_order_release);
    lock.unlock();
    if (workerThread_.joinable())
        workerThread_.join();
    lock.lock();
    finishRecordingFile(lock);
    workerMode_ = WorkerMode::None;
    captureBuffer_.reset();
    if (recordingOwnsOutput_) {
        isPlaying_.store(false, std::memory_order_release);
        closeOutputStream(lock);
        recordingOwnsOutput_ = false;
    }
    rawInputPeakLeft_.store(0.0F, std::memory_order_relaxed);
    rawInputPeakRight_.store(0.0F, std::memory_order_relaxed);
    routedPeak_.store(0.0F, std::memory_order_relaxed);
    channelDifference_.store(0.0F, std::memory_order_relaxed);
    duplicatedChannelBlocks_.store(0, std::memory_order_relaxed);
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }
}

void AudioEngine::failRecording(RecordingFailure failure) noexcept {
    auto expected = RecordingFailure::None;
    recordingFailure_.compare_exchange_strong(expected, failure, std::memory_order_acq_rel);
    recordingActive_.store(false, std::memory_order_release);
}

void AudioEngine::finishRecordingFile(ControlLock &lock) {
    if (recordedFrames() != acceptedCaptureFrames())
        failRecording(RecordingFailure::Incomplete);
    if (recordedFrames() == 0)
        failRecording(RecordingFailure::Empty);
    const auto path = std::exchange(ownedRecordingPath_, {});
    if (!path.empty() &&
        recordingFailure_.load(std::memory_order_acquire) != RecordingFailure::None) {
        lock.unlock();
        const auto cleanupError = ::unlink(path.c_str()) != 0 && errno != ENOENT ? errno : 0;
        lock.lock();
        if (cleanupError != 0)
            recordingCleanupError_ = std::error_code(cleanupError, std::generic_category());
    }
}

bool AudioEngine::startPlaybackLocked(ControlLock &lock, const std::string &filePath) {
    // Legacy single-take entry point: load it as the first timeline track. The studio UI
    // drives the mixer through addTrackClip() and startTransport() instead.
    if (!filePath.empty()) {
        auto payload = loadClipPayloadLocked(lock, filePath);
        if (!payload) {
            recordingError_ = "Clip must contain readable PCM at the 48000 Hz project rate";
            return false;
        }
        stopActiveM5Locked(lock);
        clearTrackClipsLocked(0);
        auto &slot = trackClips_[0][0];
        publishClipSlotLocked(slot, std::move(payload), 0, 0, 0);
        slot.clipId = 0;
    } else {
        stopActiveM5Locked(lock);
        clearTrackClipsLocked(0);
    }
    return startTransportLocked(lock);
}

std::int64_t AudioEngine::stopPlaybackLocked(ControlLock &lock) {
    playbackActive_.store(false, std::memory_order_release);
    isPlaying_.store(false, std::memory_order_release);
    workerCondition_.notify_all();
    closeOutputStream(lock);
    const auto nextProjectSample = playheadFrames_.load(std::memory_order_relaxed);
    detachM5Locked();
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }
    // The output stream is closed: no callback reads the clip payloads any more, so the
    // retired ones can be released.
    reapRetiredPayloadsLocked();
    return nextProjectSample;
}

bool AudioEngine::startTransport() {
    // Publish Play before waiting for either lock, but retire its intent while
    // still owning the stream. A waiting settings edit must not treat an
    // already committed Play as a competing command for its M4 restart.
    bool started;
    {
        std::unique_lock preparation(m5OperationMutex_, std::defer_lock);
        std::unique_lock operation(streamOperationMutex_, std::defer_lock);
        const CompetingTransportCommand command(*this);
        preparation.lock();
        operation.lock();
        ControlLock lock(controlMutex_);
        started = startTransportLocked(lock);
    }
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::afterTransportStartOperation)
        test::afterTransportStartOperation();
#endif
    return started;
}

void AudioEngine::stopTransport() {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    stopTransportLocked(lock);
}

void AudioEngine::rewindTransport() {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    std::lock_guard<std::mutex> lock(controlMutex_);
    rewindTransportLocked();
}

void AudioEngine::setPlayheadFrames(std::int64_t frame) {
    // The maximum coordinate is an exclusive end, not a playable frame.
    if (frame == std::numeric_limits<std::int64_t>::max())
        return;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    std::lock_guard<std::mutex> lock(controlMutex_);
    const auto position = std::max<std::int64_t>(0, frame);
    if (isTransportActive()) {
        // Running seek: the consumed seek event itself establishes the required DSP reset,
        // so no additional seek-associated FX reset is published here.
        pendingSeekFrame_.store(position, std::memory_order_release);
#ifdef AUDIO_ENGINE_HOST_TEST
        // Deterministic interleaving point: a callback may consume the published seek
        // before this command returns. Host tests use it to observe the exact ordering.
        if (test::afterRunningSeekPublication)
            test::afterRunningSeekPublication();
#endif
    } else {
        playheadFrames_.store(position, std::memory_order_relaxed);
        // Stopped seek: there is no callback to derive a reset from; publish an FX reset
        // so the graph is fresh when playback starts again.
        requestFxReset();
    }
    invalidateAlignment();
    requestSpectrumReset();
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

bool AudioEngine::startTransportLocked(ControlLock &lock) {
    if (isTransportActive()) {
        return true;
    }
    stopRecordingLocked(lock);
    stopPlaybackLocked(lock);
    recordingError_.clear();
    playbackActive_.store(false, std::memory_order_relaxed);
    masterPeakLeft_.store(0.0F, std::memory_order_relaxed);
    masterPeakRight_.store(0.0F, std::memory_order_relaxed);
    for (auto &peak : trackPeak_) {
        peak.store(0.0F, std::memory_order_relaxed);
    }
    // Spec 006 playhead scrubbing: the transport keeps the position the user set
    // (ruler scrub, manual Bar.Beat.Tick jump), so Play and Record start exactly
    // there. The Rewind button is the explicit way back to frame 0.
    const std::int32_t sampleRate = loadedTrackSampleRateLocked();
    if (sampleRate != kDefaultOutputSampleRate) {
        recordingError_ = "Track clips use different sample rates; export or convert them first";
        return false;
    }
    if (!openTransportOutputLocked(lock, sampleRate)) {
        return false;
    }
    publishPlaybackActiveLocked();
    return true;
}

void AudioEngine::publishPlaybackActiveLocked() noexcept {
    bool anyLoaded = false;
    for (const auto &slots : trackClips_) {
        for (const auto &slot : slots) {
            anyLoaded = anyLoaded || (slot.owner != nullptr);
        }
    }
    playbackActive_.store(anyLoaded, std::memory_order_release);
}

void AudioEngine::stopTransportLocked(ControlLock &lock) {
    stopRecordingLocked(lock);
    stopPlaybackLocked(lock);
    isPlaying_.store(false, std::memory_order_release);
    invalidateAlignment();
    requestFxReset();
}

void AudioEngine::rewindTransportLocked() {
    // The clips stay prepared in memory, so rewinding is just a transport-clock reset.
    if (isTransportActive()) {
        // Running rewind is a seek to zero: the consumed seek event establishes the reset.
        pendingSeekFrame_.store(0, std::memory_order_release);
    } else {
        playheadFrames_.store(0, std::memory_order_relaxed);
        requestFxReset();
    }
    invalidateAlignment();
    // Spec 014 T4: clear stale spectrum data on rewind.
    requestSpectrumReset();
}

bool AudioEngine::openTransportOutputLocked(ControlLock &lock, std::int32_t sampleRate) {
    if (!prepareTransportOutputLocked(lock, sampleRate))
        return false;
    selectM5Locked(lock);
    if (startPreparedOutputLocked(lock))
        return true;
    detachM5Locked();
    if (m5RequestedConfig_.enabled)
        m5Selection_ = dsp::m5::M5PathStatus::Unavailable;
    return false;
}

bool AudioEngine::prepareTransportOutputLocked(ControlLock &lock, std::int32_t sampleRate) {
    closeOutputStream(lock);
    detachM5Locked();
    std::shared_ptr<oboe::AudioStream> candidate;
    lock.unlock();
    const auto result = openOutputStream(sampleRate, candidate);
    lock.lock();
    outputStream_ = std::move(candidate);
    if (result != oboe::Result::OK || !outputStream_) {
        closeOutputStream(lock);
        outputStreamErrorCode_.store(static_cast<int>(result), std::memory_order_release);
        outputStreamDiagnostics_ = "Output stream open failed (Oboe result " +
                                   std::to_string(static_cast<int>(result)) + ")";
        recordingError_ = outputStreamDiagnostics_;
        outputIdentity_.store(kFailedOutput, std::memory_order_release);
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
    outputStreamDiagnostics_ = "Device ID=" + std::to_string(outputStream_->getDeviceId()) +
                               " · SampleRate=" + std::to_string(actualSampleRate) +
                               " · Channels=" + std::to_string(actualChannels) +
                               " · Format=" + audioFormatName(actualFormat) +
                               " · FramesPerBurst=" + std::to_string(actualFramesPerBurst);
    outputStreamErrorCode_.store(0, std::memory_order_release);
    if (actualSampleRate != sampleRate || actualChannels != 2 ||
        actualFormat != oboe::AudioFormat::Float) {
        outputStreamDiagnostics_ += "; incompatible with stereo float PCM at the project rate";
        recordingError_ = outputStreamDiagnostics_;
        closeOutputStream(lock);
        if (m5RequestedConfig_.enabled)
            m5Selection_ = dsp::m5::M5PathStatus::Invalid;
        outputIdentity_.store(kFailedOutput, std::memory_order_release);
        return false;
    }
    // Keep a safety margin of two bursts so HyperOS scheduler jitter cannot drain the
    // queue between callbacks: a starving stream underruns into constant crackle.
    const auto preparedRate = static_cast<double>(actualSampleRate);
    referenceOutputRate_.store(actualSampleRate, std::memory_order_relaxed);
    metronome_.prepare(preparedRate);
    tempoGrid_.setSampleRate(preparedRate);
    // Spec 008: prepare the master limiter for the actual stream rate.
    masterLimiter_.prepare(preparedRate);
    // Spec 009: the reverb delay buffers are allocated before the stream starts, never
    // inside the realtime callback.
    lock.unlock();
    if (actualFramesPerBurst > 0)
        static_cast<void>(outputStream_->setBufferSizeInFrames(2 * actualFramesPerBurst));
    try {
        signalPath_.prepare(preparedRate);
    } catch (const std::bad_alloc &) {
        lock.lock();
        closeOutputStream(lock);
        outputStreamDiagnostics_ = "Output processing buffers could not be allocated";
        recordingError_ = outputStreamDiagnostics_;
        outputIdentity_.store(kFailedOutput, std::memory_order_release);
        return false;
    }
    lock.lock();
    reductionPublication_.invalidate();
    fxResetRequested_.store(false, std::memory_order_relaxed);
    outputCallbackFrames_.reset();
    return true;
}

bool AudioEngine::startPreparedOutputLocked(ControlLock &lock) {
    isPlaying_.store(true, std::memory_order_release);
    outputIdentity_.store(reinterpret_cast<std::uintptr_t>(outputStream_.get()),
                          std::memory_order_release);
    outputCallback_->admit(*this);
    lock.unlock();
    const auto result = outputStream_->requestStart();
    lock.lock();
    if (result != oboe::Result::OK) {
        closeOutputStream(lock);
        outputStreamErrorCode_.store(static_cast<int>(result), std::memory_order_release);
        outputStreamDiagnostics_ = "Output stream start failed (Oboe result " +
                                   std::to_string(static_cast<int>(result)) + ")";
        recordingError_ = outputStreamDiagnostics_;
        outputIdentity_.store(kFailedOutput, std::memory_order_release);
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

void AudioEngine::clearTrackClipsLocked(std::int32_t trackIndex, bool advanceSourceRevision) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    auto &slots = trackClips_[static_cast<std::size_t>(trackIndex)];
    const auto occupied = std::count_if(slots.begin(), slots.end(),
                                        [](const auto &slot) { return slot.owner != nullptr; });
    retiredPayloads_.reserve(retiredPayloads_.size() + static_cast<std::size_t>(occupied));
    for (auto &slot : slots) {
        if (slot.owner) {
            // Stop the audio thread from picking the payload up before it is retired.
            slot.publish({});
            retiredPayloads_.push_back(std::move(slot.owner));
        }
        slot.clipId = 0;
    }
    if (advanceSourceRevision && occupied != 0)
        bumpM5SourceRevisionLocked();
    trackPeak_[static_cast<std::size_t>(trackIndex)].store(0.0F, std::memory_order_relaxed);
    reapRetiredPayloadsLocked();
}

void AudioEngine::publishClipSlotLocked(TrackClipSlot &slot,
                                        std::shared_ptr<const ClipPayload> payload,
                                        std::int64_t startFrame, std::int64_t trimStartFrames,
                                        std::int64_t lengthFrames, bool advanceSourceRevision) {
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

    if (payload)
        payload->addProjectOwner();
    slot.owner = std::move(payload);
    slot.publish({slot.owner.get(), std::max<std::int64_t>(0, startFrame), trim, length});
    if (advanceSourceRevision)
        bumpM5SourceRevisionLocked();
}

std::shared_ptr<const AudioEngine::ClipPayload>
AudioEngine::loadClipPayloadLocked(ControlLock &lock, const std::string &wavPath) {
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

    lock.unlock();
    auto payload = decodeClip(wavPath);
    lock.lock();
    if (!payload) {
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

std::shared_ptr<const AudioEngine::ClipPayload>
AudioEngine::decodeClip(const std::string &wavPath) {
    dsp::WavReader reader;
    if (!reader.open(wavPath) || (reader.channels() != 1 && reader.channels() != 2) ||
        reader.sampleRate() != kDefaultOutputSampleRate || reader.totalFrames() == 0) {
        return {};
    }

    const std::size_t channels = reader.channels();
    const std::size_t totalFrames = reader.totalFrames();
    const auto rate = reader.sampleRate();
    std::vector<float> samples(totalFrames * channels);
    const std::size_t framesRead = reader.readFrames(samples.data(), totalFrames);
    if (framesRead != totalFrames) {
        return {};
    }

    // The synchronous reader only borrows the local buffer during readFrames().
    return std::shared_ptr<const ClipPayload>(
        new const ClipPayload(ClipPayload::DecodedPcm{}, std::move(samples), rate,
                              static_cast<std::uint16_t>(channels), totalFrames));
}

struct AudioEngine::ClipPayload::PreparationPin {
    explicit PreparationPin(std::shared_ptr<const ClipPayload> source) : pcm(std::move(source)) {}
    ~PreparationPin() {
        if (!admitted)
            return;
        const std::lock_guard lock(pcm->ownersMutex_);
        if (--pcm->preparationOwners_ == 0)
            pcm->preparationReservation_.reset();
    }
    std::shared_ptr<const ClipPayload> pcm;
    bool admitted = false;
};

std::shared_ptr<const AudioEngine::ClipPayload>
AudioEngine::pinM5SourcePcmLocked(const std::shared_ptr<const ClipPayload> &pcm) const {
    auto pin =
        std::allocate_shared<ClipPayload::PreparationPin>(m5Coordinator_.metadataAllocator(), pcm);
    const std::lock_guard ownersLock(pcm->ownersMutex_);
    if (!pcm->preparationReservation_) {
        pcm->preparationReservation_ = m5Coordinator_.borrowSourcePcm(pcm->byteSize());
        if (!pcm->preparationReservation_)
            return {};
    }
    ++pcm->preparationOwners_;
    pin->admitted = true;
    return {std::move(pin), pcm.get()};
}

namespace {
enum class PreparationRole : std::size_t { Bass, Vocal, KeysDry, KeysSend };

dsp::m5::KeysWetConfig keysWetConfig(const dsp::StyleSnapshotData &style,
                                     const dsp::m5::KeysTailReturnConfig &tail) noexcept {
    const auto reverb = dsp::reverbParamsFromSnapshot(style);
    dsp::m5::KeysWetConfig wet{.tailEnabled = true};
    switch (dsp::effectiveReverbMode(reverb, style.styleBypass)) {
    case dsp::ReverbMode::Off:
        break;
    case dsp::ReverbMode::Stereo: {
        dsp::StereoReverb stereo;
        stereo.setParams(dsp::stereoReverbParams(reverb));
        wet.reverb.masterReverb = stereo.params();
        wet.styleBypass = style.styleBypass;
        // Even without tail shaping, a retiring generation uses releaseMs.
        wet.tail =
            wet.styleBypass ? dsp::m5::KeysTailReturnConfig{.releaseMs = tail.releaseMs} : tail;
        break;
    }
    case dsp::ReverbMode::Smart: {
        dsp::SmartReverb smart;
        smart.setParams(reverb);
        wet.reverb = smart.params();
        wet.reverb.masterReverb = {};
        wet.tail = tail;
        break;
    }
    }
    return wet;
}

bool keysWetStyleChanged(const dsp::StyleSnapshotData &before,
                         const dsp::StyleSnapshotData &after) noexcept {
    const auto a = keysWetConfig(before, {});
    const auto b = keysWetConfig(after, {});
    return a.reverb != b.reverb || a.styleBypass != b.styleBypass;
}

bool keysWetUsesSend(bool wantsWet, dsp::ReverbMode mode) noexcept {
    return wantsWet && mode != dsp::ReverbMode::Off;
}

struct PreparationClip {
    std::shared_ptr<const AudioEngine::ClipPayload> pcm;
    std::int64_t start;
    std::int64_t trim;
    std::int64_t end;
    float leftGain;
    float rightGain;
    std::size_t track;
};

struct PreparationSnapshot {
    using ClipList = std::vector<PreparationClip, dsp::m5::M5MetadataAllocator<PreparationClip>>;
    dsp::m5::M5RenderIdentity identity;
    std::uint64_t generation;
    std::uint64_t engineEpoch;
    std::uint32_t streams;
    std::shared_ptr<const dsp::m5::M5RenderProjectProvenance> project;
    std::array<ClipList, 4> clips;
    std::array<dsp::ChannelEqParams, dsp::kMaxTracks> eq{};
    bool tuneKeys;

    const auto &clipsFor(PreparationRole role) const noexcept {
        return clips[static_cast<std::size_t>(role)];
    }
};

class PreparationPcm final : public dsp::m5::M5PreparationPcmSource {
  public:
    PreparationPcm(std::shared_ptr<const PreparationSnapshot> snapshot, PreparationRole role)
        : snapshot_(std::move(snapshot)), role_(role) {}

    bool covers(std::int64_t start, std::int64_t end, std::int32_t rate) const noexcept override {
        const auto &id = snapshot_->identity;
        return rate == id.sampleRate && start >= id.startSample && end >= start &&
               end <= id.endSample;
    }

    bool read(std::int64_t start, std::span<float> out) const override {
        if (!validBlock(start, out.size()))
            return false;

        std::ranges::fill(out, 0.0F);
        for (const auto &clip : snapshot_->clipsFor(role_))
            addClip(clip, start, out, clip.leftGain, clip.rightGain);
        return true;
    }

    std::unique_ptr<dsp::m5::M5PreparationPcmReader> openRenderReader() const override {
        return std::make_unique<RenderReader>(*this);
    }

    bool matchesRequest(const dsp::m5::M5RenderWorkRequest &work,
                        std::uint64_t residentGeneration) const noexcept override {
        if (work.identity != snapshot_->identity ||
            work.requestGeneration != snapshot_->generation ||
            work.engineEpoch != snapshot_->engineEpoch ||
            work.projectProvenance != snapshot_->project ||
            work.requiredStreams != snapshot_->streams || work.tuneKeys != snapshot_->tuneKeys ||
            (residentGeneration != 0 && residentGeneration != snapshot_->generation))
            return false;
        const auto matches = [&](const auto &pcm, PreparationRole role) {
            const auto *source = dynamic_cast<const PreparationPcm *>(pcm.get());
            return source && source->snapshot_ == snapshot_ && source->role_ == role;
        };
        return matches(work.sourcePcm, PreparationRole::Bass) &&
               matches(work.vocalPcm, PreparationRole::Vocal) &&
               (snapshot_->clipsFor(PreparationRole::KeysDry).empty()
                    ? !work.keysPcm
                    : matches(work.keysPcm, PreparationRole::KeysDry)) &&
               (snapshot_->clipsFor(PreparationRole::KeysSend).empty()
                    ? !work.keysSendPcm
                    : matches(work.keysSendPcm, PreparationRole::KeysSend));
    }

  private:
    class RenderReader final : public dsp::m5::M5PreparationPcmReader {
      public:
        explicit RenderReader(const PreparationPcm &source)
            : source_(source), sample_(source.snapshot_->identity.startSample) {
            for (std::size_t track = 0; track < eq_.size(); ++track) {
                const auto &params = source.snapshot_->eq[track];
                if (params.enabled) {
                    eq_[track].prepare(source.snapshot_->identity.sampleRate);
                    eq_[track].setParams(params);
                }
            }
        }

        bool read(std::int64_t start, std::span<float> out) override {
            if (start != sample_ || !source_.validBlock(start, out.size()))
                return false;
#ifdef AUDIO_ENGINE_HOST_TEST
            if (test::beforeM5RenderPcmRead && !test::beforeM5RenderPcmRead(start))
                return false;
#endif

            const auto frames = out.size() / 2;
            const auto end = start + static_cast<std::int64_t>(frames);
            std::ranges::fill(out, 0.0F);
            std::array<float, 2 * dsp::m5::M5RenderSession::kMaxPartition> scratch;
            auto trackBlock = std::span(scratch).first(out.size());
            const auto &clips = source_.snapshot_->clipsFor(source_.role_);
            for (auto first = clips.begin(); first != clips.end();) {
                const auto last =
                    std::find_if(first, clips.end(), [track = first->track](const auto &clip) {
                        return clip.track != track;
                    });
                if (first->leftGain != 0.0F || first->rightGain != 0.0F) {
                    std::ranges::fill(trackBlock, 0.0F);
                    for (auto clip = first; clip != last; ++clip)
                        addClip(*clip, start, trackBlock, 1.0F, 1.0F);
                    // The prepared lane represents the whole timeline. Feed silence
                    // through the post-EQ tap in gaps, including wholly empty blocks.
                    eq_[first->track].processStereoInPlace(trackBlock.data(), frames);
                    for (std::size_t i = 0; i < out.size(); i += 2) {
                        out[i] += trackBlock[i] * first->leftGain;
                        out[i + 1] += trackBlock[i + 1] * first->rightGain;
                    }
                }
                first = last;
            }
            sample_ = end;
            return true;
        }

      private:
        const PreparationPcm &source_;
        std::int64_t sample_;
        std::array<dsp::ChannelEq, dsp::kMaxTracks> eq_;
    };

    bool validBlock(std::int64_t start, std::size_t samples) const noexcept {
        const auto frames = samples / 2;
        const auto &id = snapshot_->identity;
        return samples % 2 == 0 && frames <= dsp::m5::M5RenderSession::kMaxPartition &&
               covers(start, start, id.sampleRate) &&
               static_cast<std::int64_t>(frames) <= id.endSample - start;
    }

    static void addClip(const PreparationClip &clip, std::int64_t start, std::span<float> out,
                        float leftGain, float rightGain) {
        const auto first = std::max(start, clip.start);
        const auto last = std::min(start + static_cast<std::int64_t>(out.size() / 2), clip.end);
        for (auto sample = first; sample < last; ++sample) {
            const auto src =
                static_cast<std::size_t>(clip.trim + (sample - clip.start)) * clip.pcm->channels;
            const auto dst = static_cast<std::size_t>(sample - start) * 2;
            out[dst] += clip.pcm->samples[src] * leftGain;
            out[dst + 1] += clip.pcm->samples[src + clip.pcm->channels - 1] * rightGain;
        }
    }

    std::shared_ptr<const PreparationSnapshot> snapshot_;
    PreparationRole role_;
};
} // namespace

void AudioEngine::beginM5ResourceUpdate(bool preserveBackings) {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (preserveBackings)
        rememberM5BackingsLocked();
    m5PreserveBackingsDuringUpdate_ =
        preserveBackings && (m5ResourceUpdates_ == 0 || m5PreserveBackingsDuringUpdate_);
    stopActiveM5Locked(lock);
    ++m5ResourceUpdates_;
    invalidateM5PreparationLocked(m5PreserveBackingsDuringUpdate_);
}

void AudioEngine::finishM5ResourceUpdate(bool coherent, bool replacedProject) {
    const std::lock_guard operation(streamOperationMutex_);
    const std::lock_guard lock(controlMutex_);
    if (m5ResourceUpdates_ == 0)
        return;
    m5ResourcesCoherent_ = coherent && (m5ResourcesCoherent_ || replacedProject);
    --m5ResourceUpdates_;
    invalidateM5PreparationLocked(m5ResourcesCoherent_ && !replacedProject &&
                                  m5PreserveBackingsDuringUpdate_);
}

namespace {
std::uint64_t m5ProjectKey(std::string_view projectId) noexcept {
    // M5RenderIdentity has a numeric project field. Keep the exact coordinator ID
    // alongside its stable key; session generation also has to match for capture.
    std::uint64_t key = 14695981039346656037ULL;
    for (const auto byte : projectId) {
        key ^= static_cast<unsigned char>(byte);
        key *= 1099511628211ULL;
    }
    return key;
}
} // namespace

bool AudioEngine::publishM5ProjectContext(std::string projectId, std::uint64_t sessionGeneration) {
    if (projectId.empty() || projectId.size() > 512)
        return false;
    const auto key = m5ProjectKey(projectId);
    const std::lock_guard operation(streamOperationMutex_);
    const std::lock_guard lock(controlMutex_);
    if (key == 0 || m5ProjectClosed_ || m5ResourceUpdates_ == 0 ||
        sessionGeneration <= m5ProjectContext_.sessionGeneration)
        return false;
    m5ProjectContext_ = {std::move(projectId),
                         key,
                         sessionGeneration,
                         m5ProjectContext_.sourceRevision + 1,
                         m5ProjectContext_.settingsRevision + 1,
                         m5EngineEpoch_};
    m5VoiceCalibration_ = {};
    m5PreparationSettingsRevision_ = m5ProjectContext_.settingsRevision;
    invalidateM5PreparationLocked();
    return true;
}

void AudioEngine::closeM5ProjectContext() {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    stopActiveM5Locked(lock);
    m5ProjectClosed_ = true;
    m5VoiceCalibration_ = {};
    invalidateM5PreparationLocked();
}

bool AudioEngine::hasM5ProjectContextLocked() const noexcept {
    return !m5ProjectClosed_ && m5ResourceUpdates_ == 0 && m5ResourcesCoherent_ &&
           m5ProjectContext_.sessionGeneration != 0;
}

std::optional<AudioEngine::M5ProjectContext>
AudioEngine::m5ProjectContext(bool forConfiguration) const {
    const std::lock_guard lock(controlMutex_);
    if (!hasM5ProjectContextLocked() &&
        !(forConfiguration && !m5ProjectClosed_ && m5ProjectContext_.sessionGeneration != 0))
        return std::nullopt;
    return m5ProjectContext_;
}

bool AudioEngine::matchesM5VoiceContextLocked(const M5ProjectContext &expected) const noexcept {
    const auto &current = m5ProjectContext_;
    return hasM5ProjectContextLocked() &&
           m5UnavailableState_ != dsp::m5::M5RenderCoordinator::State::Shutdown &&
           expected.projectId == current.projectId && expected.projectKey == current.projectKey &&
           expected.sessionGeneration == current.sessionGeneration &&
           expected.sourceRevision == current.sourceRevision &&
           expected.settingsRevision == current.settingsRevision &&
           expected.engineEpoch == current.engineEpoch && expected.engineEpoch == m5EngineEpoch_;
}

std::optional<AudioEngine::M5VoiceProfileCapture>
AudioEngine::captureM5VoiceProfiles(const M5ProjectContext &expected) const {
    const std::lock_guard lock(controlMutex_);
    if (!matchesM5VoiceContextLocked(expected))
        return std::nullopt;
    M5VoiceProfileCapture capture{m5ProjectContext_, {}, currentStyleSnapshot_};
    if (!stageM5VoicePolicyLocked(capture.candidate, capture.context.settingsRevision))
        return std::nullopt;
    return capture;
}

bool AudioEngine::stageM5VoicePolicyLocked(dsp::m5::VoiceProfileProjectionConfig &policy,
                                           std::uint64_t settingsRevision) const noexcept {
    if (!m5AuthoredVoiceProfiles_.stageProjection(policy, settingsRevision))
        return false;
    for (std::size_t i = 0; i < m5VoiceCalibration_.size(); ++i) {
        const auto &binding = m5VoiceCalibration_[i];
        if (!binding)
            continue;
        auto &profile = i == 0 ? policy.chest : policy.falsetto;
        const auto &input = binding->input;
        profile.calibrated = true;
        profile.sourceRevision = m5ProjectContext_.sourceRevision;
        profile.totalFrameCount = binding->totalFrames;
        profile.eligibleFrameCount = static_cast<std::size_t>(input.eligibleFrames);
        profile.rejectedFrameCount = profile.totalFrameCount - profile.eligibleFrameCount;
        profile.mu = profile.center = profile.featureMedians = profile.medians = input.medians;
        profile.sigma = profile.scale = profile.robustScales = profile.scales = input.scales;
    }
    return true;
}

bool AudioEngine::bindM5VoicePolicyLocked(
    dsp::m5::M5SignalPathConfig &config, const dsp::m5::M5RenderIdentity &identity,
    const dsp::m5::VoiceProfileDecisionTimeline *decisions) const noexcept {
    if (m5AuthoredVoiceProfiles_.mode == 0 && m5AuthoredVoiceProfiles_.active == 0 &&
        m5AuthoredVoiceProfiles_.sectionCount == 0)
        return true;

    dsp::m5::VoiceProfileProjectionConfig policy{};
    if (!stageM5VoicePolicyLocked(policy, identity.settingsRevision))
        return false;
    if (!decisions || !decisions->matches(identity))
        return false;
    // Even unavailable Auto has a neutral trace. Explicit sections can override
    // it without changing the default Mirror behavior outside their intervals.
    policy.enabled = true;
    config.voiceProfile = policy;
    config.voiceDecisionTimeline = decisions;
    return true;
}

namespace {
constexpr std::uint64_t kM5FingerprintOffset = 14695981039346656037ULL;
constexpr std::uint64_t kM5VoiceBytesPerFrame = 3 * sizeof(float);
constexpr auto kM5MaxVoiceFrames = dsp::m5::M5RenderBudget::kWorkerTemp / kM5VoiceBytesPerFrame;

template <typename UInt>
std::uint64_t appendM5Fingerprint(std::uint64_t fingerprint, UInt value) noexcept {
    constexpr std::uint64_t multiplier = 1099511628211ULL;
    for (unsigned byte = 0; byte < sizeof(value); ++byte) {
        fingerprint ^= (value >> (byte * 8U)) & 0xFFU;
        fingerprint *= multiplier;
    }
    return fingerprint;
}

// Non-security identity of the decoded, interleaved Float32 PCM, in a fixed byte order.
std::uint64_t voicePcmFingerprint(std::span<const float> samples, std::uint32_t rate,
                                  std::uint16_t channels) noexcept {
    auto fingerprint = appendM5Fingerprint(kM5FingerprintOffset, rate);
    fingerprint = appendM5Fingerprint(fingerprint, channels);
    for (const auto sample : samples)
        fingerprint = appendM5Fingerprint(fingerprint, std::bit_cast<std::uint32_t>(sample));
    return fingerprint;
}
} // namespace

std::span<const float> AudioEngine::ClipPayload::voicePcmSlice(std::int64_t trim,
                                                               std::int64_t length) const noexcept {
    if (!std::cmp_equal(sampleRate, dsp::m5::M5FeatureExtractor::Config{}.sampleRate) ||
        (channels != 1 && channels != 2) || samples.size() % channels != 0 ||
        samples.size() / channels != totalFrames || trim < 0 ||
        std::cmp_greater(trim, totalFrames) || length <= 0 ||
        std::cmp_greater(length, totalFrames - static_cast<std::size_t>(trim)))
        return {};
    return std::span(samples).subspan(static_cast<std::size_t>(trim) * channels,
                                      static_cast<std::size_t>(length) * channels);
}

bool AudioEngine::ClipPayload::matchesVoicePcm(std::int64_t trim, std::int64_t length,
                                               std::uint64_t fingerprint) const noexcept {
    if (std::cmp_greater(length, kM5MaxVoiceFrames))
        return false;
    const auto source = voicePcmSlice(trim, length);
    return !source.empty() && voicePcmFingerprint(source, sampleRate, channels) == fingerprint;
}

AudioEngine::M5VoiceCalibrationBindings
AudioEngine::stageM5VoiceCalibrationLocked(const M5VoiceCalibrationInputs &inputs,
                                           const M5TimelineUpdate *timeline, ControlLock &lock) {
    using namespace dsp::m5;
    M5VoiceCalibrationBindings staged{};
    constexpr M5FeatureExtractor::Config analysis{};
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!inputs[i])
            continue;
        const auto &input = *inputs[i];
        if (input.track < 0 || input.track >= static_cast<std::int32_t>(dsp::kMaxTracks) ||
            input.clipId < 0 || input.trim < 0 || input.length < analysis.windowSize ||
            std::cmp_greater(input.length, kM5MaxVoiceFrames))
            continue;
        const auto frameCount = 1 + (input.length - analysis.windowSize) / analysis.hopSize;
        if (input.eligibleFrames < 100 || input.eligibleFrames > frameCount ||
            input.eligibleSpanSamples < analysis.sampleRate ||
            input.eligibleSpanSamples < (input.eligibleFrames - 1) * analysis.hopSize ||
            input.eligibleSpanSamples > (frameCount - 1) * analysis.hopSize ||
            input.eligibleSpanSamples % analysis.hopSize != 0)
            continue;
        VoiceProfile measured{};
        measured.identity = i == 0 ? VoiceProfileIdentity::Chest : VoiceProfileIdentity::Falsetto;
        measured.calibrated = true;
        measured.totalFrameCount = static_cast<std::size_t>(frameCount);
        measured.eligibleFrameCount = static_cast<std::size_t>(input.eligibleFrames);
        measured.rejectedFrameCount = measured.totalFrameCount - measured.eligibleFrameCount;
        measured.mu = input.medians;
        measured.sigma = input.scales;
        if (!VoiceProfile::validate(measured))
            continue;

        const auto track = static_cast<std::size_t>(input.track);
        auto role = m5RetiredTracks_[track] ? dsp::TrackRole::Other
                                            : static_cast<dsp::TrackRole>(trackRole_[track].load());
        if (timeline) {
            if (!(timeline->tracks & (1U << track)))
                continue;
            for (const auto &strip : timeline->trackMix)
                if (strip.track == track)
                    role = strip.role;
        }
        if (role != dsp::TrackRole::Vocal)
            continue;

        std::shared_ptr<const ClipPayload> pcm;
        if (timeline && timeline->reload) {
            for (const auto &clip : timeline->clips)
                if (clip.track == track && clip.id == input.clipId && clip.trim == input.trim &&
                    clip.length == input.length) {
                    pcm = clip.payload;
                    break;
                }
        } else if (const auto *slot = findClipSlotLocked(input.track, input.clipId);
                   slot && slot->controlDescriptor.trim == input.trim &&
                   slot->controlDescriptor.length == input.length) {
            pcm = slot->owner;
        }
        if (!pcm)
            continue;
        const auto &previous = m5VoiceCalibration_[i];
        const bool samePcm = previous && previous->input == input && previous->pcm.lock() == pcm;
        // The stream operation lock serializes source publication; the retained immutable
        // payload lets the bounded PCM scan run without holding the control mutex.
        lock.unlock();
        const bool matches =
            samePcm || pcm->matchesVoicePcm(input.trim, input.length, input.fingerprint);
        lock.lock();
        if (matches)
            staged[i] = M5VoiceCalibrationBinding{input, measured.totalFrameCount, pcm};
    }
    return staged;
}

dsp::m5::VoiceProfileCalibrationResult
AudioEngine::calibrateM5VoiceClip(const M5ProjectContext &expected, std::int32_t trackIndex,
                                  std::int64_t clipId, dsp::m5::VoiceProfileIdentity identity,
                                  std::uint64_t *pcmFingerprint) try {
    using namespace dsp::m5;
    if (identity != VoiceProfileIdentity::Chest && identity != VoiceProfileIdentity::Falsetto)
        return {.error = "invalid voice profile"};

    constexpr M5FeatureExtractor::Config analysis{};
    ControlLock lock(controlMutex_);
    if (!matchesM5VoiceContextLocked(expected))
        return {.error = "stale voice calibration context"};
    const auto *slot = findClipSlotLocked(trackIndex, clipId);
    if (!slot || m5RetiredTracks_[static_cast<std::size_t>(trackIndex)] ||
        trackRole_[static_cast<std::size_t>(trackIndex)].load(std::memory_order_relaxed) !=
            static_cast<std::uint8_t>(dsp::TrackRole::Vocal))
        return {.error = "missing selected vocal clip"};

    const auto [payload, start, trim, length] = slot->controlDescriptor;
    if (!payload || payload != slot->owner.get())
        return {.error = "invalid selected vocal PCM"};
    const auto source = payload->voicePcmSlice(trim, length);
    if (source.empty())
        return {.error = "invalid selected vocal PCM"};
    if (length < analysis.windowSize)
        return {.error = "insufficient eligible frames"};

    // Charge mono/stereo conversion, both sanitized inputs, pitch/timeline
    // frames, the calibrator's frame copy and its median/MAD working arrays.
    // The fixed margin covers window-local pitch/spectral work and containers.
    constexpr std::uint64_t bytesPerFrame =
        sizeof(dsp::PitchTracker::Result) + 2 * sizeof(ModulationFrame) + 6 * sizeof(double);
    constexpr std::uint64_t windowScratch = 1024 * 1024;
    if (std::cmp_greater(length, kM5MaxVoiceFrames))
        return {.error = "voice calibration memory budget"};
    const auto frameCount =
        1 + static_cast<std::uint64_t>(length - analysis.windowSize) / analysis.hopSize;
    const auto scratch =
        m5Coordinator_.reserveScratch(static_cast<std::uint64_t>(length) * kM5VoiceBytesPerFrame +
                                      frameCount * bytesPerFrame + windowScratch);
    const auto pcm = scratch.worker ? pinM5SourcePcmLocked(slot->owner) : nullptr;
    if (!pcm)
        return {.error = "voice calibration memory budget"};
    lock.unlock();

#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::beforeM5VoiceAnalysis)
        test::beforeM5VoiceAnalysis();
#endif
    const auto count = static_cast<std::size_t>(length);
    const auto *mono = source.data();
    std::vector<float> downmixed;
    if (pcm->channels == 2) {
        downmixed.resize(count);
        for (std::size_t i = 0; i < count; ++i)
            downmixed[i] = 0.5F * (mono[2 * i] + mono[2 * i + 1]);
        mono = downmixed.data();
    }
    const M5FeatureExtractor extractor(analysis);
    const auto measured = extractor.tryExtract(expected.sourceRevision, mono, count);
    auto result = measured.ok ? VoiceProfileCalibrator::calibrate(measured.timeline, identity)
                              : VoiceProfileCalibrationResult{.error = measured.error};
    const auto fingerprint = result.ok && pcmFingerprint
                                 ? voicePcmFingerprint(source, pcm->sampleRate, pcm->channels)
                                 : 0;

    const std::lock_guard validationLock(controlMutex_);
    if (!matchesM5VoiceContextLocked(expected))
        return {.error = "stale voice calibration context"};
    if (result.ok && pcmFingerprint)
        *pcmFingerprint = fingerprint;
    return result;
} catch (const std::bad_alloc &) {
    return {.error = "voice calibration memory budget"};
}

std::optional<dsp::m5::M5RenderWorkRequest> AudioEngine::captureM5PreparationRequest(
    const dsp::m5::M5RenderIdentity &id, std::string_view projectId,
    std::uint64_t sessionGeneration, std::uint64_t engineEpoch, std::uint64_t generation,
    std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
    dsp::m5::M5RenderBudget budget) {
    const std::lock_guard lock(controlMutex_);
    return captureM5PreparationRequestLocked(id, projectId, sessionGeneration, engineEpoch,
                                             generation, requiredStreams, vocalTrack, budget);
}

bool AudioEngine::matchesM5ContextLocked(const dsp::m5::M5RenderIdentity &id,
                                         std::string_view projectId,
                                         std::uint64_t sessionGeneration,
                                         std::uint64_t engineEpoch) const noexcept {
    return hasM5ProjectContextLocked() && engineEpoch == m5EngineEpoch_ &&
           projectId == m5ProjectContext_.projectId && id.project == m5ProjectContext_.projectKey &&
           sessionGeneration == m5ProjectContext_.sessionGeneration &&
           id.sourceRevision == m5ProjectContext_.sourceRevision &&
           id.settingsRevision == m5PreparationSettingsRevision_;
}

bool AudioEngine::validM5CaptureLocked(const dsp::m5::M5RenderIdentity &id,
                                       std::string_view projectId, std::uint64_t sessionGeneration,
                                       std::uint64_t engineEpoch,
                                       std::optional<std::size_t> vocalTrack) const noexcept {
    using namespace dsp::m5;
    return matchesM5ContextLocked(id, projectId, sessionGeneration, engineEpoch) && id.valid() &&
           id.sampleRate == M5RenderPreparation::kSampleRate && id.startSample < id.endSample &&
           id.endSample <= KeysTailControl::kMaxProjectSample && id.settingsRevision != 0 &&
           id.leadVocal != 0 && id.algorithm != 0 && id.cacheFormat != 0 && vocalTrack &&
           *vocalTrack < dsp::kMaxTracks;
}

std::optional<dsp::m5::M5RenderWorkRequest> AudioEngine::captureM5PreparationRequestLocked(
    const dsp::m5::M5RenderIdentity &id, std::string_view projectId,
    std::uint64_t sessionGeneration, std::uint64_t engineEpoch, std::uint64_t generation,
    std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
    dsp::m5::M5RenderBudget budget, M5PreparationFailureReason *failureReason) {
    using namespace dsp::m5;
    const auto fail = [&](M5PreparationFailureReason reason) -> std::optional<M5RenderWorkRequest> {
        if (failureReason)
            *failureReason = reason;
        return std::nullopt;
    };
    if (!validM5CaptureLocked(id, projectId, sessionGeneration, engineEpoch, vocalTrack))
        return fail(id.startSample >= id.endSample || id.endSample < 0
                        ? M5PreparationFailureReason::InvalidRange
                        : M5PreparationFailureReason::InvalidContext);
    if (generation == 0)
        return fail(M5PreparationFailureReason::InvalidContext);

    const auto wet = keysWetConfig(currentStyleSnapshot_, m5RequestedKeysTail_);
    const bool needsKeysSend =
        keysWetUsesSend((requiredStreams & M5KeysWetStream) != 0,
                        dsp::effectiveReverbMode(wet.reverb, wet.styleBypass));
    M5_PREPARATION_MEMORY(Capture);
    // Count each backing allocation once, including split clips and buffers shared by roles.
    const auto allocator = m5Coordinator_.metadataAllocator();
    using PcmPin = std::shared_ptr<const ClipPayload>;
    std::vector<PcmPin, M5MetadataAllocator<PcmPin>> pinned(allocator);
    auto remainingBytes = std::min(budget.residentPcm, M5RenderBudget::kResidentPcm);
    try {
        auto project = std::allocate_shared<const M5RenderProjectProvenance>(
            allocator,
            M5RenderProjectProvenance{M5CachePath(projectId.begin(), projectId.end(), allocator),
                                      sessionGeneration});
        PreparationSnapshot snapshot{
            id,
            generation,
            engineEpoch,
            requiredStreams,
            project,
            {PreparationSnapshot::ClipList(allocator), PreparationSnapshot::ClipList(allocator),
             PreparationSnapshot::ClipList(allocator), PreparationSnapshot::ClipList(allocator)},
            {},
            false};
        {
            bool anySolo = false;
            for (std::size_t track = 0; track < trackSolo_.size(); ++track)
                anySolo |=
                    !m5RetiredTracks_[track] && trackSolo_[track].load(std::memory_order_relaxed);
            for (std::size_t track = 0; track < trackClips_.size(); ++track) {
                if (m5RetiredTracks_[track])
                    continue;
                const auto role =
                    static_cast<dsp::TrackRole>(trackRole_[track].load(std::memory_order_relaxed));
                const auto m5KeysRole =
                    role == dsp::TrackRole::Keys
                        ? static_cast<dsp::M5KeysRole>(
                              trackM5KeysRole_[track].load(std::memory_order_relaxed))
                        : dsp::M5KeysRole::Riff;
                const dsp::TrackMixParams mix{
                    .gain = trackGain_[track].load(std::memory_order_relaxed),
                    .pan = trackPan_[track].load(std::memory_order_relaxed),
                    .muted = trackMuted_[track].load(std::memory_order_relaxed),
                    .solo = trackSolo_[track].load(std::memory_order_relaxed)};
                const bool audible = trackIsAudible(mix, anySolo) && mix.gain > 0.0F;
                std::array<std::pair<PreparationRole, float>, 2> outputs{};
                std::size_t outputCount = 1;
                switch (role) {
                case dsp::TrackRole::Vocal:
                    if (track != *vocalTrack && !audible)
                        continue;
                    outputs[0] = {PreparationRole::Vocal, 1.0F};
                    break;
                case dsp::TrackRole::Bass:
                    outputs[0] = {PreparationRole::Bass, 1.0F};
                    break;
                case dsp::TrackRole::Keys: {
                    outputs[0] = {m5KeysRole == dsp::M5KeysRole::Bass ? PreparationRole::Bass
                                                                      : PreparationRole::KeysDry,
                                  1.0F};
                    if (needsKeysSend) {
                        outputs[1] = {PreparationRole::KeysSend,
                                      trackReverbSend_[track].load(std::memory_order_relaxed)};
                        outputCount = 2;
                    }
                    break;
                }
                default:
                    continue;
                }
                auto [left, right] =
                    role == dsp::TrackRole::Vocal ? std::pair{1.0F, 1.0F} : panGains(mix.pan);
                const auto gain = audible ? mix.gain : 0.0F;
                snapshot.eq[track] = trackEqParams(track);
                for (const auto &slot : trackClips_[track]) {
                    if (!slot.owner)
                        continue;
                    const auto &[pcm, start, trim, length] = slot.controlDescriptor;
                    if (length == 0 || start >= id.endSample)
                        continue;
                    if (start < 0 || length < 0 ||
                        length > std::numeric_limits<std::int64_t>::max() - start)
                        return fail(M5PreparationFailureReason::InvalidPcmSource);
                    if (!slot.controlDescriptor.overlaps(id.startSample, id.endSample))
                        continue;
                    const auto end = start + length;
                    if (role == dsp::TrackRole::Vocal && track != *vocalTrack)
                        return fail(M5PreparationFailureReason::InvalidPcmSource);
                    if (pcm != slot.owner.get() ||
                        !std::cmp_equal(pcm->sampleRate, id.sampleRate) ||
                        (pcm->channels != 1 && pcm->channels != 2) ||
                        pcm->samples.size() % pcm->channels != 0 ||
                        pcm->samples.size() / pcm->channels != pcm->totalFrames || trim < 0 ||
                        std::cmp_greater(trim, pcm->totalFrames) ||
                        std::cmp_greater(length, pcm->totalFrames - static_cast<std::size_t>(trim)))
                        return fail(M5PreparationFailureReason::InvalidPcmSource);
                    auto pin = std::ranges::find(pinned, pcm, &PcmPin::get);
                    if (pin == pinned.end()) {
                        if (pcm->byteSize() > remainingBytes)
                            return fail(M5PreparationFailureReason::ResourceLimited);
                        auto backing = pinM5SourcePcmLocked(slot.owner);
                        if (!backing)
                            return fail(M5PreparationFailureReason::InvalidPcmSource);
                        pinned.push_back(std::move(backing));
                        pin = std::prev(pinned.end());
                        remainingBytes -= pcm->byteSize();
                    }
                    for (std::size_t output = 0; output < outputCount; ++output) {
                        const auto [roleOutput, level] = outputs[output];
                        snapshot.clips[static_cast<std::size_t>(roleOutput)].push_back(
                            {*pin, start, trim, end, gain * level * left, gain * level * right,
                             track});
                    }
                }
            }
        }

        const bool hasKeys = !snapshot.clipsFor(PreparationRole::KeysDry).empty();
        const bool hasKeysSend = !snapshot.clipsFor(PreparationRole::KeysSend).empty();
        const bool tuneKeys = m5RequestedConfig_.requireTunedKeys && hasKeys;
        if (snapshot.clipsFor(PreparationRole::Bass).empty() ||
            snapshot.clipsFor(PreparationRole::Vocal).empty() || (!hasKeysSend && needsKeysSend))
            return fail(snapshot.clipsFor(PreparationRole::Bass).empty()
                            ? M5PreparationFailureReason::MissingBassPcm
                        : snapshot.clipsFor(PreparationRole::Vocal).empty()
                            ? M5PreparationFailureReason::MissingVocalPcm
                            : M5PreparationFailureReason::MissingKeysSendPcm);
        snapshot.tuneKeys = tuneKeys;
        const auto pcm =
            std::allocate_shared<const PreparationSnapshot>(allocator, std::move(snapshot));
        M5RenderWorkRequest work{.identity = id,
                                 .requestGeneration = generation,
                                 .requiredStreams = requiredStreams,
                                 .startSample = id.startSample,
                                 .endSample = id.endSample,
                                 .sampleRate = id.sampleRate,
                                 .tempoBpm = metronome_.bpm(),
                                 .sourcePcm = std::allocate_shared<const PreparationPcm>(
                                     allocator, pcm, PreparationRole::Bass),
                                 .budget = budget,
                                 .vocalPcm = std::allocate_shared<const PreparationPcm>(
                                     allocator, pcm, PreparationRole::Vocal),
                                 .engineEpoch = engineEpoch,
                                 .projectProvenance = std::move(project)};
        if (hasKeys)
            work.keysPcm = std::allocate_shared<const PreparationPcm>(allocator, pcm,
                                                                      PreparationRole::KeysDry);
        if (hasKeysSend)
            work.keysSendPcm = std::allocate_shared<const PreparationPcm>(
                allocator, pcm, PreparationRole::KeysSend);
        work.tuneKeys = tuneKeys;
        work.keysWet = wet;
        if (m5RequestedConfig_.enabled && (requiredStreams & M5ModulationStream) != 0 &&
            (m5AuthoredVoiceProfiles_.presentMask != 0 || m5AuthoredVoiceProfiles_.mode != 0 ||
             m5AuthoredVoiceProfiles_.sectionCount != 0)) {
            VoiceProfileProjectionConfig policy{};
            if (!stageM5VoicePolicyLocked(policy, id.settingsRevision))
                return fail(M5PreparationFailureReason::InvalidVoicePolicy);
            // Keep a trace for stopped observation, including neutral Auto decisions.
            policy.enabled = true;
            work.voicePolicy =
                std::allocate_shared<const VoiceProfileProjectionConfig>(allocator, policy);
        }
        if (M5RenderPreparation::validPcmRequest(work)) {
            if (failureReason)
                *failureReason = M5PreparationFailureReason::None;
            return work;
        }
    } catch (const std::bad_alloc &) {
        return fail(M5PreparationFailureReason::ResourceLimited);
    }
    return fail(M5PreparationFailureReason::InvalidPcmSource);
}

void AudioEngine::rememberM5BackingsLocked() noexcept {
    if (!currentM5PreparationIsFreshLocked())
        return;
    const auto *resources = m5Coordinator_.readyResources();
    if (!resources)
        resources = m5Coordinator_.activeResources();
    if (!resources || !resources->matches(m5CurrentPreparation_->identity))
        return;
    using dsp::m5::M5RenderStream;
    const auto *bass = resources->pcmResource();
    const auto *wet = resources->wetResource();
    const auto *modulation = resources->timelineResource(M5RenderStream::Modulation);
    const auto *harmonic = resources->timelineResource(M5RenderStream::Harmonic);
    m5ReusableBackings_ = {bass ? bass->pinStore() : nullptr, wet ? wet->pinStore() : nullptr,
                           modulation ? modulation->pinStore() : nullptr,
                           harmonic ? harmonic->pinStore() : nullptr};
}

void AudioEngine::invalidateM5PreparationLocked(bool keepBackings) noexcept {
    if (!keepBackings)
        m5ReusableBackings_ = {};
    if (m5CurrentPreparation_ || m5DeferredPreparation_) {
        m5Coordinator_.invalidateRequested();
        m5CurrentPreparation_.reset();
        m5CurrentPreparationIntent_.reset();
        m5DeferredPreparation_.reset();
        m5FailedPreparation_.reset();
        m5FailureReason_ = M5PreparationFailureReason::None;
        m5UnavailableState_ = dsp::m5::M5RenderCoordinator::State::Stale;
        if (m5RequestedConfig_.enabled && !m5Coordinator_.activeBundle())
            m5Selection_ = dsp::m5::M5PathStatus::Stale;
    }
}

void AudioEngine::bumpM5SourceRevisionLocked() noexcept {
    ++m5ProjectContext_.sourceRevision;
    for (auto &binding : m5VoiceCalibration_) {
        if (!binding)
            continue;
        const auto &input = binding->input;
        const auto track = static_cast<std::size_t>(input.track);
        const auto *slot = findClipSlotLocked(input.track, input.clipId);
        if (!slot || m5RetiredTracks_[track] ||
            trackRole_[track].load() != static_cast<std::uint8_t>(dsp::TrackRole::Vocal) ||
            slot->owner != binding->pcm.lock() || slot->controlDescriptor.trim != input.trim ||
            slot->controlDescriptor.length != input.length)
            binding.reset();
    }
    invalidateM5PreparationLocked();
}

void AudioEngine::bumpM5SettingsRevisionLocked(bool keepBackings) noexcept {
    m5PreparationSettingsRevision_ = ++m5ProjectContext_.settingsRevision;
    invalidateM5PreparationLocked(keepBackings);
}

bool AudioEngine::currentM5PreparationIsFreshLocked() const noexcept {
    if (!m5CurrentPreparation_)
        return false;
    const auto &current = *m5CurrentPreparation_;
    return matchesM5ContextLocked(current.identity, m5ProjectContext_.projectId,
                                  current.sessionGeneration, current.engineEpoch);
}

AudioEngine::M5ConfigurationAck
AudioEngine::updateM5Configuration(const M5ConfigurationRequest &request, bool validateOnly,
                                   M5TimelineUpdate *timeline) {
    using namespace dsp::m5;
    using Result = M5ConfigurationResult;
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    std::uint32_t calibrationMask = 0;
    const auto acknowledge = [&](Result result) {
        return M5ConfigurationAck{result,
                                  m5ProjectContext_.projectKey,
                                  m5ProjectContext_.sessionGeneration,
                                  m5ProjectContext_.sourceRevision,
                                  request.expectedSettingsRevision,
                                  m5ProjectContext_.settingsRevision,
                                  m5ProjectContext_.settingsRevision,
                                  calibrationMask};
    };
    if (request.wireVersion != kM5ConfigurationWireVersion ||
        request.algorithmVersion != kM5PreparationAlgorithmVersion ||
        request.cacheVersion != M5PcmStore::kFormatVersion)
        return acknowledge(Result::UnsupportedVersion);
    const bool stagingResources =
        m5ResourceUpdates_ > 0 && !m5ProjectClosed_ && m5ProjectContext_.sessionGeneration != 0;
    const bool replacing = timeline && !timeline->projectId.empty();
    if ((!hasM5ProjectContextLocked() && !stagingResources &&
         !(replacing && !m5ProjectClosed_ && m5ProjectContext_.sessionGeneration != 0)) ||
        m5UnavailableState_ == M5RenderCoordinator::State::Shutdown ||
        request.projectId != m5ProjectContext_.projectId ||
        request.sessionGeneration != m5ProjectContext_.sessionGeneration ||
        request.engineEpoch != m5EngineEpoch_ ||
        request.sourceRevision != m5ProjectContext_.sourceRevision ||
        request.expectedSettingsRevision != m5ProjectContext_.settingsRevision)
        return acknowledge(Result::Stale);

    const auto within = [](double value, double low, double high) {
        return value >= low && value <= high;
    };
    const auto &glue = request.glue;
    if (glue.sampleRate != M5RenderPreparation::kSampleRate || !within(glue.driveDb, 0, 12) ||
        !within(glue.bias, 0, static_cast<double>(0.3F)) || !within(glue.mix, 0, 1) ||
        (request.enabled && glue.enabled && glue.oversampling != 2))
        return acknowledge(Result::Invalid);
    const auto &breath = request.breath;
    const auto &tremolo = request.tremolo;
    const auto &microDetune = request.microDetune;
    if (request.enabled &&
        (breath.sampleRate != M5RenderPreparation::kSampleRate ||
         !within(breath.maxDuckDb, 0, 2.5) || !within(breath.attackMs, 10, 20) ||
         !within(breath.releaseMs, 120, 250) ||
         !within(breath.filterMinHz, 20, breath.filterMaxHz) ||
         breath.filterMaxHz > .45 * breath.sampleRate || !within(breath.filterDepth, 0, 1) ||
         !within(breath.strength, 0, 1) || tremolo.sampleRate != M5RenderPreparation::kSampleRate ||
         !within(tremolo.depth, 0, 1) || !within(tremolo.strength, 0, 1) ||
         (tremolo.rateHz != 0 && !within(tremolo.rateHz, .5, 8)) ||
         (tremolo.division != 1 && tremolo.division != 2 && tremolo.division != 4) ||
         (tremolo.stereoPhaseDeg != 0 && tremolo.stereoPhaseDeg != 90 &&
          tremolo.stereoPhaseDeg != 180) ||
         microDetune.sampleRate != M5RenderPreparation::kSampleRate ||
         !within(microDetune.amplitudeMs, 0, .2) || !within(microDetune.rateHz, .5, 8) ||
         (microDetune.stereoPhaseDeg != 0 && microDetune.stereoPhaseDeg != 90 &&
          microDetune.stereoPhaseDeg != 180)))
        return acknowledge(Result::Invalid);
    const auto &ghost = request.ghost;
    const auto &ghostSelector = request.ghostSelector;
    if (request.enabled &&
        (ghost.sampleRate != M5RenderPreparation::kSampleRate ||
         ghostSelector.sampleRate != ghost.sampleRate || ghostSelector.minSustainMs < 150 ||
         (ghostSelector.intervalMask & ~GhostHarmonySelector::kAllIntervals) != 0 ||
         !within(ghost.levelDb, -30, -24) || !within(ghost.lpfHz, 2500, 4000) ||
         !within(ghost.releaseMs, 400, 800)))
        return acknowledge(Result::Invalid);
    MicroTunerConfig tuner{};
    if (request.enabled && request.tuner.applyAuthoredCommand) {
        const auto &authored = request.tuner;
        if (!within(authored.followAmount01, 0, 1) ||
            !within(authored.fusionFrictionCents, 0, 12) ||
            !within(authored.maxShiftCents, 0, 50) || !std::isfinite(authored.slewCentsPerSec) ||
            authored.slewCentsPerSec < 0)
            return acknowledge(Result::Invalid);
        if (authored.followAmount01 == 0 || authored.maxShiftCents == 0) {
            // One aligned dry preparation for all effective bypass configurations.
            tuner.followAmount01 = 0;
        } else {
            if (authored.slewCentsPerSec == 0 ||
                (authored.justIntonation &&
                 authored.jiScope != MicroTunerConfig::JiScope::TrackGlobal))
                return acknowledge(Result::Invalid);
            tuner.applyAuthoredCommand = true;
            tuner.followAmount01 = authored.followAmount01;
            tuner.fusionFrictionCents = authored.fusionFrictionCents;
            tuner.maxShiftCents = authored.maxShiftCents;
            tuner.slewCentsPerSec = authored.slewCentsPerSec;
            tuner.justIntonation = authored.justIntonation;
        }
    }
    KeysTailReturnConfig keysTail{};
    if (request.enabled && request.keysTailEnabled) {
        if (!KeysTailControl::validateConfig(request.keysTail, M5RenderPreparation::kSampleRate))
            return acknowledge(Result::Invalid);
        keysTail = request.keysTail;
    }
    if (request.enabled && (!std::isfinite(request.bassProtection01) ||
                            request.bassProtection01 < 0.0F || request.bassProtection01 > 1.0F ||
                            !std::isfinite(request.riffMaxCutDb) || request.riffMaxCutDb < 0.0F ||
                            request.riffMaxCutDb > 12.0F || !std::isfinite(request.riffDuckDb) ||
                            request.riffDuckDb < 0.0F || request.riffDuckDb > 6.0F))
        return acknowledge(Result::Invalid);
    M5SignalPathConfig next{};
    next.enabled = request.enabled;
    if (next.enabled) {
        next.keysRolesEnabled = request.keysRolesEnabled;
        next.requireTunedKeys = request.keysRolesEnabled;
        next.requireTunedBass = !request.keysRolesEnabled;
        next.bassProtection01 = std::clamp(request.bassProtection01, 0.0F, 1.0F);
        next.riffMaxCutDb = std::clamp(request.riffMaxCutDb, 0.0F, 12.0F);
        next.riffDuckDb = std::clamp(request.riffDuckDb, 0.0F, 6.0F);
        next.keysTailEnabled = request.keysTailEnabled;
        if (glue.enabled) {
            next.glue = glue;
            next.glue.bias = std::min(glue.bias, 0.3);
            next.glue.mix = std::max(0.0, glue.mix);
        }
        if (breath.enabled) {
            next.breath = breath;
            next.tremolo = tremolo;
            next.microDetune = microDetune;
        }
        if (ghost.enabled) {
            next.ghost = ghost;
            next.ghostSelector = ghostSelector;
        }
    }

    auto voiceProfiles = request.voiceProfiles;
    // Admission shares the future preparation decoder, but this disabled
    // candidate is deliberately not published to m5RequestedConfig_/renderer.
    VoiceProfileProjectionConfig voiceCandidate{};
    if (!voiceProfiles.stageProjection(voiceCandidate, request.expectedSettingsRevision))
        return acknowledge(Result::Invalid);
    std::fill(voiceProfiles.sections.begin() + voiceProfiles.sectionCount,
              voiceProfiles.sections.end(), std::array<std::int64_t, 3>{});
    for (std::size_t i = 0; i < 2; ++i) {
        const auto nv = voiceProfiles.vocalSizes[i], nk = voiceProfiles.keysSizes[i];
        // Ignore unused capacity for stable no-op comparison.
        std::fill(voiceProfiles.vocal[i].begin() + nv, voiceProfiles.vocal[i].end(), 0.0F);
        std::fill(voiceProfiles.keys[i].begin() + nk, voiceProfiles.keys[i].end(), 0.0F);
    }
    const bool changedVoiceProfiles = voiceProfiles != m5AuthoredVoiceProfiles_;
    auto style = currentStyleSnapshot_;
    if (const auto &preset = request.style;
        preset && !dsp::stageStylePreset(style, preset->dynamic, preset->unmask, preset->reverb,
                                         preset->dynamicEnabled, preset->unmaskEnabled,
                                         preset->unmaskMode, preset->reverbEnabled))
        return acknowledge(Result::Invalid);
    if (request.intensity && !within(*request.intensity, 0, 2))
        return acknowledge(Result::Invalid);
    style.styleIntensity = request.intensity.value_or(styleIntensity());
    style.styleBypass = request.bypass.value_or(styleBypass());
    if (next.enabled) {
        next.riffUnmaskMode = static_cast<dsp::UnmaskingMode>(style.unmaskMode);
        next.riffStaticBandCount =
            std::min(style.staticCarveBandCount, dsp::SidechainUnmasker::kMaxBands);
        next.riffSidechainBandCount =
            std::min(style.unmaskBandCount, dsp::SidechainUnmasker::kMaxBands);
        const auto intensity = style.styleBypass ? 0.0F
                               : std::isfinite(style.styleIntensity)
                                   ? std::clamp(style.styleIntensity, 0.0F, 2.0F)
                                   : 1.0F;
        for (std::size_t i = 0; i < next.riffStaticBandCount; ++i) {
            next.riffStaticBands[i] = style.staticCarveBands[i];
            next.riffStaticBands[i].gainDb *= intensity;
        }
        for (std::size_t i = 0; i < next.riffSidechainBandCount; ++i) {
            next.riffSidechainBands[i] = style.unmaskBands[i];
            next.riffSidechainBands[i].reductionScale *= intensity;
        }
    }

    const auto styleValues = [](const dsp::StyleSnapshotData &value) {
        return std::tie(value.dynamicEqEnabled, value.dynamicEqBandCount, value.dynamicEqBands,
                        value.unmaskMode, value.staticCarveBandCount, value.staticCarveBands,
                        value.unmaskBandCount, value.unmaskBands, value.smartReverbEnabled,
                        value.wetHpfFreqHz, value.wetLpfFreqHz, value.preDelayMs,
                        value.duckThresholdDb, value.duckRatio, value.duckAttackMs,
                        value.duckReleaseMs, value.decayTime, value.damping, value.wetGainDb);
    };
    const bool changedStyle = styleValues(style) != styleValues(currentStyleSnapshot_);
    const bool changedStyleControls =
        style.styleBypass != styleBypass() || style.styleIntensity != styleIntensity();
    // Glue and Ghost run downstream of the prepared stores.
    const bool changedPreparation =
        next.enabled != m5RequestedConfig_.enabled ||
        (next.enabled &&
         (tuner != m5RequestedTuner_ ||
          next.keysTailEnabled != m5RequestedConfig_.keysTailEnabled ||
          keysTail != m5RequestedKeysTail_ || !m5RequestedConfig_.requireModulation ||
          !m5RequestedConfig_.requireHarmonic ||
          next.requireTunedBass != m5RequestedConfig_.requireTunedBass ||
          next.requireTunedKeys != m5RequestedConfig_.requireTunedKeys));
    const bool changedM5 =
        changedPreparation ||
        (next.enabled &&
         (next.glue != m5RequestedConfig_.glue || next.breath != m5RequestedConfig_.breath ||
          next.tremolo != m5RequestedConfig_.tremolo ||
          next.microDetune != m5RequestedConfig_.microDetune ||
          next.ghost != m5RequestedConfig_.ghost ||
          next.ghostSelector != m5RequestedConfig_.ghostSelector ||
          next.keysRolesEnabled != m5RequestedConfig_.keysRolesEnabled ||
          next.bassProtection01 != m5RequestedConfig_.bassProtection01 ||
          next.riffMaxCutDb != m5RequestedConfig_.riffMaxCutDb ||
          next.riffDuckDb != m5RequestedConfig_.riffDuckDb ||
          next.riffUnmaskMode != m5RequestedConfig_.riffUnmaskMode ||
          next.riffStaticBandCount != m5RequestedConfig_.riffStaticBandCount ||
          next.riffSidechainBandCount != m5RequestedConfig_.riffSidechainBandCount ||
          next.riffStaticBands != m5RequestedConfig_.riffStaticBands ||
          next.riffSidechainBands != m5RequestedConfig_.riffSidechainBands));
    if ((changedM5 || request.requiredVoiceCalibrationMask != 0) && !timeline &&
        (stagingResources || isTransportActive() || isPlaybackActive() ||
         workerMode_ == WorkerMode::Recording))
        return acknowledge(Result::Busy);
    std::uint64_t nextProjectKey = 0;
    bool changedTimelineSource = timeline && timeline->reload;
    bool changedPreparedTrackMix = false;
    if (timeline) {
        if (stagingResources || workerMode_ == WorkerMode::Recording)
            return acknowledge(Result::Busy);
        if (!timeline->projectId.empty()) {
            nextProjectKey = m5ProjectKey(timeline->projectId);
            if (!timeline->reload || timeline->projectId.size() > 512 || nextProjectKey == 0 ||
                timeline->generation <= m5ProjectContext_.sessionGeneration)
                return acknowledge(Result::Invalid);
        } else if (timeline->generation != 0) {
            return acknowledge(Result::Invalid);
        }
        static_assert(dsp::kMaxTracks < 32);
        if ((timeline->tracks >> dsp::kMaxTracks) != 0 ||
            (!timeline->reload && !timeline->clips.empty()))
            return acknowledge(Result::Invalid);
        std::uint32_t mixMask = 0;
        for (const auto &[index, mix, role, send, eq, m5KeysRole] : timeline->trackMix) {
            if (index >= dsp::kMaxTracks || !(timeline->tracks & (1U << index)) ||
                (mixMask & (1U << index)) || role > dsp::TrackRole::Other ||
                m5KeysRole > dsp::M5KeysRole::Bass || !std::isfinite(mix.gain) || mix.gain < 0 ||
                !within(mix.pan, -1, 1) || !within(send, 0, 1) || !std::isfinite(eq.hpfFreqHz) ||
                !std::isfinite(eq.lowGainDb) || !std::isfinite(eq.midGainDb) ||
                !std::isfinite(eq.midFreqHz) || !std::isfinite(eq.highGainDb))
                return acknowledge(Result::Invalid);
            mixMask |= 1U << index;
            changedTimelineSource |=
                m5RetiredTracks_[index] || trackMuted_[index].load() != mix.muted ||
                trackSolo_[index].load() != mix.solo ||
                trackRole_[index].load() != static_cast<std::uint8_t>(role) ||
                (role == dsp::TrackRole::Keys &&
                 trackM5KeysRole_[index].load() != static_cast<std::uint8_t>(m5KeysRole));
            const auto oldEq = trackEqParams(index);
            const bool eqChanged = (oldEq.enabled || eq.enabled) && oldEq != eq;
            const bool preparedDry = isM5TunedTrack(next, role, m5KeysRole);
            const bool preparedWet =
                next.keysTailEnabled && role == dsp::TrackRole::Keys &&
                (send > 0 || trackReverbSend_[index].load() > 0) &&
                dsp::effectiveReverbMode(dsp::reverbParamsFromSnapshot(style), style.styleBypass) !=
                    dsp::ReverbMode::Off;
            const bool contributes = trackContributesToPreparationLocked(index);
            changedPreparedTrackMix |=
                ((role == dsp::TrackRole::Bass || role == dsp::TrackRole::Keys ||
                  role == dsp::TrackRole::Vocal) &&
                 (trackGain_[index].load() != mix.gain ||
                  (role != dsp::TrackRole::Vocal && trackPan_[index].load() != mix.pan))) ||
                ((preparedDry || preparedWet) && eqChanged && contributes) ||
                (preparedWet && contributes && trackReverbSend_[index].load() != send);
        }
        if (const auto &mix = timeline->masterMix) {
            if ((timeline->reload && mixMask != timeline->tracks) ||
                !within(mix->bpm, dsp::kMinBpm, dsp::kMaxBpm) ||
                !within(mix->signature.numerator, 1, 16) ||
                !within(mix->signature.denominator, 1, 16) || !std::isfinite(mix->gain) ||
                mix->gain < 0 || !std::isfinite(mix->limiter.ceilingDb) ||
                !std::isfinite(mix->limiter.releaseMs) || !std::isfinite(mix->reverb.roomSize) ||
                !std::isfinite(mix->reverb.damping) || !std::isfinite(mix->reverb.width) ||
                !std::isfinite(mix->reverb.returnGain))
                return acknowledge(Result::Invalid);
            style.masterReverb = mix->reverb;
        }
        std::array<std::array<std::int64_t, kMaxClipsPerTrack>, dsp::kMaxTracks> ids{};
        std::array<std::size_t, dsp::kMaxTracks> counts{};
        for (const auto &clip : timeline->clips) {
            if (clip.track >= dsp::kMaxTracks || !(timeline->tracks & (1U << clip.track)) ||
                !clip.payload || clip.payload->sampleRate != M5RenderPreparation::kSampleRate ||
                clip.id < 0 || clip.start < 0 || clip.trim < 0 || clip.length < 0)
                return acknowledge(Result::Invalid);
            const auto total = static_cast<std::int64_t>(clip.payload->totalFrames);
            const auto available = total - std::min(total, clip.trim);
            const auto length = clip.length == 0 ? available : std::min(available, clip.length);
            if (clip.start > std::numeric_limits<std::int64_t>::max() - length)
                return acknowledge(Result::Invalid);
            auto &count = counts[clip.track];
            auto &lane = ids[clip.track];
            if (count == lane.size() ||
                std::find(lane.begin(), lane.begin() + count, clip.id) != lane.begin() + count)
                return acknowledge(Result::Invalid);
            lane[count++] = clip.id;
        }
    }
    std::optional<M5VoiceCalibrationBindings> stagedCalibration;
    if (request.voiceCalibration)
        stagedCalibration =
            stageM5VoiceCalibrationLocked(*request.voiceCalibration, timeline, lock);
    else if (timeline && timeline->reload)
        stagedCalibration.emplace();
    bool changedCalibration = false;
    if (stagedCalibration) {
        for (std::size_t i = 0; i < stagedCalibration->size(); ++i) {
            const auto &nextBinding = (*stagedCalibration)[i];
            const auto &previous = m5VoiceCalibration_[i];
            if (nextBinding)
                calibrationMask |= 1U << i;
            changedCalibration |= nextBinding.has_value() != previous.has_value() ||
                                  (nextBinding && previous &&
                                   (nextBinding->input != previous->input ||
                                    nextBinding->pcm.lock() != previous->pcm.lock()));
        }
    }
    if ((calibrationMask & request.requiredVoiceCalibrationMask) !=
        request.requiredVoiceCalibrationMask)
        return acknowledge(Result::Invalid);
    const bool changedConfiguration = changedStyle || changedStyleControls || changedM5 ||
                                      changedVoiceProfiles || changedCalibration;
    if (!timeline && !changedConfiguration)
        return acknowledge(Result::NoOp);
    const bool changedSettings =
        changedConfiguration ||
        (timeline && (replacing || timeline->masterMix || !timeline->trackMix.empty()));
    if (changedSettings && m5ProjectContext_.settingsRevision ==
                               static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return acknowledge(Result::Invalid);
    if (timeline && timeline->reload && !validateOnly) {
        try {
            retiredPayloads_.reserve(retiredPayloads_.size() + dsp::kMaxTracks * kMaxClipsPerTrack);
        } catch (const std::bad_alloc &) {
            return acknowledge(Result::Invalid);
        }
    }
    if (validateOnly)
        return acknowledge(Result::Validated);

    // Reject and no-op above this boundary. Nothing below can reject the staged value.
    const bool changedVoicePreparation =
        next.enabled && (changedVoiceProfiles || changedCalibration);
    const bool changedWetStyle =
        next.keysTailEnabled && keysWetStyleChanged(currentStyleSnapshot_, style);
    const bool rebuildPreparation = changedPreparation || changedVoicePreparation ||
                                    changedWetStyle || (next.enabled && changedPreparedTrackMix);
    const bool reuseBackings = next.enabled && m5RequestedConfig_.enabled && !changedTimelineSource;
    if (reuseBackings && rebuildPreparation) {
        rememberM5BackingsLocked();
        if (!next.keysTailEnabled)
            m5ReusableBackings_.keysWet.reset();
    }
    std::optional<M5TransitionIntent> transition;
    if (timeline) {
        stopPlaybackLocked(lock);
    } else if (changedM5 || changedStyle || changedStyleControls || changedVoiceProfiles ||
               changedVoicePreparation) {
        transition = beginM5TransitionLocked(lock, true, M5RestartPolicy::PlaybackOnly);
    }
    if (changedStyle || changedStyleControls || (timeline && timeline->masterMix)) {
        styleIntensity_.store(style.styleIntensity, std::memory_order_relaxed);
        styleBypass_.store(style.styleBypass, std::memory_order_relaxed);
        currentStyleSnapshot_ = style;
        styleSnapshot_.publish(currentStyleSnapshot_);
    }
    m5RequestedConfig_ = next;
    m5AuthoredVoiceProfiles_ = voiceProfiles;
    m5RequestedTuner_ = tuner;
    m5RequestedKeysTail_ = keysTail;
    if (changedSettings && rebuildPreparation)
        bumpM5SettingsRevisionLocked(reuseBackings);
    else if (changedSettings)
        ++m5ProjectContext_.settingsRevision;
    if (changedPreparation)
        m5Selection_ = next.enabled ? M5PathStatus::Missing : M5PathStatus::Disabled;
    if (timeline && timeline->reload) {
        // The replacement advances source revision once for all staged lanes.
        constexpr bool advanceSourceRevision = false;
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            clearTrackClipsLocked(static_cast<std::int32_t>(track), advanceSourceRevision);
            const bool retired = !(timeline->tracks & (1U << track));
            if (nextProjectKey || retired)
                trackGeneration_[track].fetch_add(1);
            if (retired) {
                trackSolo_[track].store(false, std::memory_order_relaxed);
                trackMuted_[track].store(false, std::memory_order_relaxed);
            }
            m5RetiredTracks_[track] = retired;
        }
        std::array<std::size_t, dsp::kMaxTracks> count{};
        for (const auto &clip : timeline->clips) {
            auto &slot = trackClips_[clip.track][count[clip.track]++];
            publishClipSlotLocked(slot, clip.payload, clip.start, clip.trim, clip.length,
                                  advanceSourceRevision);
            slot.clipId = clip.id;
        }
        if (nextProjectKey) {
            m5ProjectContext_.projectId = std::move(timeline->projectId);
            m5ProjectContext_.projectKey = nextProjectKey;
            m5ProjectContext_.sessionGeneration = timeline->generation;
            m5ResourcesCoherent_ = true;
        }
    }
    if (timeline) {
        for (const auto &[index, mix, role, send, eq, m5KeysRole] : timeline->trackMix) {
            trackGain_[index].store(mix.gain, std::memory_order_relaxed);
            trackPan_[index].store(mix.pan, std::memory_order_relaxed);
            trackMuted_[index].store(mix.muted, std::memory_order_relaxed);
            trackSolo_[index].store(mix.solo, std::memory_order_relaxed);
            trackRole_[index].store(static_cast<std::uint8_t>(role), std::memory_order_relaxed);
            trackM5KeysRole_[index].store(static_cast<std::uint8_t>(m5KeysRole),
                                          std::memory_order_relaxed);
            trackReverbSend_[index].store(send, std::memory_order_relaxed);
            publishTrackEq(index, eq);
            m5RetiredTracks_[index] = false;
        }
        if (changedTimelineSource)
            bumpM5SourceRevisionLocked();
        if (const auto &mix = timeline->masterMix) {
            metronome_.setBpm(mix->bpm);
            tempoGrid_.setBpm(mix->bpm);
            metronome_.setTimeSignature(mix->signature);
            tempoGrid_.setTimeSignature(mix->signature);
            setMasterGain(mix->gain);
            setMasterLimiterParams(mix->limiter);
        }
    }
    if (stagedCalibration)
        m5VoiceCalibration_ = std::move(*stagedCalibration);
    finishM5TransitionLocked(lock, transition);
    return acknowledge(Result::Accepted);
}

#ifdef AUDIO_ENGINE_HOST_TEST
bool AudioEngine::setM5Configuration(dsp::m5::M5SignalPathConfig config, std::uint32_t version) {
    using namespace dsp::m5;
    if (version != kM5ConfigurationVersion ||
        (config.enabled &&
         (config.sampleRate != 48000 || (!config.requireTunedBass && !config.requireTunedKeys))))
        return false;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (m5UnavailableState_ == M5RenderCoordinator::State::Shutdown)
        return false;
    stopActiveM5Locked(lock);
    bumpM5SettingsRevisionLocked();
    config.projectSample = 0;
    config.modulationRevision = config.harmonicRevision = 0;
    config.modulation = nullptr;
    config.harmonic = nullptr;
    config.featuresContext = nullptr;
    config.readFeatures = nullptr;
    config.tunedBass = {};
    config.tunedKeys = {};
    config.keysTail = {};
    m5RequestedConfig_ = config.enabled ? config : M5SignalPathConfig{};
    m5RequestedTuner_ = {};
    m5RequestedKeysTail_ = {};
    m5Selection_ = config.enabled ? M5PathStatus::Missing : M5PathStatus::Disabled;
    return true;
}
#endif

dsp::m5::M5RenderCoordinator::RequestResult AudioEngine::submitCurrentM5Preparation(
    std::string_view projectId, std::uint64_t sessionGeneration, std::uint32_t requiredStreams,
    std::optional<std::size_t> vocalTrack, std::filesystem::path cacheRoot,
    const M5ProjectContext *expected) {
    using namespace dsp::m5;
    using Result = M5RenderCoordinator::RequestResult;
    M5RenderIdentity identity;
    std::uint64_t engineEpoch = 0;
    {
        const std::lock_guard lock(controlMutex_);
        if (expected && (!hasM5ProjectContextLocked() || expected->engineEpoch != m5EngineEpoch_ ||
                         expected->projectId != m5ProjectContext_.projectId ||
                         expected->sourceRevision != m5ProjectContext_.sourceRevision ||
                         expected->settingsRevision != m5ProjectContext_.settingsRevision ||
                         expected->sessionGeneration != m5ProjectContext_.sessionGeneration))
            return Result::Stale;
        if (!hasM5ProjectContextLocked() || !m5RequestedConfig_.enabled ||
            projectId != m5ProjectContext_.projectId ||
            sessionGeneration != m5ProjectContext_.sessionGeneration ||
            (vocalTrack && *vocalTrack >= dsp::kMaxTracks)) {
            m5FailureReason_ = M5PreparationFailureReason::InvalidContext;
            return Result::Invalid;
        }

        const std::uint32_t expectedStreams =
            M5PcmStream | (m5RequestedConfig_.requireModulation ? M5ModulationStream : 0U) |
            (m5RequestedConfig_.requireHarmonic ? M5HarmonicStream : 0U) |
            (m5RequestedConfig_.keysTailEnabled ? M5KeysWetStream : 0U);
        if (requiredStreams != expectedStreams) {
            m5FailureReason_ = M5PreparationFailureReason::InvalidStreams;
            return Result::Invalid;
        }

        const auto append = appendM5Fingerprint<std::uint64_t>;
        constexpr auto offset = kM5FingerprintOffset;
        const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
        std::uint64_t geometry = offset;
        std::uint64_t roles = offset;
        const auto sourceSeed =
            append(m5ProjectContext_.projectKey, m5ProjectContext_.sourceRevision);
        std::uint64_t bassInput = sourceSeed;
        std::uint64_t vocalInput = sourceSeed;
        std::uint64_t keysInput = sourceSeed;
        std::uint64_t keysSendInput = sourceSeed;
        constexpr std::uint64_t postInsertPcmVersion = 2; // Continuous EQ through clip gaps.
        std::uint64_t dryInserts = append(offset, postInsertPcmVersion);
        std::uint64_t wetInserts = append(offset, postInsertPcmVersion);
        const bool tuneKeys = m5RequestedConfig_.requireTunedKeys;
        const auto wet = keysWetConfig(currentStyleSnapshot_, m5RequestedKeysTail_);
        const auto wetMode = dsp::effectiveReverbMode(wet.reverb, wet.styleBypass);
        const bool wantsWet = (requiredStreams & M5KeysWetStream) != 0;
        const bool needsKeysSend = keysWetUsesSend(wantsWet, wetMode);
        std::int64_t start = std::numeric_limits<std::int64_t>::max();
        std::int64_t end = 0;
        std::optional<std::size_t> recordedVocal;
        std::optional<std::size_t> audibleVocal;
        bool anySolo = false;
        for (std::size_t track = 0; track < trackSolo_.size(); ++track)
            anySolo |=
                !m5RetiredTracks_[track] && trackSolo_[track].load(std::memory_order_relaxed);
        for (std::size_t track = 0; track < trackClips_.size(); ++track) {
            if (m5RetiredTracks_[track])
                continue;
            const auto role = trackRole_[track].load(std::memory_order_relaxed);
            const auto m5KeysRole = role == static_cast<std::uint8_t>(dsp::TrackRole::Keys)
                                        ? trackM5KeysRole_[track].load(std::memory_order_relaxed)
                                        : static_cast<std::uint8_t>(dsp::M5KeysRole::Riff);
            roles = append(append(append(roles, track), role), m5KeysRole);
            const bool audible = anySolo ? trackSolo_[track].load(std::memory_order_relaxed)
                                         : !trackMuted_[track].load(std::memory_order_relaxed);
            const auto gain = audible ? trackGain_[track].load(std::memory_order_relaxed) : 0.0F;
            const auto pan = trackPan_[track].load(std::memory_order_relaxed);
            const bool hasClips = trackHasClipsLocked(track);
            const auto eq = trackEqParams(track);
            const auto appendEq = [&](std::uint64_t input) {
                input = append(append(input, track), eq.hpfEnabled);
                for (const float value :
                     {eq.hpfFreqHz, eq.lowGainDb, eq.midGainDb, eq.midFreqHz, eq.highGainDb})
                    input = append(input, bits(value));
                return input;
            };
            if (hasClips && eq.enabled && gain > 0 &&
                isM5TunedTrack(m5RequestedConfig_, static_cast<dsp::TrackRole>(role),
                               static_cast<dsp::M5KeysRole>(m5KeysRole)))
                dryInserts = appendEq(dryInserts);
            switch (static_cast<dsp::TrackRole>(role)) {
            case dsp::TrackRole::Vocal:
                vocalInput = append(append(vocalInput, track), bits(gain));
                break;
            case dsp::TrackRole::Bass:
                bassInput = append(append(append(bassInput, track), bits(gain)), bits(pan));
                break;
            case dsp::TrackRole::Keys:
                if (static_cast<dsp::M5KeysRole>(m5KeysRole) == dsp::M5KeysRole::Bass) {
                    bassInput = append(append(append(bassInput, track), bits(gain)), bits(pan));
                } else {
                    keysInput = append(append(append(keysInput, track), bits(gain)), bits(pan));
                }
                if (const auto send = trackReverbSend_[track].load(std::memory_order_relaxed);
                    needsKeysSend && hasClips && gain > 0 && send > 0.0F) {
                    keysSendInput =
                        append(append(append(keysSendInput, track), bits(gain * send)), bits(pan));
                    if (eq.enabled)
                        wetInserts = appendEq(wetInserts);
                }
                break;
            default:
                break;
            }
            for (const auto &slot : trackClips_[track]) {
                if (!slot.owner || slot.controlDescriptor.length <= 0)
                    continue;
                if (!vocalTrack && role == static_cast<std::uint8_t>(dsp::TrackRole::Vocal)) {
                    if (!recordedVocal)
                        recordedVocal = track;
                    if (!audibleVocal && gain > 0.0F)
                        audibleVocal = track;
                }
                const auto &clip = slot.controlDescriptor;
                if (clip.start < 0 ||
                    clip.length > std::numeric_limits<std::int64_t>::max() - clip.start) {
                    m5FailureReason_ = M5PreparationFailureReason::InvalidRange;
                    return Result::Invalid;
                }
                const auto clipEnd = clip.start + clip.length;
                start = std::min(start, clip.start);
                end = std::max(end, clipEnd);
                geometry = append(geometry, track);
                geometry = append(geometry, static_cast<std::uint64_t>(slot.clipId));
                geometry = append(geometry, static_cast<std::uint64_t>(clip.start));
                geometry = append(geometry, static_cast<std::uint64_t>(clip.trim));
                geometry = append(geometry, static_cast<std::uint64_t>(clip.length));
            }
        }
        if (!vocalTrack)
            vocalTrack = audibleVocal ? audibleVocal : recordedVocal;
        if (!vocalTrack || start == std::numeric_limits<std::int64_t>::max() || start >= end) {
            m5FailureReason_ = M5PreparationFailureReason::InvalidRange;
            return Result::Invalid;
        }

        const auto nonzero = [](std::uint64_t value) noexcept { return value == 0 ? 1 : value; };
        identity.project = m5ProjectContext_.projectKey;
        identity.sourceRevision = m5ProjectContext_.sourceRevision;
        identity.settingsRevision = m5PreparationSettingsRevision_;
        identity.request = 0; // submitM5Preparation assigns the monotonic request serial.
        identity.sampleRate = M5RenderPreparation::kSampleRate;
        // The transport and auto-export timeline begin at project sample zero,
        // including leading silence before the first clip.
        identity.startSample = 0;
        identity.endSample = end;
        identity.clipGeometry = nonzero(geometry);
        identity.roles = nonzero(roles);
        identity.leadVocal = *vocalTrack + 1U;
        identity.modulation = nonzero(append(vocalInput, identity.leadVocal));
        identity.modulation =
            nonzero(append(identity.modulation, std::bit_cast<std::uint64_t>(metronome_.bpm())));
        identity.harmonic = nonzero(append(keysInput, bassInput));
        // The dry slot contains exactly one rendered target. Include its role
        // and post-insert mix without adding dependencies on the other bus.
        const auto sourceInput =
            append(append(tuneKeys ? keysInput : bassInput, tuneKeys), dryInserts);
        identity.sourcePcm = nonzero(append(sourceInput, identity.modulation));
        identity.microTuner = kM5PreparationAlgorithmVersion;
        const auto &tuner = m5RequestedTuner_;
        if (tuner.applyAuthoredCommand || tuner.followAmount01 == 0) {
            constexpr std::uint64_t authoredTunerAlgorithmVersion = 2;
            auto tuning = append(offset, authoredTunerAlgorithmVersion);
            tuning = append(tuning, std::bit_cast<std::uint32_t>(tuner.followAmount01));
            tuning = append(tuning, std::bit_cast<std::uint32_t>(tuner.fusionFrictionCents));
            tuning = append(tuning, std::bit_cast<std::uint32_t>(tuner.maxShiftCents));
            tuning = append(tuning, std::bit_cast<std::uint32_t>(tuner.slewCentsPerSec));
            tuning = append(tuning, tuner.justIntonation ? identity.harmonic : 0);
            identity.microTuner = nonzero(tuning);
        }
        identity.reverb = kM5PreparationAlgorithmVersion;
        identity.tail = kM5PreparationAlgorithmVersion;
        if (wantsWet) {
            const auto &r = wet.reverb;
            const auto &tail = wet.tail;
            auto reverb = append(offset, static_cast<std::uint64_t>(wetMode));
            const auto addReverb = [&](const dsp::ReverbParams &params) {
                for (const auto value :
                     {params.roomSize, params.damping, params.width, params.returnGain})
                    reverb = append(reverb, bits(value));
            };
            switch (wetMode) {
            case dsp::ReverbMode::Off:
                break;
            case dsp::ReverbMode::Stereo:
                addReverb(r.masterReverb);
                break;
            case dsp::ReverbMode::Smart:
                addReverb(r.reverb);
                for (const auto value :
                     {r.wetHpfFreqHz, r.wetLpfFreqHz, r.preDelayMs, r.duckThresholdDb, r.duckRatio,
                      r.duckAttackMs, r.duckReleaseMs, r.duckMaxReductionDb})
                    reverb = append(reverb, bits(value));
                break;
            }
            identity.reverb = nonzero(reverb);
            auto tailDependency = reverb; // Off uses an aligned silent backing.
            if (needsKeysSend) {
                tailDependency =
                    append(append(identity.harmonic, identity.modulation), keysSendInput);
                tailDependency = append(tailDependency, wetInserts);
                tailDependency = append(append(tailDependency, reverb), wet.styleBypass);
                for (const auto value :
                     {tail.followAmount01, tail.maxShiftCents, tail.returnLevelDb, tail.tailHpfHz,
                      tail.tailLpfHz, tail.holdMs, tail.releaseMs})
                    tailDependency = append(tailDependency, bits(value));
            }
            identity.tail = nonzero(tailDependency);
        }
        identity.algorithm = kM5PreparationAlgorithmVersion;
        identity.cacheFormat = M5PcmStore::kFormatVersion;
        engineEpoch = m5EngineEpoch_;
    }
    const auto result =
        submitM5Preparation(identity, projectId, sessionGeneration, engineEpoch, requiredStreams,
                            vocalTrack, std::move(cacheRoot), {}, expected);
    if (expected && result == Result::Invalid) {
        const std::lock_guard lock(controlMutex_);
        if (!matchesM5ContextLocked(identity, projectId, sessionGeneration, engineEpoch))
            return Result::Stale;
    }
    return result;
}

void AudioEngine::stopActiveM5Locked(ControlLock &lock) {
    beginM5TransitionLocked(lock, true, M5RestartPolicy::KeepStopped);
}

std::optional<AudioEngine::M5TransitionIntent>
AudioEngine::beginM5TransitionLocked(ControlLock &lock, bool incompatible, M5RestartPolicy policy) {
    if (!incompatible || !m5Coordinator_.activeBundle())
        return std::nullopt;

    auto result = M5TransitionResult::RestartProhibited;
    std::optional<M5TransitionIntent> restart;
    if (policy == M5RestartPolicy::PlaybackOnly) {
        if (!isTransportActive() || workerMode_ == WorkerMode::Recording || inputStream_ ||
            !hasM5ProjectContextLocked()) {
            result = M5TransitionResult::UnsupportedTransport;
        } else {
            const std::lock_guard intent(transportIntentMutex_);
            result = M5TransitionResult::Superseded;
            if (competingTransportCommands_ == 0 &&
                transportCommandSerial_ != std::numeric_limits<std::uint64_t>::max()) {
                restart = {transportCommandSerial_, m5ProjectContext_.projectKey,
                           m5ProjectContext_.sessionGeneration, m5EngineEpoch_, 0};
            }
        }
    }
    const auto next = stopPlaybackLocked(lock);
    invalidateAlignment();
    requestFxReset();
    if (restart)
        restart->projectSample = next;
    else
        m5LastTransition_ = {result, next};
    return restart;
}

bool AudioEngine::canRestartM5TransitionLocked(const M5TransitionIntent &intent) const noexcept {
    return competingTransportCommands_ == 0 && transportCommandSerial_ == intent.serial &&
           hasM5ProjectContextLocked() && m5ProjectContext_.projectKey == intent.project &&
           m5ProjectContext_.sessionGeneration == intent.session &&
           m5EngineEpoch_ == intent.engine &&
           m5UnavailableState_ != dsp::m5::M5RenderCoordinator::State::Shutdown &&
           workerMode_ != WorkerMode::Recording && !inputStream_;
}

void AudioEngine::finishM5TransitionLocked(ControlLock &lock,
                                           const std::optional<M5TransitionIntent> &restart) {
    if (!restart)
        return;
    {
        const std::lock_guard intent(transportIntentMutex_);
        if (!canRestartM5TransitionLocked(*restart)) {
            m5LastTransition_ = {M5TransitionResult::Superseded, restart->projectSample};
            return;
        }
    }
    const auto sampleRate = loadedTrackSampleRateLocked();
    if (sampleRate != kDefaultOutputSampleRate || !prepareTransportOutputLocked(lock, sampleRate)) {
        m5LastTransition_ = {M5TransitionResult::OutputPreparationFailed, restart->projectSample};
        return;
    }
    // Each participating edit invalidates its preparation. The stream operation lock
    // excludes submission of a new current bundle until this transaction completes.
    if (m5UnavailableState_ == dsp::m5::M5RenderCoordinator::State::Stale)
        m5Selection_ = dsp::m5::M5PathStatus::Stale;
    bool authorized;
    {
        const std::lock_guard intent(transportIntentMutex_);
        authorized = canRestartM5TransitionLocked(*restart);
    }
    auto result = M5TransitionResult::Superseded;
    if (authorized) {
        // Device start is provisional. Keep the operation locks through completion or rollback;
        // a competing request can publish while Oboe is blocked without waiting for either.
        const bool started = startPreparedOutputLocked(lock) && isTransportActive();
        const std::lock_guard intent(transportIntentMutex_);
        if (!started) {
            result = M5TransitionResult::OutputStartFailed;
        } else if (canRestartM5TransitionLocked(*restart)) {
            publishPlaybackActiveLocked();
            m5LastTransition_ = {M5TransitionResult::RestartedM4, restart->projectSample};
            return;
        }
    }
    stopPlaybackLocked(lock);
    if (result == M5TransitionResult::OutputStartFailed) {
        outputIdentity_.store(kFailedOutput, std::memory_order_release);
        m5Selection_ = dsp::m5::M5PathStatus::Unavailable;
    }
    m5LastTransition_ = {result, restart->projectSample};
}

void AudioEngine::detachM5Locked() noexcept {
    signalPath_.detachM5();
    // Neither a worker acknowledgement nor an Oboe state is a callback barrier.
    // Callers close admission and drain the stream before giving back the borrow.
    m5Coordinator_.deactivateAtStoppedBoundary(true);
    m5ActivePreparation_.reset();
    m5DeclaredLatency_ = 0;
    m5LastBlock_.store(kNoM5Block, std::memory_order_relaxed);
    m5Selection_ = m5RequestedConfig_.enabled ? dsp::m5::M5PathStatus::Missing
                                              : dsp::m5::M5PathStatus::Disabled;
}

void AudioEngine::selectM5Locked(ControlLock &lock) {
    M5_PREPARATION_MEMORY(Generation);
    using namespace dsp::m5;
    if (!m5RequestedConfig_.enabled)
        return;
    if (!currentM5PreparationIsFreshLocked()) {
        if (m5UnavailableState_ == M5RenderCoordinator::State::Stale)
            m5Selection_ = M5PathStatus::Stale;
        return;
    }
    const auto *published = m5Coordinator_.requestedBundle();
    const auto *resources = m5Coordinator_.readyResources();
    if (!published || !resources) {
        const auto state = m5Coordinator_.state();
        if (state == M5RenderCoordinator::State::ResourceLimited ||
            state == M5RenderCoordinator::State::Failed)
            m5Selection_ = M5PathStatus::Unavailable;
        return;
    }
    const auto identity = published->identity;
    const auto generation = published->generation;
    if (identity != m5CurrentPreparation_->identity ||
        generation != m5CurrentPreparation_->generation || !resources->matches(identity)) {
        m5Selection_ = M5PathStatus::Stale;
        return;
    }
    auto config = m5RequestedConfig_;
    config.projectSample = playheadFrames_.load(std::memory_order_relaxed);
    config.requireTunedKeys = m5CurrentPreparation_->tuneKeys;
    if (identity.sampleRate != config.sampleRate ||
        identity.algorithm != kM5PreparationAlgorithmVersion ||
        identity.cacheFormat != M5PcmStore::kFormatVersion ||
        referenceOutputRate_.load(std::memory_order_relaxed) != config.sampleRate) {
        m5Selection_ = M5PathStatus::Invalid;
        return;
    }
    const auto *pcm = resources->pcmResource();
    const auto *modulation = resources->timelineResource(M5RenderStream::Modulation);
    const auto *harmonic = resources->timelineResource(M5RenderStream::Harmonic);
    const auto *wet = resources->wetResource();
    const std::uint32_t required = M5PcmStream |
                                   (config.requireModulation ? M5ModulationStream : 0U) |
                                   (config.requireHarmonic ? M5HarmonicStream : 0U) |
                                   (config.keysTailEnabled ? M5KeysWetStream : 0U);
    if (resources->requiredStreams() != required || resources->completedMask() != required ||
        !pcm || (config.requireModulation && !modulation) ||
        (config.requireHarmonic && !harmonic) || (config.keysTailEnabled && !wet))
        return;
    if (pcm->residentGeneration() != generation || pcm->store().config().channels != 2 ||
        (modulation && modulation->residentGeneration() != generation) ||
        (harmonic && harmonic->residentGeneration() != generation) ||
        (wet && (wet->residentGeneration() != generation || wet->store().config().channels != 2))) {
        m5Selection_ = M5PathStatus::Invalid;
        return;
    }
    if (config.projectSample < resources->startSample() ||
        config.projectSample >= resources->endSample())
        return;
    if (config.requireTunedKeys)
        config.tunedKeys = bindM5Pcm(*pcm);
    else
        config.tunedBass = bindM5Pcm(*pcm);
    if (wet)
        config.keysTail = bindM5Pcm(*wet);
    config.modulationRevision = identity.modulation;
    config.harmonicRevision = identity.harmonic;
    config.modulation = modulation ? modulation->modulationProvider() : nullptr;
    config.harmonic = harmonic ? harmonic->harmonicProvider() : nullptr;
    const auto voiceDecisions = resources->sharedVoiceDecisions();
    if (!bindM5VoicePolicyLocked(config, identity, voiceDecisions.get()))
        return;
    const auto frames = static_cast<std::uint32_t>(std::min<std::int64_t>(
        pcm->initialWindowFrames(), resources->endSample() - config.projectSample));
    // startTransport holds both operation locks: edits cannot invalidate this
    // borrow and the worker pump cannot replace its owner while control is unlocked.
    lock.unlock();
    auto window = M5PrefetchStatus::Missing;
    bool attached = false;
    try {
        // One backing header or page is opened at a time. Include file buffering,
        // path conversions and temporary header/store objects in stopped scratch.
        constexpr std::uint64_t validationScratchBytes = 64 * 1024;
        const auto scratch = m5Coordinator_.reserveScratch(validationScratchBytes);
        // Resident pages can satisfy the complete initial read even if the
        // backing cache disappeared or its header changed since preparation.
        if (scratch.worker && pcm->store().backingFileMatches() &&
            (!wet || wet->store().backingFileMatches()) &&
            (!modulation || modulation->store().backingFileMatches()) &&
            (!harmonic || harmonic->store().backingFileMatches()))
            window = resources->servicePlaybackWindow(config.projectSample, frames);
        if (window == M5PrefetchStatus::Ready)
            attached = signalPath_.configureM5(config, m5Coordinator_.metadataAllocator()) &&
                       signalPath_.m5Applied();
    } catch (const std::bad_alloc &) {
    }
#ifdef AUDIO_ENGINE_HOST_TEST
    if (attached && test::beforeM5ActivationCommit)
        test::beforeM5ActivationCommit();
#endif
    lock.lock();
    auto selection =
        window == M5PrefetchStatus::Ready ? signalPath_.m5Status() : M5PathStatus::Unavailable;
    if (attached) {
        const auto *current = m5Coordinator_.requestedBundle();
        if (!currentM5PreparationIsFreshLocked() || !current || current->identity != identity ||
            current->generation != generation || m5Coordinator_.readyResources() != resources) {
            selection = M5PathStatus::Stale;
        } else if (m5Coordinator_.activateAtStoppedBoundary(identity) &&
                   m5Coordinator_.activateConfiguration(identity, config)) {
            m5ActivePreparation_ = m5CurrentPreparation_;
            m5ActiveConfigurationIdentity_ = m5ProjectContext_.settingsRevision;
            m5Selection_ = M5PathStatus::Ready;
            m5DeclaredLatency_ = signalPath_.m5LatencySamples();
            return;
        } else {
            selection = M5PathStatus::Unavailable;
        }
    }
    detachM5Locked();
    m5Selection_ = selection == M5PathStatus::Disabled ? M5PathStatus::Unavailable : selection;
    if (selection == M5PathStatus::Unavailable && m5CurrentPreparation_ &&
        m5CurrentPreparationIntent_) {
        m5FailedPreparation_ = *m5CurrentPreparationIntent_;
        m5UnavailableState_ = M5RenderCoordinator::State::Failed;
        m5FailureReason_ = M5PreparationFailureReason::ActivationUnavailable;
    }
}

bool AudioEngine::compatibleM5RefreshLocked(const M5PreparationIntent &intent) const noexcept {
    const auto *active = m5Coordinator_.activeBundle();
    const auto *config = m5Coordinator_.activeConfiguration();
    if (!active || !config || !m5ActivePreparation_)
        return false;
    const auto &binding = *m5ActivePreparation_;
    auto equivalent = intent.identity;
    equivalent.request = active->identity.request;
    // The bound config is installed only at start and cannot change while attached.
    // The same config, stream set and render dependencies keep the latency contract.
    return equivalent == active->identity && binding.identity == active->identity &&
           binding.generation == active->generation && binding.vocalTrack == intent.vocalTrack &&
           matchesM5ContextLocked(binding.identity, m5ProjectContext_.projectId,
                                  binding.sessionGeneration, binding.engineEpoch) &&
           active->requiredStreams == intent.requiredStreams &&
           std::cmp_equal(active->completedStreams, std::popcount(intent.requiredStreams)) &&
           config->sampleRate == equivalent.sampleRate &&
           referenceOutputRate_.load(std::memory_order_relaxed) == equivalent.sampleRate;
}

dsp::m5::M5RenderCoordinator::RequestResult AudioEngine::submitM5Preparation(
    dsp::m5::M5RenderIdentity identity, std::string_view projectId, std::uint64_t sessionGeneration,
    std::uint64_t engineEpoch, std::uint32_t requiredStreams, std::optional<std::size_t> vocalTrack,
    std::filesystem::path cacheRoot, dsp::m5::M5RenderBudget budget,
    const M5ProjectContext *expected) {
    using namespace dsp::m5;
    using Result = M5RenderCoordinator::RequestResult;
    const std::lock_guard operation(m5OperationMutex_);
    const std::lock_guard streamOperation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (m5UnavailableState_ == M5RenderCoordinator::State::Shutdown)
        return Result::Shutdown;
    if (expected && (expected->settingsRevision != m5ProjectContext_.settingsRevision ||
                     !matchesM5ContextLocked(identity, projectId, sessionGeneration, engineEpoch)))
        return Result::Stale;
    static std::atomic<std::uint64_t> lastRequest{0};
    identity.request = nextM5Serial(lastRequest);
    constexpr auto allStreams =
        M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;
    if (!validM5CaptureLocked(identity, projectId, sessionGeneration, engineEpoch, vocalTrack) ||
        requiredStreams == 0 || (requiredStreams & ~allStreams) != 0) {
        m5FailureReason_ =
            !validM5CaptureLocked(identity, projectId, sessionGeneration, engineEpoch, vocalTrack)
                ? M5PreparationFailureReason::InvalidContext
            : (requiredStreams == 0 || (requiredStreams & ~allStreams) != 0)
                ? M5PreparationFailureReason::InvalidStreams
                : M5PreparationFailureReason::InvalidContext;
        return Result::Invalid;
    }
    M5PreparationIntent intent{identity,         sessionGeneration, engineEpoch,
                               requiredStreams,  *vocalTrack,       budget,
                               m5RequestedTuner_};
    const auto &path = cacheRoot.native();
    if (path.size() >= intent.cacheRoot.size() || path.find('\0') != path.npos) {
        m5FailureReason_ = M5PreparationFailureReason::InvalidContext;
        return Result::Invalid;
    }
    std::ranges::copy(path, intent.cacheRoot.begin());

    const auto matchesRequest = [&](const auto &other) {
        auto equivalent = identity;
        equivalent.request = other.identity.request;
        return equivalent == other.identity && other.vocalTrack == *vocalTrack;
    };

    if (expected && currentM5PreparationIsFreshLocked() && matchesRequest(*m5CurrentPreparation_)) {
        const auto *bundle = m5Coordinator_.requestedBundle();
        const auto state = m5Coordinator_.state();
        if (bundle && bundle->identity == m5CurrentPreparation_->identity &&
            bundle->requiredStreams == requiredStreams &&
            (state == M5RenderCoordinator::State::Rendering ||
             state == M5RenderCoordinator::State::Ready ||
             state == M5RenderCoordinator::State::Active))
            return Result::Coalesced;
    }

    if (expected && m5DeferredPreparation_ && matchesRequest(*m5DeferredPreparation_) &&
        m5DeferredPreparation_->requiredStreams == requiredStreams)
        return Result::Backpressured;

    // The automatic pump must not stop compatible playback to prepare a different range.
    // A dependent edit already removed an incompatible Active at its commit boundary.
    if (expected && m5ActivePreparation_ && !compatibleM5RefreshLocked(intent)) {
        invalidateM5PreparationLocked(true);
        m5DeferredPreparation_ = intent;
        m5UnavailableState_ = M5RenderCoordinator::State::Deferred;
        return Result::Backpressured;
    }

    if (!m5Coordinator_.hasReplacementSlot()) {
        // A queued predecessor can acknowledge cancellation immediately. Reap it
        // before deciding whether this request must wait, without capturing PCM.
        invalidateM5PreparationLocked(true);
        {
            M5RenderCoordinator::Reclamation retired;
            m5Coordinator_.advance(retired);
            lock.unlock();
        }
        lock.lock();
        if (!m5Coordinator_.hasReplacementSlot()) {
            m5DeferredPreparation_ = intent;
            m5UnavailableState_ = M5RenderCoordinator::State::Deferred;
            return Result::Backpressured;
        }
    }

    return admitM5PreparationLocked(intent, lock, true);
}

dsp::m5::M5RenderCoordinator::RequestResult
AudioEngine::admitM5PreparationLocked(const M5PreparationIntent &intent, ControlLock &lock,
                                      bool allowTransportChange) {
    M5_PREPARATION_MEMORY(Generation);
    using namespace dsp::m5;
    using Result = M5RenderCoordinator::RequestResult;
    const auto &identity = intent.identity;
    const auto generation = m5Coordinator_.generation();
    // Exact project ID was checked at submission. The committed ID cannot change
    // without changing the session generation or closing the context.
    auto work = captureM5PreparationRequestLocked(
        identity, m5ProjectContext_.projectId, intent.sessionGeneration, intent.engineEpoch,
        generation, intent.requiredStreams, intent.vocalTrack, intent.budget, &m5FailureReason_);
    if (!work) {
        m5FailedPreparation_ = intent;
        m5UnavailableState_ = M5RenderCoordinator::State::Failed;
        m5Selection_ = M5PathStatus::Invalid;
        return Result::Invalid;
    }
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::afterM5Capture)
        test::afterM5Capture(*work);
#endif
    M5RenderCoordinator::Request request;
    M5RenderBudget reserve;
    try {
        const auto reusePcm = [&](auto &store, bool wet) {
            if (store && !matchesM5PcmBacking(store->config().identity, identity, wet))
                store.reset();
        };
        auto backings = m5ReusableBackings_;
        reusePcm(backings.bass, false);
        reusePcm(backings.keysWet, true);
        if (!(intent.requiredStreams & M5KeysWetStream))
            backings.keysWet.reset();
        const auto matchesTimeline = [&](const auto &store, std::uint64_t revision) {
            return store->revision() == revision &&
                   store->config().sampleRate == identity.sampleRate &&
                   store->config().sourceLength == identity.endSample - identity.startSample;
        };
        if (!(intent.requiredStreams & M5ModulationStream) ||
            (backings.modulation && !matchesTimeline(backings.modulation, identity.modulation)))
            backings.modulation.reset();
        if (!(intent.requiredStreams & M5HarmonicStream) ||
            (backings.harmonic && !matchesTimeline(backings.harmonic, identity.harmonic)))
            backings.harmonic.reset();
        work->backings = std::move(backings);
        const M5RenderPreparation::Config config{
            .cacheRoot = {}, .budget = intent.budget, .tuner = intent.tuner};
        reserve = M5RenderPreparation::reservation(config, *work, &request.voiceDecisionBytes);
        const auto allocator = m5Coordinator_.metadataAllocator();
        // Charge the immutable path before copying it. Construct the worker's
        // filesystem objects only after its workspace has been reserved.
        request.cacheRoot =
            std::allocate_shared<M5CachePath>(allocator, intent.cacheRoot.data(), allocator);
        request.preparationLimit = intent.budget;
        request.tuner = intent.tuner;
        request.keysWet = work->keysWet;
        request.renderFunction =
            +[](const M5RenderWorkRequest &work, const std::atomic_bool &cancel,
                M5RenderWorker::CompletionSink sink) {
                M5RenderPreparation::Config config{.cacheRoot = work.cacheRoot->c_str(),
                                                   .budget = work.preparationLimit,
                                                   .tuner = work.tuner};
                config.wet = work.keysWet;
                const M5RenderPreparation render(std::move(config));
#ifdef AUDIO_ENGINE_HOST_TEST
                if (test::beforeM5Render)
                    test::beforeM5Render(work, cancel);
                render.prepare(work, cancel, [&](M5StreamCompletion completion) {
                    if (test::beforeM5WorkerCompletion)
                        test::beforeM5WorkerCompletion(completion);
                    sink(std::move(completion));
                    if (test::afterM5WorkerDelivery)
                        test::afterM5WorkerDelivery();
                });
#else
                render.prepare(work, cancel, std::move(sink));
#endif
            };
    } catch (const std::bad_alloc &) {
        m5FailedPreparation_ = intent;
        m5UnavailableState_ = M5RenderCoordinator::State::ResourceLimited;
        m5Selection_ = M5PathStatus::Unavailable;
        m5FailureReason_ = M5PreparationFailureReason::ResourceLimited;
        return Result::ResourceLimited;
    }
    request.identity = identity;
    request.requiredStreams = work->requiredStreams;
    request.startSample = work->startSample;
    request.endSample = work->endSample;
    request.workerTempBytes = reserve.workerTemp;
    request.residentPcmBytes = reserve.residentPcm;
    request.residentTimelineBytes = reserve.residentTimeline;
    request.aggregateBytes = reserve.aggregate;
    request.diskCacheBytes = reserve.diskCache;
    request.tempoBpm = work->tempoBpm;
    request.sourcePcm = std::move(work->sourcePcm);
    request.vocalPcm = std::move(work->vocalPcm);
    request.keysPcm = std::move(work->keysPcm);
    request.keysSendPcm = std::move(work->keysSendPcm);
    request.tuneKeys = work->tuneKeys;
    request.engineEpoch = work->engineEpoch;
    request.projectProvenance = std::move(work->projectProvenance);
    request.backings = std::move(work->backings);
    request.voicePolicy = std::move(work->voicePolicy);
    if (allowTransportChange && !compatibleM5RefreshLocked(intent))
        stopActiveM5Locked(lock);
    invalidateM5PreparationLocked();
    m5CurrentPreparation_ = {identity,           generation,
                             intent.engineEpoch, intent.sessionGeneration,
                             intent.vocalTrack,  work->tuneKeys};
    m5CurrentPreparationIntent_ = intent;
    m5UnavailableState_ = M5RenderCoordinator::State::Pending;
    {
        M5RenderCoordinator::Reclamation retired;
        m5Coordinator_.advance(retired);
        lock.unlock();
    }
    lock.lock();
    const auto result = m5Coordinator_.request(request);
    if (result != Result::Accepted) {
        m5FailedPreparation_ = intent;
        m5UnavailableState_ = result == Result::ResourceLimited
                                  ? M5RenderCoordinator::State::ResourceLimited
                                  : M5RenderCoordinator::State::Failed;
        m5Selection_ =
            result == Result::ResourceLimited ? M5PathStatus::Unavailable : M5PathStatus::Invalid;
        m5FailureReason_ = result == Result::ResourceLimited
                               ? M5PreparationFailureReason::ResourceLimited
                               : M5PreparationFailureReason::WorkerFailed;
        return result;
    }
    if (!m5Coordinator_.beginRendering(identity)) {
        m5FailedPreparation_ = intent;
        m5UnavailableState_ = M5RenderCoordinator::State::ResourceLimited;
        m5Selection_ = M5PathStatus::Unavailable;
        m5FailureReason_ = M5PreparationFailureReason::ResourceLimited;
        return Result::ResourceLimited;
    }
    m5FailureReason_ = M5PreparationFailureReason::None;
    m5FailedPreparation_.reset();
    return result;
}

dsp::m5::M5RenderCoordinator::RequestResult AudioEngine::retryM5Preparation() {
    using Result = dsp::m5::M5RenderCoordinator::RequestResult;
    const std::lock_guard operation(m5OperationMutex_);
    const std::lock_guard streamOperation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (m5UnavailableState_ == dsp::m5::M5RenderCoordinator::State::Shutdown)
        return Result::Shutdown;
    if (!m5FailedPreparation_)
        return Result::Invalid;
    const auto intent = *m5FailedPreparation_;
    if (!matchesM5ContextLocked(intent.identity, m5ProjectContext_.projectId,
                                intent.sessionGeneration, intent.engineEpoch))
        return Result::Stale;
    return admitM5PreparationLocked(intent, lock, true);
}

bool AudioEngine::cancelM5Preparation() {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    m5ReusableBackings_ = {};
    if (m5DeferredPreparation_) {
        invalidateM5PreparationLocked();
        m5UnavailableState_ = dsp::m5::M5RenderCoordinator::State::Cancelled;
        return true;
    }
    if (!m5CurrentPreparation_)
        return false;
    if (m5Coordinator_.activeIdentity() == m5CurrentPreparation_->identity)
        stopActiveM5Locked(lock);
    return m5Coordinator_.invalidateRequested();
}

void AudioEngine::shutdownM5Preparation() {
    using Coordinator = dsp::m5::M5RenderCoordinator;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(m5OperationMutex_);
    {
        const std::lock_guard streamOperation(streamOperationMutex_);
        ControlLock lock(controlMutex_);
        if (m5UnavailableState_ == Coordinator::State::Shutdown)
            return;
        stopActiveM5Locked(lock);
        m5RequestedConfig_ = {};
        m5AuthoredVoiceProfiles_ = {};
        m5VoiceCalibration_ = {};
        m5RequestedTuner_ = {};
        m5RequestedKeysTail_ = {};
        m5Selection_ = dsp::m5::M5PathStatus::Disabled;
        invalidateM5PreparationLocked();
        m5UnavailableState_ = Coordinator::State::Shutdown;
    }
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::afterM5ShutdownInvalidation)
        test::afterM5ShutdownInvalidation();
#endif
    m5Coordinator_.stopWorker();
    Coordinator::Reclamation retired;
    const std::lock_guard lock(controlMutex_);
    m5Coordinator_.advance(retired);
}

AudioEngine::M5PreparationStatus AudioEngine::advanceM5Preparation() {
    M5_PREPARATION_MEMORY(Generation);
    using Coordinator = dsp::m5::M5RenderCoordinator;
    const std::lock_guard operation(m5OperationMutex_);
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::beforeM5PublicationLock)
        test::beforeM5PublicationLock();
#endif
    {
        Coordinator::Reclamation retired;
        const std::lock_guard lock(controlMutex_);
        const auto *bundle = m5Coordinator_.requestedBundle();
        if (m5CurrentPreparation_ &&
            (!currentM5PreparationIsFreshLocked() ||
             (bundle && (bundle->identity != m5CurrentPreparation_->identity ||
                         bundle->generation != m5CurrentPreparation_->generation))))
            invalidateM5PreparationLocked();
#ifdef AUDIO_ENGINE_HOST_TEST
        if (test::insideM5PublicationLock)
            test::insideM5PublicationLock();
#endif
        m5Coordinator_.advance(retired);
        if (m5CurrentPreparation_ && m5CurrentPreparationIntent_ &&
            m5Coordinator_.requestedIdentity() == m5CurrentPreparation_->identity) {
            const auto state = m5Coordinator_.state();
            if (state == Coordinator::State::Failed ||
                state == Coordinator::State::ResourceLimited) {
                m5FailedPreparation_ = *m5CurrentPreparationIntent_;
                m5FailureReason_ = state == Coordinator::State::ResourceLimited
                                       ? M5PreparationFailureReason::ResourceLimited
                                       : M5PreparationFailureReason::WorkerFailed;
            }
        }
        if (!m5DeferredPreparation_ || !m5Coordinator_.hasReplacementSlot())
            return m5PreparationStatusLocked();
    }
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::beforeM5DeferredCapture)
        test::beforeM5DeferredCapture();
#endif
    // Recheck intent and slot after reclamation and before the one capture attempt.
    // An incompatible deferred request waits for a stopped boundary; the pump
    // does not initiate a transport transition.
    const std::lock_guard streamOperation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (m5DeferredPreparation_ && m5Coordinator_.hasReplacementSlot() &&
        (!m5Coordinator_.activeBundle() || compatibleM5RefreshLocked(*m5DeferredPreparation_))) {
        const auto intent = *m5DeferredPreparation_;
        const auto result = admitM5PreparationLocked(intent, lock, false);
        if (m5DeferredPreparation_) {
            // A failed capture is terminal. A later pump cannot recapture it.
            const auto failedIntent = m5FailedPreparation_;
            const auto failureReason = m5FailureReason_;
            invalidateM5PreparationLocked();
            m5FailedPreparation_ = failedIntent;
            m5UnavailableState_ = result == Coordinator::RequestResult::ResourceLimited
                                      ? Coordinator::State::ResourceLimited
                                      : Coordinator::State::Failed;
            m5FailureReason_ = result == Coordinator::RequestResult::ResourceLimited
                                   ? M5PreparationFailureReason::ResourceLimited
                               : failureReason != M5PreparationFailureReason::None
                                   ? failureReason
                                   : M5PreparationFailureReason::WorkerFailed;
        }
    }
    return m5PreparationStatusLocked();
}

AudioEngine::M5PreparationStatus AudioEngine::m5PreparationStatus() const {
    const std::lock_guard lock(controlMutex_);
    return m5PreparationStatusLocked();
}

std::optional<dsp::m5::VoiceProfileObservation>
AudioEngine::captureM5VoiceDecisionAtStoppedPlayhead(
    const dsp::m5::M5RenderIdentity &identity) const {
    using namespace dsp::m5;
    const std::lock_guard lock(controlMutex_);
    if (isTransportActive() || !currentM5PreparationIsFreshLocked() ||
        m5CurrentPreparation_->identity != identity)
        return std::nullopt;
    const auto sample = playheadFrames_.load(std::memory_order_relaxed);
    if (sample < identity.startSample || sample >= identity.endSample)
        return std::nullopt;
    const auto *resources = m5Coordinator_.readyResources();
    if (!resources)
        resources = m5Coordinator_.activeResources();
    if (!resources || !resources->matches(identity))
        return std::nullopt;
    const auto *modulation = resources->timelineResource(M5RenderStream::Modulation);
    if (!modulation || modulation->residentGeneration() != m5CurrentPreparation_->generation ||
        !modulation->voiceDecisions())
        return std::nullopt;
    const auto *decisions = modulation->voiceDecisions();
    if (!decisions->matches(identity))
        return std::nullopt;
    return decisions->at(sample);
}

AudioEngine::M5PreparationStatus AudioEngine::m5PreparationStatusLocked() const noexcept {
    using namespace dsp::m5;
    M5PreparationStatus result{.state = m5UnavailableState_,
                               .selection = m5Selection_,
                               .declaredLatencySamples = m5DeclaredLatency_,
                               .lastTransition = m5LastTransition_,
                               .failureReason = m5FailureReason_};
    if (m5RequestedConfig_.enabled)
        result.requested = m5RequestedConfig_;
    if (hasM5ProjectContextLocked()) {
        result.sessionGeneration = m5ProjectContext_.sessionGeneration;
        result.sourceRevision = m5ProjectContext_.sourceRevision;
        result.settingsRevision = m5ProjectContext_.settingsRevision;
    }
    if (const auto *active = m5Coordinator_.activeBundle()) {
        result.active = *active;
        const auto block = m5LastBlock_.load(std::memory_order_relaxed);
        if (block != kNoM5Block)
            result.blockResult = static_cast<M5PathStatus>(block);
        if (!result.blockResult || result.blockResult == M5PathStatus::Ready) {
            if (const auto *config = m5Coordinator_.activeConfiguration()) {
                const auto &voice = config->voiceProfile;
                VoiceProfileObservation observation;
                // Active can retain its original settings revision when an edit
                // affects only a different requested range.
                if (result.blockResult == M5PathStatus::Ready && voice.enabled &&
                    active->identity.sourceRevision == result.sourceRevision &&
                    signalPath_.tryReadM5VoiceObservation(observation) &&
                    observation.revision == voice.revision &&
                    observation.sampleIndex >= active->identity.startSample &&
                    observation.sampleIndex < active->identity.endSample) {
                    using VoiceMode = M5PreparationStatus::VoiceMode;
                    using Mode = RegisterEstimator::Mode;
                    const auto sections = std::span(voice.sections).first(voice.sectionCount);
                    const auto section = std::ranges::lower_bound(
                        sections, observation.sampleIndex + 1, {}, &VoiceProfileSection::endSample);
                    if (section != sections.end() &&
                        section->startSample <= observation.sampleIndex) {
                        if (observation.profileApplied)
                            result.effectiveVoiceMode = VoiceMode::Section;
                    } else if (voice.mode == Mode::Auto && voice.hasChest && voice.hasFalsetto &&
                               voice.chest.calibrated && voice.falsetto.calibrated) {
                        result.effectiveVoiceMode = VoiceMode::Auto;
                    } else if (observation.profileApplied) {
                        result.effectiveVoiceMode = VoiceMode::Manual;
                    }
                    result.voiceObservation = observation;
                }
                result.effective = *config;
                result.effectiveConfigurationIdentity = m5ActiveConfigurationIdentity_;
                result.effective->modulation = nullptr;
                result.effective->harmonic = nullptr;
                result.effective->featuresContext = nullptr;
                result.effective->readFeatures = nullptr;
                result.effective->voiceDecisionTimeline = nullptr;
                result.effective->tunedBass = {};
                result.effective->tunedKeys = {};
                result.effective->keysTail = {};
            }
        }
        if (result.blockResult == M5PathStatus::Ready && hasLiveOutput())
            result.effectiveLatencySamples = m5DeclaredLatency_;
    }
    if (m5DeferredPreparation_)
        result.requestedIdentity = m5DeferredPreparation_->identity;
    else if (currentM5PreparationIsFreshLocked())
        result.requestedIdentity = m5CurrentPreparation_->identity;
    else if (m5FailedPreparation_)
        result.requestedIdentity = m5FailedPreparation_->identity;
    if (!currentM5PreparationIsFreshLocked() && !m5FailedPreparation_ && !m5DeferredPreparation_)
        return result;
    if (!currentM5PreparationIsFreshLocked()) {
        const auto &intent =
            m5DeferredPreparation_ ? *m5DeferredPreparation_ : *m5FailedPreparation_;
        result.requiredStreams = std::popcount(intent.requiredStreams);
        return result;
    }
    if (m5Coordinator_.requestedIdentity() != m5CurrentPreparation_->identity)
        return result;
    result.state = m5Coordinator_.state();
    if (m5FailedPreparation_ && m5FailedPreparation_->identity == m5CurrentPreparation_->identity) {
        result.state = m5FailureReason_ == M5PreparationFailureReason::ResourceLimited
                           ? M5RenderCoordinator::State::ResourceLimited
                           : M5RenderCoordinator::State::Failed;
        result.requiredStreams = std::popcount(m5FailedPreparation_->requiredStreams);
    }
    if (const auto *bundle = m5Coordinator_.requestedBundle();
        bundle && bundle->generation == m5CurrentPreparation_->generation) {
        result.preparationGeneration = bundle->generation;
        result.completedStreams = bundle->completedStreams;
        result.requiredStreams = std::popcount(bundle->requiredStreams);
        if (m5Coordinator_.readyResources())
            result.ready = *bundle;
    }
    return result;
}

#ifdef AUDIO_ENGINE_HOST_TEST
bool AudioEngine::reconcileM5CacheRootForTest(const std::filesystem::path &root) {
    return productionM5DiskLedger()->reconcile(root);
}

std::uint64_t AudioEngine::m5DiskCacheBytesForTest() { return productionM5DiskLedger()->load(); }

dsp::m5::M5MemoryReservation::Ledger::Usage AudioEngine::m5MemoryUsageForTest() {
    return productionM5MemoryLedger()->usage();
}

bool AudioEngine::waitForM5WorkerStoppedForTest(const dsp::m5::M5RenderIdentity &identity,
                                                std::uint64_t generation) {
    const std::lock_guard operation(m5OperationMutex_);
    return m5Coordinator_.waitForWorkerStoppedForTest(identity, generation);
}
#endif

void AudioEngine::ClipPayload::addProjectOwner() const noexcept {
    const std::lock_guard lock(ownersMutex_);
    if (projectOwners_++ == 0 && preparationReservation_)
        preparationReservation_->setSourceOwned(false);
}

void AudioEngine::ClipPayload::removeProjectOwner() const noexcept {
    const std::lock_guard lock(ownersMutex_);
    if (--projectOwners_ == 0 && preparationReservation_)
        preparationReservation_->setSourceOwned(true);
}

void AudioEngine::reapRetiredPayloadsLocked() noexcept {
    // The payloads are freed only while no callback reads them. A callback announces
    // itself with audioReaders_, so a non-zero counter means "keep the payload alive".
    if (audioReaders_.load(std::memory_order_seq_cst) != 0) {
        return;
    }
    for (const auto &payload : retiredPayloads_)
        payload->removeProjectOwner();
    retiredPayloads_.clear();
}

bool AudioEngine::addPreparedClip(std::int32_t trackIndex, std::int64_t clipId,
                                  std::shared_ptr<const ClipPayload> payload,
                                  std::int64_t startFrame, std::int64_t trimStartFrames,
                                  std::int64_t lengthFrames) {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    return addPreparedClipLocked(lock, trackIndex, clipId, std::move(payload), startFrame,
                                 trimStartFrames, lengthFrames);
}

bool AudioEngine::addPreparedClipLocked(ControlLock &lock, std::int32_t trackIndex,
                                        std::int64_t clipId,
                                        std::shared_ptr<const ClipPayload> payload,
                                        std::int64_t startFrame, std::int64_t trimStartFrames,
                                        std::int64_t lengthFrames) {
    if (!payload || trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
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

    stopActiveM5Locked(lock);
    publishClipSlotLocked(slots[freeIndex], std::move(payload), startFrame, trimStartFrames,
                          lengthFrames);
    slots[freeIndex].clipId = clipId;
    reapRetiredPayloadsLocked();
    return true;
}

void AudioEngine::clearTrackClips(std::int32_t trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks))
        return;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (std::ranges::any_of(trackClips_[static_cast<std::size_t>(trackIndex)],
                            [](const auto &slot) { return slot.owner != nullptr; }))
        stopActiveM5Locked(lock);
    clearTrackClipsLocked(trackIndex);
}

void AudioEngine::retireTrack(std::int32_t trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    stopActiveM5Locked(lock);
    clearTrackClipsLocked(trackIndex);
    const auto index = static_cast<std::size_t>(trackIndex);
    trackSolo_[index].store(false, std::memory_order_relaxed);
    trackMuted_[index].store(false, std::memory_order_relaxed);
    if (!m5RetiredTracks_[index]) {
        m5RetiredTracks_[index] = true;
        bumpM5SourceRevisionLocked();
    }
    // Publish retirement after unpublishing old clips and before publishing new clips.
    trackGeneration_[index].fetch_add(1);
}

bool AudioEngine::addTrackClip(std::int32_t trackIndex, std::int64_t clipId,
                               const std::string &wavPath, std::int64_t startFrame,
                               std::int64_t trimStartFrames, std::int64_t lengthFrames) {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks))
        return false;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    auto payload = loadClipPayloadLocked(lock, wavPath);
    if (!payload) {
        if (workerMode_ != WorkerMode::Recording)
            recordingError_ = "Clip must contain readable PCM at the 48000 Hz project rate";
        return false;
    }
    return addPreparedClipLocked(lock, trackIndex, clipId, std::move(payload), startFrame,
                                 trimStartFrames, lengthFrames);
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
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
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
    const auto start = std::max<std::int64_t>(0, startFrame);
    const auto &old = slot->controlDescriptor;
    if (start != old.start || trim != old.trim || length != old.length) {
        stopActiveM5Locked(lock);
        slot->publish({slot->owner.get(), start, trim, length});
        bumpM5SourceRevisionLocked();
    }
    return true;
}

bool AudioEngine::removeTrackClip(std::int32_t trackIndex, std::int64_t clipId) {
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    auto *slot = findClipSlotLocked(trackIndex, clipId);
    if (slot == nullptr) {
        return false;
    }
    // Allocate before unpublishing so a failed retirement leaves the slot intact.
    retiredPayloads_.reserve(retiredPayloads_.size() + 1);
    stopActiveM5Locked(lock);
    slot->publish({});
    retiredPayloads_.push_back(std::move(slot->owner));
    slot->clipId = 0;
    bumpM5SourceRevisionLocked();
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
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const bool sourceChanged = trackMuted_[index].load() != muted ||
                               trackSolo_[index].load() != solo || m5RetiredTracks_[index];
    const bool settingsChanged =
        trackGain_[index].load() != safeGain || trackPan_[index].load() != safePan;
    if (settingsChanged && !sourceChanged)
        rememberM5BackingsLocked();
    const auto transition = beginM5TransitionLocked(
        lock, sourceChanged || settingsChanged,
        m5RetiredTracks_[index] ? M5RestartPolicy::KeepStopped : M5RestartPolicy::PlaybackOnly);
    trackGain_[index].store(safeGain, std::memory_order_relaxed);
    trackPan_[index].store(safePan, std::memory_order_relaxed);
    trackMuted_[index].store(muted, std::memory_order_relaxed);
    trackSolo_[index].store(solo, std::memory_order_relaxed);
    if (sourceChanged)
        bumpM5SourceRevisionLocked();
    m5RetiredTracks_[index] = false;
    if (settingsChanged)
        bumpM5SettingsRevisionLocked(!sourceChanged);
    finishM5TransitionLocked(lock, transition);
}

void AudioEngine::setMasterGain(float gain) noexcept {
    const float safeGain = (std::isfinite(gain) && gain >= 0.0F) ? gain : 1.0F;
    masterGainLinear_.store(safeGain, std::memory_order_relaxed);
}

bool AudioEngine::trackHasClipsLocked(std::size_t index,
                                      const dsp::m5::M5RenderIdentity *range) const noexcept {
    return std::ranges::any_of(trackClips_[index], [range](const auto &slot) {
        return slot.owner &&
               (range ? slot.controlDescriptor.overlaps(range->startSample, range->endSample)
                      : slot.controlDescriptor.length > 0);
    });
}

bool AudioEngine::trackIsAudibleForPreparationLocked(std::size_t index) const noexcept {
    if (m5RetiredTracks_[index] || !(trackGain_[index].load() > 0.0F))
        return false;
    if (!trackSolo_[index].load()) {
        if (trackMuted_[index].load())
            return false;
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
            if (!m5RetiredTracks_[track] && trackSolo_[track].load())
                return false;
        }
    }
    return true;
}

bool AudioEngine::trackContributesToPreparationLocked(std::size_t index) const noexcept {
    if (!trackIsAudibleForPreparationLocked(index))
        return false;
    if (!m5CurrentPreparation_ && !m5ActivePreparation_ && !m5DeferredPreparation_)
        return trackHasClipsLocked(index);
    return (m5ActivePreparation_ && trackHasClipsLocked(index, &m5ActivePreparation_->identity)) ||
           (m5CurrentPreparation_ &&
            trackHasClipsLocked(index, &m5CurrentPreparation_->identity)) ||
           (m5DeferredPreparation_ &&
            trackHasClipsLocked(index, &m5DeferredPreparation_->identity));
}

// --- Spec 008: real-time channel EQ and master limiter --------------------------------

void AudioEngine::setTrackEqParams(std::int32_t trackIndex,
                                   const dsp::ChannelEqParams &params) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    const auto index = static_cast<std::size_t>(trackIndex);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const auto old = trackEqParams(index);
    const bool changed = old != params;
    const auto role = static_cast<dsp::TrackRole>(trackRole_[index].load());
    const auto keysRole = static_cast<dsp::M5KeysRole>(trackM5KeysRole_[index].load());
    const bool preparedDry = isM5TunedTrack(m5RequestedConfig_, role, keysRole);
    const bool preparedWet = trackReverbSend_[index].load() > 0 && trackFeedsM5KeysWetLocked(role);
    const bool rebuildPreparation = changed && (old.enabled || params.enabled) &&
                                    (preparedDry || preparedWet) &&
                                    trackContributesToPreparationLocked(index);
    const bool restartActive = rebuildPreparation && m5ActivePreparation_ &&
                               trackHasClipsLocked(index, &m5ActivePreparation_->identity);
    if (rebuildPreparation)
        rememberM5BackingsLocked();
    const auto transition =
        beginM5TransitionLocked(lock, restartActive, M5RestartPolicy::PlaybackOnly);
    publishTrackEq(index, params);
    if (rebuildPreparation)
        bumpM5SettingsRevisionLocked(true);
    else if (changed)
        ++m5ProjectContext_.settingsRevision;
    finishM5TransitionLocked(lock, transition);
}

dsp::ChannelEqParams AudioEngine::trackEqParams(std::size_t index) const noexcept {
    return {eqEnabled_[index].load(std::memory_order_relaxed),
            eqHpfEnabled_[index].load(std::memory_order_relaxed),
            eqHpfFreqHz_[index].load(std::memory_order_relaxed),
            eqLowGainDb_[index].load(std::memory_order_relaxed),
            eqMidGainDb_[index].load(std::memory_order_relaxed),
            eqMidFreqHz_[index].load(std::memory_order_relaxed),
            eqHighGainDb_[index].load(std::memory_order_relaxed)};
}

void AudioEngine::publishTrackEq(std::size_t index, const dsp::ChannelEqParams &params) noexcept {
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

bool AudioEngine::trackFeedsM5KeysWetLocked(dsp::TrackRole role) const noexcept {
    return role == dsp::TrackRole::Keys &&
           keysWetUsesSend(
               m5RequestedConfig_.keysTailEnabled,
               dsp::effectiveReverbMode(dsp::reverbParamsFromSnapshot(currentStyleSnapshot_),
                                        currentStyleSnapshot_.styleBypass));
}

void AudioEngine::setTrackReverbSend(std::int32_t trackIndex, float send) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const auto index = static_cast<std::size_t>(trackIndex);
    auto &value = trackReverbSend_[index];
    const auto safeSend = std::isfinite(send) ? std::clamp(send, 0.0F, 1.0F) : 0.0F;
    if (value.load(std::memory_order_relaxed) == safeSend)
        return;
    const auto role = static_cast<dsp::TrackRole>(trackRole_[index].load());
    const bool rebuildPreparation =
        trackFeedsM5KeysWetLocked(role) && trackContributesToPreparationLocked(index);
    const bool restartActive = rebuildPreparation && m5ActivePreparation_ &&
                               trackHasClipsLocked(index, &m5ActivePreparation_->identity);
    if (rebuildPreparation)
        rememberM5BackingsLocked();
    const auto transition =
        beginM5TransitionLocked(lock, restartActive, M5RestartPolicy::PlaybackOnly);
    value.store(safeSend, std::memory_order_relaxed);
    if (rebuildPreparation)
        bumpM5SettingsRevisionLocked(true);
    else
        ++m5ProjectContext_.settingsRevision;
    finishM5TransitionLocked(lock, transition);
}

void AudioEngine::setMasterReverbParams(const dsp::ReverbParams &params) noexcept {
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const auto &old = currentStyleSnapshot_.masterReverb;
    if (old.enabled == params.enabled && old.roomSize == params.roomSize &&
        old.damping == params.damping && old.width == params.width &&
        old.returnGain == params.returnGain)
        return;

    auto style = currentStyleSnapshot_;
    style.masterReverb = params;
    const bool rebuildPreparation =
        m5RequestedConfig_.keysTailEnabled && keysWetStyleChanged(currentStyleSnapshot_, style);
    if (rebuildPreparation)
        rememberM5BackingsLocked();
    const auto transition =
        beginM5TransitionLocked(lock, rebuildPreparation, M5RestartPolicy::PlaybackOnly);
    currentStyleSnapshot_ = style;
    styleSnapshot_.publish(currentStyleSnapshot_);
    if (rebuildPreparation)
        bumpM5SettingsRevisionLocked(true);
    else
        ++m5ProjectContext_.settingsRevision;
    finishM5TransitionLocked(lock, transition);
}

float AudioEngine::masterGainReductionDb() const noexcept {
    const auto value = masterGainReductionDb_.load(std::memory_order_relaxed);
    return isTransportActive() ? value : 0.0F;
}

void AudioEngine::setTrackRole(std::int32_t trackIndex, dsp::TrackRole role) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks)) {
        return;
    }
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const auto value = static_cast<std::uint8_t>(role);
    auto &current = trackRole_[static_cast<std::size_t>(trackIndex)];
    if (current.load() != value) {
        stopActiveM5Locked(lock);
        current.store(value, std::memory_order_relaxed);
        bumpM5SourceRevisionLocked();
    }
}

void AudioEngine::setTrackM5KeysRole(std::int32_t trackIndex, dsp::M5KeysRole role) noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks))
        return;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const auto value = static_cast<std::uint8_t>(role);
    auto &current = trackM5KeysRole_[static_cast<std::size_t>(trackIndex)];
    const bool effective = trackRole_[static_cast<std::size_t>(trackIndex)].load() ==
                           static_cast<std::uint8_t>(dsp::TrackRole::Keys);
    if (current.load() != value && effective) {
        stopActiveM5Locked(lock);
        bumpM5SourceRevisionLocked();
    }
    current.store(value, std::memory_order_relaxed);
}

#ifdef AUDIO_ENGINE_HOST_TEST
bool AudioEngine::applyStylePreset(std::span<const float> dynamic, std::span<const float> unmask,
                                   std::span<const float> reverb, bool dynamicEnabled,
                                   bool unmaskEnabled, std::int32_t mode,
                                   bool reverbEnabled) noexcept {
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    auto candidate = currentStyleSnapshot_;
    if (!dsp::stageStylePreset(candidate, dynamic, unmask, reverb, dynamicEnabled, unmaskEnabled,
                               mode, reverbEnabled))
        return false;
    const auto transition = beginM5TransitionLocked(lock, true, M5RestartPolicy::PlaybackOnly);
    currentStyleSnapshot_ = candidate;
    styleSnapshot_.publish(currentStyleSnapshot_);
    bumpM5SettingsRevisionLocked();
    finishM5TransitionLocked(lock, transition);
    return true;
}

void AudioEngine::setStyleIntensity(float intensity) noexcept {
    const float clamped = std::isfinite(intensity) ? std::clamp(intensity, 0.0F, 2.0F) : 1.0F;
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const bool changed = styleIntensity_.load() != clamped;
    const auto transition = beginM5TransitionLocked(lock, changed, M5RestartPolicy::PlaybackOnly);
    styleIntensity_.store(clamped, std::memory_order_relaxed);
    if (changed) {
        currentStyleSnapshot_.styleIntensity = clamped;
        styleSnapshot_.publish(currentStyleSnapshot_);
        bumpM5SettingsRevisionLocked();
    }
    finishM5TransitionLocked(lock, transition);
}

void AudioEngine::setStyleBypass(bool bypass) noexcept {
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const bool changed = styleBypass_.load() != bypass;
    const auto transition = beginM5TransitionLocked(lock, changed, M5RestartPolicy::PlaybackOnly);
    styleBypass_.store(bypass, std::memory_order_relaxed);
    if (changed) {
        currentStyleSnapshot_.styleBypass = bypass;
        styleSnapshot_.publish(currentStyleSnapshot_);
        bumpM5SettingsRevisionLocked();
    }
    finishM5TransitionLocked(lock, transition);
}
#endif

float AudioEngine::styleIntensity() const noexcept {
    return styleIntensity_.load(std::memory_order_relaxed);
}

bool AudioEngine::styleBypass() const noexcept {
    return styleBypass_.load(std::memory_order_relaxed);
}

void AudioEngine::applyStyleToMixdown(std::span<dsp::MixdownTrackSpec> tracks,
                                      dsp::SmartReverbParams &reverb) const noexcept {
    exportStyle().apply(tracks, reverb);
}

AudioEngine::ExportStyle AudioEngine::exportStyle() const noexcept {
    const std::lock_guard lock(controlMutex_);
    return {currentStyleSnapshot_, styleIntensity(), styleBypass(),
            m5ProjectContext_.settingsRevision};
}

dsp::m5::M5MetadataAllocator<char> AudioEngine::m5ExportAllocator() {
    return {productionM5MemoryLedger(), dsp::m5::M5RenderBudget::kAggregate};
}

std::optional<dsp::M5ExportSnapshot> AudioEngine::captureM5ExportSnapshot(bool *requested) {
    using namespace dsp::m5;
    const std::lock_guard preparation(m5OperationMutex_);
    const std::lock_guard streamOperation(streamOperationMutex_);
    const std::lock_guard lock(controlMutex_);
    if (requested)
        *requested = m5RequestedConfig_.enabled;
    if (!m5RequestedConfig_.enabled || !currentM5PreparationIsFreshLocked())
        return std::nullopt;
    const auto *published = m5Coordinator_.requestedBundle();
    const auto *resources = m5Coordinator_.readyResources();
    if (!published || !resources) {
        published = m5Coordinator_.activeBundle();
        resources = m5Coordinator_.activeResources();
    }
    if (!published || !resources || published->identity != m5CurrentPreparation_->identity ||
        published->generation != m5CurrentPreparation_->generation ||
        !resources->matches(published->identity) ||
        resources->completedMask() != resources->requiredStreams())
        return std::nullopt;

    auto config = m5RequestedConfig_;
    config.projectSample = published->identity.startSample;
    const auto *pcm = resources->pcmResource();
    const auto *modulation = resources->timelineResource(M5RenderStream::Modulation);
    const auto *harmonic = resources->timelineResource(M5RenderStream::Harmonic);
    const auto *wet = resources->wetResource();
    const std::uint32_t required = M5PcmStream |
                                   (config.requireModulation ? M5ModulationStream : 0U) |
                                   (config.requireHarmonic ? M5HarmonicStream : 0U) |
                                   (config.keysTailEnabled ? M5KeysWetStream : 0U);
    const auto current = [published](const auto *resource) {
        return resource && resource->residentGeneration() == published->generation;
    };
    if (resources->requiredStreams() != required || !current(pcm) ||
        (config.requireModulation && !current(modulation)) ||
        (config.requireHarmonic && !current(harmonic)) || (config.keysTailEnabled && !current(wet)))
        return std::nullopt;
    config.requireTunedKeys = m5CurrentPreparation_->tuneKeys;
    config.tunedBass = {};
    config.tunedKeys = {};
    config.keysTail = {};
    config.modulationRevision = published->identity.modulation;
    config.harmonicRevision = published->identity.harmonic;
    config.modulation = nullptr;
    config.harmonic = nullptr;
    dsp::M5ExportSnapshot snapshot;
    const auto voiceDecisions = resources->sharedVoiceDecisions();
    if (!bindM5VoicePolicyLocked(config, published->identity, voiceDecisions.get()))
        return std::nullopt;
    if (config.voiceDecisionTimeline) {
        snapshot.voiceDecisions = voiceDecisions;
        config.voiceDecisionTimeline = nullptr;
    }

    snapshot.config = config;
    snapshot.bass = pcm->pinStore();
    snapshot.tunedKeys = config.requireTunedKeys;
    if (config.keysTailEnabled)
        snapshot.keysWet = wet->pinStore();
    if (config.requireModulation)
        snapshot.modulation = modulation->pinStore();
    if (config.requireHarmonic)
        snapshot.harmonic = harmonic->pinStore();
    snapshot.identity = published->identity;
    snapshot.configurationIdentity = m5ProjectContext_.settingsRevision;
    snapshot.generation = published->generation;
    snapshot.startSample = resources->startSample();
    snapshot.endSample = resources->endSample();
    snapshot.valid = true;
    return snapshot;
}

void AudioEngine::ExportStyle::apply(std::span<dsp::MixdownTrackSpec> tracks,
                                     dsp::SmartReverbParams &reverb) const noexcept {
    const auto &style = snapshot;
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
    return isTransportActive() ? out : decltype(out){};
}

std::array<float, dsp::SidechainUnmasker::kMaxBands>
AudioEngine::styleUnmaskReductions() const noexcept {
    std::array<float, dsp::SidechainUnmasker::kMaxBands> out{};
    for (std::size_t i = 0; i < dsp::SidechainUnmasker::kMaxBands; ++i) {
        out[i] = styleUnmaskReductionDb_[i].load(std::memory_order_relaxed);
    }
    return isTransportActive() ? out : decltype(out){};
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
    return isTransportActive() ? out : decltype(out){};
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
           trackTelemetryGeneration(trackIndex) == trackId && isTransportActive();
}

bool AudioEngine::readKeysReductionFrame(dsp::ReductionFrame &frame) const noexcept {
    return reductionPublication_.read(dsp::ReductionPublication::kKeysBusSlot, 0, frame) &&
           isTransportActive();
}

std::uint64_t AudioEngine::trackTelemetryGeneration(std::int32_t trackIndex) const noexcept {
    if (trackIndex < 0 || trackIndex >= static_cast<std::int32_t>(dsp::kMaxTracks))
        return 0;
    return trackGeneration_[static_cast<std::size_t>(trackIndex)].load(std::memory_order_acquire);
}

std::size_t AudioEngine::readSpectrumSamples(float *dest, std::size_t max,
                                             std::int64_t *stamp) noexcept {
    if (dest == nullptr || max < kMaxCallbackFrames * 2)
        return 0;
    const std::lock_guard lock(spectrumReaderMutex_);
    (void)spectrumBuffer_.acquire();
    const auto &frame = spectrumBuffer_.readable();
    if (!isCurrentSpectrumFrame(frame))
        return 0;
    std::copy(frame.pcm.begin(), frame.pcm.end(), dest);
    if (!isCurrentSpectrumFrame(frame))
        return 0;
    if (stamp != nullptr)
        *stamp = frame.stamp;
    return frame.pcm.size();
}

bool AudioEngine::isCurrentSpectrumFrame(const SpectrumFrame &frame) const noexcept {
    const auto position = playheadFrames();
    return frame.track >= 0 && position >= frame.stamp &&
           position - frame.stamp <= frame.sampleRate / 5 &&
           frame.generation == trackTelemetryGeneration(frame.track) &&
           frame.epoch == spectrumSelection_.load(std::memory_order_acquire) && isTransportActive();
}

void AudioEngine::setSpectrumTrackIndex(std::int32_t trackIndex) noexcept {
    const auto selection =
        trackIndex >= 0 && trackIndex < static_cast<std::int32_t>(dsp::kMaxTracks)
            ? static_cast<std::uint64_t>(trackIndex + 1)
            : 0;
    auto previous = spectrumSelection_.load();
    while ((previous & kSpectrumTrackMask) != selection &&
           !spectrumSelection_.compare_exchange_weak(
               previous, ((previous | kSpectrumTrackMask) + 1) | selection)) {
    }
}

void AudioEngine::setAnalysisTrackIndex(std::int32_t trackIndex) noexcept {
    setSpectrumTrackIndex(trackIndex);
}

std::int64_t AudioEngine::spectrumFrameStamp() noexcept {
    const std::lock_guard lock(spectrumReaderMutex_);
    (void)spectrumBuffer_.acquire();
    const auto &frame = spectrumBuffer_.readable();
    return isCurrentSpectrumFrame(frame) ? frame.stamp : 0;
}

std::uint64_t AudioEngine::spectrumDropCount() const noexcept {
    return spectrumDroppedBlocks_.load(std::memory_order_relaxed);
}

void AudioEngine::requestSpectrumReset() noexcept {
    spectrumSelection_.fetch_add(kSpectrumTrackMask + 1, std::memory_order_acq_rel);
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
    const auto value = unmaskReductionDb_.load(std::memory_order_relaxed);
    return isTransportActive() ? value : 0.0F;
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
        const auto owner = trackPeakOwner_[track].load(std::memory_order_acquire);
        const auto peak = trackPeak_[track].load(std::memory_order_relaxed);
        if (owner == trackGeneration_[track].load(std::memory_order_acquire))
            peaks[track] = peak;
    }
    return isTransportActive() ? peaks : decltype(peaks){};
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

oboe::Result AudioEngine::openInputStream(std::int32_t deviceId, std::int32_t captureProfile,
                                          std::shared_ptr<oboe::AudioStream> &stream) {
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

    inputCallback_ = std::make_shared<StreamCallback>();
    oboe::AudioStreamBuilder builder;
    // Common: float callback, but let Oboe open the USB device's NATIVE PCM format
    // and convert to float. A real stereo pair is required: Mono In 1/2 are selected
    // from that pair in software, so a mono/downmixed HAL cannot provide isolation.
    builder.setDirection(oboe::Direction::Input)
        ->setFormat(oboe::AudioFormat::Float)
        ->setFormatConversionAllowed(true)
        ->setSampleRate(kDefaultOutputSampleRate)
        ->setChannelConversionAllowed(false)
        ->setDeviceId(deviceId)
        ->setInputPreset(inputPreset)
        ->setDataCallback(inputCallback_)
        ->setErrorCallback(inputCallback_);

    if (captureProfile == 2) {
        // OpenSL ES has no channel-mask API. Kept only for A/B diagnostics.
        builder.setAudioApi(oboe::AudioApi::OpenSLES)
            ->setSharingMode(oboe::SharingMode::Shared)
            ->setPerformanceMode(oboe::PerformanceMode::None)
            ->setChannelCount(2);
        return builder.openStream(stream);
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
    return builder.openStream(stream);
}

oboe::Result AudioEngine::openOutputStream(std::int32_t sampleRate,
                                           std::shared_ptr<oboe::AudioStream> &stream) {
    outputCallback_ = std::make_shared<StreamCallback>();
    oboe::AudioStreamBuilder builder;
    builder.setDirection(oboe::Direction::Output)
        ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
        ->setFormat(oboe::AudioFormat::Float)
        // The realtime callback only produces float samples. If the device path cannot
        // provide float natively, let Oboe convert (e.g. I16) in its own flowgraph
        // instead of failing to open - or worse, handing the callback a foreign format.
        ->setFormatConversionAllowed(true)
        ->setChannelCount(2)
        ->setDeviceId(outputDeviceId_)
        ->setSampleRate(sampleRate)
        ->setDataCallback(outputCallback_)
        ->setErrorCallback(outputCallback_);
    return builder.openStream(stream);
}

void AudioEngine::closeInputStream(ControlLock &lock) noexcept {
    auto stream = std::move(inputStream_);
    auto callback = std::move(inputCallback_);
    if (callback)
        callback->revoke();
    if (stream) {
        captureStream_.store(nullptr);
        lock.unlock();
        const auto stop = stream->requestStop();
        const auto close = stream->close();
        if (callback)
            callback->drain();
        // Oboe delivers errors on a separate thread. Finish any publication that
        // already recognized this input before reusing the take's atomics.
        while (captureErrorReaders_.load() != 0)
            std::this_thread::yield();
        stream.reset();
        lock.lock();
        if (workerMode_ == WorkerMode::Recording &&
            (stop == oboe::Result::ErrorDisconnected || close != oboe::Result::OK)) {
            failRecording(RecordingFailure::InputStream);
        }
        invalidateAlignment();
    }
}

void AudioEngine::closeOutputStream(ControlLock &lock) noexcept {
    auto stream = std::move(outputStream_);
    auto callback = std::move(outputCallback_);
    if (callback)
        callback->revoke();
    if (stream) {
        auto identity = reinterpret_cast<std::uintptr_t>(stream.get());
        outputIdentity_.compare_exchange_strong(identity, 0);
        reductionPublication_.invalidate();
        requestSpectrumReset();
        lock.unlock();
        static_cast<void>(stream->requestStop());
        static_cast<void>(stream->close());
        if (callback)
            callback->drain(true);
        stream.reset();
        lock.lock();
        masterPeakLeft_.store(0.0F, std::memory_order_relaxed);
        masterPeakRight_.store(0.0F, std::memory_order_relaxed);
        masterGainReductionDb_.store(0.0F, std::memory_order_relaxed);
        unmaskReductionDb_.store(0.0F, std::memory_order_relaxed);
        for (auto &value : styleDynamicReductionDb_)
            value.store(0.0F, std::memory_order_relaxed);
        for (auto &value : styleUnmaskReductionDb_)
            value.store(0.0F, std::memory_order_relaxed);
        for (auto &value : trackPeak_)
            value.store(0.0F, std::memory_order_relaxed);
        invalidateAlignment();
        const auto seek = pendingSeekFrame_.exchange(-1);
        if (seek >= 0) {
            playheadFrames_.store(seek, std::memory_order_relaxed);
        }
    }
}

oboe::DataCallbackResult AudioEngine::onAudioReady(oboe::AudioStream *stream, void *audioData,
                                                   int32_t numFrames) {
    if (stream == nullptr || audioData == nullptr || numFrames <= 0) {
        return oboe::DataCallbackResult::Continue;
    }

    if (stream->getDirection() == oboe::Direction::Input) {
        if (stream != captureStream_.load(std::memory_order_acquire)) {
            return oboe::DataCallbackResult::Continue;
        }
        const auto blockFrame = inputCallbackFrames_.advance(numFrames);
        if (!recordingActive_.load(std::memory_order_acquire)) {
            return oboe::DataCallbackResult::Continue;
        }
        if (stream->getFormat() != oboe::AudioFormat::Float || stream->getChannelCount() != 2) {
            lostCaptureFrames_.fetch_add(numFrames, std::memory_order_relaxed);
            failRecording(RecordingFailure::InputStream);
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
            const auto generation = clockGeneration_.load(std::memory_order_acquire);
            const std::size_t written = captureBuffer_.write(callbackScratch_.data(), sampleCount);
            acceptedCaptureFrames_.fetch_add(
                static_cast<std::int64_t>(written / recordingChannels_), std::memory_order_relaxed);
            if (written >= recordingChannels_ &&
                firstCaptureFrame_.load(std::memory_order_relaxed) < 0) {
                firstCaptureProjectFrame_.store(recordingFromStop_ ? recordStartFrame_
                                                                   : playheadFrames(),
                                                std::memory_order_relaxed);
                firstCaptureGeneration_.store(generation, std::memory_order_relaxed);
                firstCaptureFrame_.store(blockFrame + static_cast<std::int64_t>(offset),
                                         std::memory_order_release);
            }
            if (written < sampleCount) {
                captureOverrunCount_.fetch_add(1, std::memory_order_relaxed);
                lostCaptureFrames_.fetch_add(
                    static_cast<std::int64_t>(totalFrames - offset - written / recordingChannels_),
                    std::memory_order_relaxed);
                failRecording(RecordingFailure::CaptureOverflow);
                break;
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
                    failRecording(RecordingFailure::ChannelDuplication);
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
    if (outputIdentity_.load(std::memory_order_acquire) !=
        reinterpret_cast<std::uintptr_t>(stream)) {
        std::fill_n(static_cast<float *>(audioData), static_cast<std::size_t>(numFrames) * 2, 0.0F);
        return oboe::DataCallbackResult::Stop;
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
    const auto outputFrame = outputCallbackFrames_.advance(numFrames);
    const std::uint64_t telemetryEpoch = reductionPublication_.epoch();
    const bool transportActive = isPlaying_.load(std::memory_order_acquire);
    const auto spectrumEpoch = spectrumSelection_.load(std::memory_order_acquire);
    std::array<std::uint64_t, dsp::kMaxTracks> blockOwners{};
    std::array<float, dsp::kMaxTracks> peaks{};
    const auto generation = clockGeneration_.load(std::memory_order_acquire);
    const auto seek = transportActive ? pendingSeekFrame_.exchange(-1) : -1;
    std::int64_t currentPlayhead =
        transportActive ? playheadFrames_.load(std::memory_order_relaxed) : 0;
    if (seek >= 0) {
        currentPlayhead = seek;
        playheadFrames_.store(seek, std::memory_order_relaxed);
        metronome_.reset();
        spectrumFramesFilled_ = 0;
    }
    if (transportActive && outputAnchorGeneration_.load() != generation) {
        outputAnchorSequence_.fetch_add(1);
        outputAnchorFrame_.store(outputFrame);
        outputAnchorProjectFrame_.store(currentPlayhead);
        outputAnchorGeneration_.store(generation);
        outputAnchorSequence_.fetch_add(1);
    }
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
        // Seek coherence: a consumed seek establishes its own DSP reset; an independent
        // FX reset request is consumed separately and never lost to short-circuiting.
        const bool independentFxReset =
            fxResetRequested_.exchange(false, std::memory_order_acq_rel);
        if (seek >= 0 || independentFxReset) {
            masterLimiter_.reset();
            // Spec 009: no reverb tail survives a stop/rewind/seek/project switch.
            signalPath_.reset();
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
        std::array<dsp::SignalPathTrack, dsp::kMaxTracks> spTracks{};

        std::size_t offset = 0;
        const auto selectedAnalysisTrack =
            static_cast<std::int32_t>(spectrumEpoch & kSpectrumTrackMask) - 1;
        for (std::size_t track = 0; track < dsp::kMaxTracks; ++track)
            blockOwners[track] = trackGeneration_[track].load(std::memory_order_acquire);
        signalPath_.setTapBuffer(
            selectedAnalysisTrack >= 0 ? analysisTrackBuffer_.data() : nullptr,
            static_cast<std::size_t>(selectedAnalysisTrack >= 0 ? selectedAnalysisTrack : -1));

        // The audio thread announces that it reads the clip payloads. The counter and the
        // payload pointers use seq_cst, so the control thread either sees a running callback
        // (and keeps the retired payload alive) or the callback sees the cleared slot pointer
        // (and never touches the freed payload).
        audioReaders_.fetch_add(1, std::memory_order_seq_cst);
        const auto styleSnapshot = styleSnapshot_.load();
        // Render only the representable project prefix. The rest of the
        // device buffer is already silent and must not advance the graph.
        const auto projectFrames = static_cast<std::size_t>(std::min<std::int64_t>(
            numFrames, std::numeric_limits<std::int64_t>::max() - currentPlayhead));
        while (offset < projectFrames) {
            const std::size_t chunkFrames = std::min(kMaxCallbackFrames, projectFrames - offset);
            float *chunkOutput = output + offset * 2;
            const std::int64_t blockEnd = currentPlayhead + static_cast<std::int64_t>(chunkFrames);
            std::size_t activeTracks = 0;
            std::uint64_t tappedGeneration = 0;
            const bool renderVocalProfiles = signalPath_.m5RendersVocalProfiles();

            for (std::size_t track = 0; track < dsp::kMaxTracks; ++track) {
                if (recording && static_cast<std::int32_t>(track) == recordingTrack) {
                    continue;
                }
                const auto generation = blockOwners[track];
                auto &slots = trackClips_[track];
                bool hasOverlap = false;
                bool hasClip = false;
                auto &scratch = trackScratch_[track];

                // Every clip of the track is summed into the same stereo scratch buffer.
                for (auto &slot : slots) {
                    (void)slot.descriptor.acquire();
                    const auto [payload, clipStart, trim, clipLength] = slot.descriptor.readable();
                    if (payload == nullptr || clipLength <= 0) {
                        continue;
                    }
                    hasClip = true;
                    if (clipStart >= blockEnd) {
                        continue;
                    }
                    const auto clipEnd = clipStart + std::min(clipLength, blockEnd - clipStart);
                    if (clipEnd <= currentPlayhead) {
                        continue;
                    }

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
                    if (!hasOverlap) {
                        std::fill_n(scratch.data(), chunkFrames * 2, 0.0F);
                        hasOverlap = true;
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

                const auto role =
                    static_cast<dsp::TrackRole>(trackRole_[track].load(std::memory_order_relaxed));
                if (!hasOverlap) {
                    const bool renderVocalGap =
                        renderVocalProfiles && role == dsp::TrackRole::Vocal;
                    if (!hasClip || (!eqParams[track].enabled && !renderVocalGap))
                        continue;
                    // Match Export's padded track for inserts that render through clip gaps.
                    std::fill_n(scratch.data(), chunkFrames * 2, 0.0F);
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
                if (hasOverlap && audible && params.gain > 0.0F) {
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
                // can be absent from this block's span. Normalise solo into mute so
                // SignalPath still silences every other track then.
                params.muted = !audible;
                params.solo = false;

                // Spec 014: hand the track to SignalPath (EQ, role, reverb send). The
                // scratch buffer is always stereo-interleaved.
                views[activeTracks] = dsp::TrackBufferView{scratch.data(), 2, chunkFrames};
                mixParams[activeTracks] = params;
                auto &spt = spTracks[activeTracks];
                spt.trackIndex = track;
                spt.trackId = generation;
                if (selectedAnalysisTrack == static_cast<std::int32_t>(track))
                    tappedGeneration = generation;
                spt.data = scratch.data();
                spt.channels = 2;
                spt.numFrames = chunkFrames;
                spt.sourceTrackIndex = static_cast<std::int32_t>(track);
                spt.mix = params;
                spt.eq = eqParams[track];
                spt.eqActive = spt.eq.enabled;
                spt.role = role;
                spt.m5KeysRole = static_cast<dsp::M5KeysRole>(
                    trackM5KeysRole_[track].load(std::memory_order_relaxed));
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
            signalPath_.setM5ProjectSample(currentPlayhead);
            signalPath_.process(
                std::span<const dsp::SignalPathTrack>(spTracks.data(), activeTracks), chunkOutput,
                chunkFrames, masterGain, limiterParams, smartReverbParams,
                styleSnapshot.styleIntensity, styleSnapshot.styleBypass);
            if (signalPath_.m5Applied())
                m5LastBlock_.store(static_cast<int>(signalPath_.m5Status()),
                                   std::memory_order_relaxed);

            // Spec 014 T4: publish the selected track's post-EQ signal for spectrum analysis.
            if (transportActive && selectedAnalysisTrack >= 0 &&
                signalPath_.tappedFrames() == chunkFrames) {
                auto &pending = spectrumBuffer_.writable();
                if (pending.epoch != spectrumEpoch || pending.track != selectedAnalysisTrack ||
                    pending.generation != tappedGeneration || spectrumNextFrame_ != currentPlayhead)
                    spectrumFramesFilled_ = 0;

                std::size_t consumed = 0;
                while (consumed < chunkFrames) {
                    auto &frame = spectrumBuffer_.writable();
                    frame.epoch = spectrumEpoch;
                    frame.track = selectedAnalysisTrack;
                    frame.generation = tappedGeneration;
                    frame.sampleRate = referenceOutputRate_.load(std::memory_order_relaxed);
                    const auto count = std::min(kMaxCallbackFrames - spectrumFramesFilled_,
                                                chunkFrames - consumed);
                    std::copy_n(analysisTrackBuffer_.data() + consumed * 2, count * 2,
                                frame.pcm.data() + spectrumFramesFilled_ * 2);
                    consumed += count;
                    spectrumFramesFilled_ += count;
                    if (spectrumFramesFilled_ == kMaxCallbackFrames) {
                        frame.stamp =
                            currentPlayhead + std::min(static_cast<std::int64_t>(consumed),
                                                       blockEnd - currentPlayhead);
                        if (spectrumBuffer_.publish())
                            spectrumDroppedBlocks_.fetch_add(1, std::memory_order_relaxed);
                        spectrumPublishedBlocks_.fetch_add(1, std::memory_order_relaxed);
                        spectrumFramesFilled_ = 0;
                    }
                }
                spectrumNextFrame_ = blockEnd;
            } else {
                spectrumFramesFilled_ = 0;
            }

            // Spec 008: GR published later.

            // 3. Sample-accurate metronome click, generated on the exact transport frames.
            metronome_.mixIntoStereo(chunkOutput, chunkFrames, currentPlayhead);

            // 3a. Hard safety before the DAC: the summed mix (tracks + click + master gain)
            // can exceed the nominal float range and Oboe/HAL clips it hard into crackle.
            for (std::size_t sample = 0; sample < chunkFrames * 2; ++sample) {
                chunkOutput[sample] = std::clamp(chunkOutput[sample], -1.0F, 1.0F);
            }

            currentPlayhead = blockEnd;
            offset += chunkFrames;
        }
    }

    // Spec 013: reference tone generator (lock-free, no allocs).
    if (const auto *command = refToneCommand_.acquire()) {
        activeRefTone_ = *command;
        refToneFramesRemaining_ = command->frames;
        refTonePhase_ = 0.0F;
    }
    const std::int32_t remaining = refToneFramesRemaining_;
    if (remaining > 0) {
        const float freq = activeRefTone_.frequency;
        const std::int32_t srVal = referenceOutputRate_.load(std::memory_order_relaxed);
        const std::int32_t sampleRate = srVal > 0 ? srVal : kDefaultOutputSampleRate;
        const std::int32_t total = activeRefTone_.frames;
        const std::int32_t done = total - remaining;
        // use actual sample rate
        const float sr = static_cast<float>(sampleRate);
        const float fade = (sr * 0.010F > 0.0F) ? (sr * 0.010F) : 480.0F;
        const float phaseInc = (freq * 6.2831853F) / sr;
        const auto toneFrames = std::min(totalFrames, static_cast<std::size_t>(remaining));
        for (std::size_t i = 0; i < toneFrames; ++i) {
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
        refToneFramesRemaining_ -= static_cast<std::int32_t>(toneFrames);
    }

    // 4. Advance the transport clock once per callback.
    if (transportActive) {
        playheadFrames_.store(currentPlayhead, std::memory_order_relaxed);
    }

    // Spec 008: publish the limiter gain reduction of the last block (<= 0 dB; 0 dB
    // when the limiter is off or nothing was limited).
#ifdef AUDIO_ENGINE_HOST_TEST
    if (test::beforeOutputTelemetry)
        test::beforeOutputTelemetry();
#endif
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
            const auto owner = blockOwners[track];
            if (trackGeneration_[track].load(std::memory_order_acquire) == owner) {
                trackPeak_[track].store(peaks[track], std::memory_order_relaxed);
                trackPeakOwner_[track].store(owner, std::memory_order_release);
                reductionPublication_.publish(telemetryEpoch,
                                              signalPath_.trackReductionFrame(track, owner));
            }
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

void AudioEngine::onErrorBeforeClose(oboe::AudioStream *stream, oboe::Result error) {
    static_cast<void>(error);
    if (stream == nullptr || stream->getDirection() != oboe::Direction::Input)
        return;
    captureErrorReaders_.fetch_add(1);
    if (stream == captureStream_.load()) {
        inputStreamError_.store(true, std::memory_order_release);
        failRecording(RecordingFailure::InputStream);
    }
    captureErrorReaders_.fetch_sub(1);
}

void AudioEngine::onErrorAfterClose(oboe::AudioStream *stream, oboe::Result error) {
    if (stream == nullptr)
        return;
    if (stream->getDirection() == oboe::Direction::Output) {
        auto identity = reinterpret_cast<std::uintptr_t>(stream);
        if (outputIdentity_.compare_exchange_strong(identity, kFailedOutput))
            outputStreamErrorCode_.store(static_cast<int>(error), std::memory_order_release);
    } else {
        invalidateAlignment();
    }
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

std::string AudioEngine::outputStreamDiagnostics() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    const auto error = outputStreamErrorCode_.load(std::memory_order_acquire);
    if (error != 0 && hasOutputStreamError()) {
        return outputStreamDiagnostics_ + " · error=" + std::to_string(error);
    }
    return outputStreamDiagnostics_;
}

std::string AudioEngine::recordingError() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    const char *reason = "";
    switch (recordingFailure_.load(std::memory_order_acquire)) {
    case RecordingFailure::None:
        break;
    case RecordingFailure::ChannelDuplication:
        reason = "Recording blocked: Android HAL delivers identical L/R samples";
        break;
    case RecordingFailure::CaptureOverflow:
        reason = "Recording failed: capture buffer overflow lost audio frames";
        break;
    case RecordingFailure::InputStream:
        reason = "Recording failed: input disconnected or encountered a stream error";
        break;
    case RecordingFailure::Start:
        reason = "Recording failed: could not start audio stream";
        break;
    case RecordingFailure::Open:
        reason = "Recording failed: could not open a new WAV";
        break;
    case RecordingFailure::Write:
        reason = "Recording failed: could not write WAV audio";
        break;
    case RecordingFailure::Close:
        reason = "Recording failed: could not finalize WAV";
        break;
    case RecordingFailure::Empty:
        reason = "Recording failed: no audio was captured";
        break;
    case RecordingFailure::Incomplete:
        reason = "Recording failed: not all captured frames were written";
        break;
    }
    if (*reason == '\0')
        return recordingError_;
    if (recordingCleanupError_)
        return std::string(reason) +
               "; could not remove failed WAV: " + recordingCleanupError_.message();
    return reason;
}

std::uint64_t AudioEngine::captureOverrunCount() const noexcept {
    return captureOverrunCount_.load(std::memory_order_relaxed);
}

std::int32_t AudioEngine::outputXRunCount() const {
    const std::lock_guard lock(controlMutex_);
    if (!hasLiveOutput())
        return -1;
    const auto count = outputStream_->getXRunCount();
    return count && hasLiveOutput() ? count.value() : -1;
}

bool AudioEngine::isRecordingActive() const noexcept {
    return recordingActive_.load(std::memory_order_acquire);
}

bool AudioEngine::isPlaybackActive() const noexcept {
    return playbackActive_.load(std::memory_order_acquire) && hasLiveOutput();
}

void AudioEngine::invalidateAlignment() noexcept {
    clockGeneration_.fetch_add(1, std::memory_order_acq_rel);
}

void AudioEngine::refreshAlignmentLocked() {
    alignedGeneration_.store(0, std::memory_order_release);
    const auto generation = clockGeneration_.load(std::memory_order_acquire);
    const auto frame = firstCaptureFrame_.load(std::memory_order_acquire);
    if (!inputStream_ || !outputStream_ || inputStreamError_.load(std::memory_order_acquire) ||
        hasOutputStreamError()) {
        return;
    }
    if (inputClockDeviceId_ != inputStream_->getDeviceId() ||
        outputClockDeviceId_ != outputStream_->getDeviceId()) {
        inputClockDeviceId_ = inputStream_->getDeviceId();
        outputClockDeviceId_ = outputStream_->getDeviceId();
        invalidateAlignment();
        return;
    }
    if (frame < 0 || firstCaptureGeneration_.load(std::memory_order_relaxed) != generation ||
        inputStream_->getSampleRate() != kDefaultOutputSampleRate ||
        outputStream_->getSampleRate() != kDefaultOutputSampleRate) {
        return;
    }
    const auto seq = outputAnchorSequence_.load();
    const dsp::PlaybackAnchor playback{outputAnchorFrame_.load(), outputAnchorProjectFrame_.load(),
                                       outputAnchorGeneration_.load()};
    if ((seq & 1U) != 0 || outputAnchorSequence_.load() != seq ||
        playback.generation != generation) {
        return;
    }

    const auto in = inputStream_->getTimestamp(CLOCK_MONOTONIC);
    const auto out = outputStream_->getTimestamp(CLOCK_MONOTONIC);
    timespec now{};
    if (!in || !out || clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return;
    }
    const auto nowNanos = static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
    const dsp::StreamTimestamp input{in.value().position, in.value().timestamp,
                                     inputStream_->getSampleRate()};
    const dsp::StreamTimestamp output{out.value().position, out.value().timestamp,
                                      outputStream_->getSampleRate()};
    const dsp::CaptureAnchor capture{frame, firstCaptureProjectFrame_.load(), generation};

    if (timestampGeneration_ != generation) {
        previousInputTimestamp_.reset();
        previousOutputTimestamp_.reset();
        takeAutoOffset_.reset();
        timestampGeneration_ = generation;
        clockDiscontinuous_ = false;
    }
    if (clockDiscontinuous_ || !dsp::timestampFresh(input, nowNanos) ||
        !dsp::timestampFresh(output, nowNanos)) {
        return;
    }
    // A backend may insert/drop frames, or expose a counter in a different
    // origin than its callbacks. Never use such a counter as our stream anchor.
    const auto inputAppFrame = inputStream_->getFramesRead();
    const auto outputAppFrame = outputStream_->getFramesWritten();
    if (inputAppFrame < 0 || outputAppFrame < 0 || !inputCallbackFrames_.matches(inputAppFrame) ||
        !outputCallbackFrames_.matches(outputAppFrame) ||
        std::abs(static_cast<double>(input.frame - inputAppFrame)) > input.rate / 2.0 ||
        std::abs(static_cast<double>(output.frame - outputAppFrame)) > output.rate / 2.0) {
        return;
    }
    if (!dsp::timestampContinuous(previousInputTimestamp_, input) ||
        !dsp::timestampContinuous(previousOutputTimestamp_, output)) {
        clockDiscontinuous_ = true;
        return;
    }
    previousInputTimestamp_ = input;
    previousOutputTimestamp_ = output;
    // Fix the offset using the earliest usable pair. A later poll must not
    // extrapolate a slightly different hardware clock over the entire take.
    if (!takeAutoOffset_ &&
        std::abs(static_cast<double>(frame - input.frame)) <= input.rate / 2.0) {
        takeAutoOffset_ = dsp::captureOffset(capture, playback, input, output,
                                             kDefaultOutputSampleRate, nowNanos);
    }
    if (takeAutoOffset_ && clockGeneration_.load(std::memory_order_acquire) == generation) {
        autoLatencyOffsetFrames_.store(*takeAutoOffset_, std::memory_order_relaxed);
        alignedGeneration_.store(generation, std::memory_order_release);
    }
}

double AudioEngine::estimatedLatencyMs() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    refreshAlignmentLocked();
    return static_cast<double>(totalLatencyOffsetFrames()) * 1000.0 / kDefaultOutputSampleRate;
}

void AudioEngine::setManualLatencyOffsetMs(float offsetMs) noexcept {
    manualLatencyOffsetMs_.store(std::isfinite(offsetMs) ? std::clamp(offsetMs, -50.0F, 100.0F)
                                                         : 0.0F,
                                 std::memory_order_relaxed);
}

void AudioEngine::setAutoLatencyEnabled(bool enabled) noexcept {
    autoLatencyEnabled_.store(enabled, std::memory_order_relaxed);
}

bool AudioEngine::isAutoLatencyEnabled() const noexcept {
    return autoLatencyEnabled_.load(std::memory_order_relaxed);
}

std::int64_t AudioEngine::autoLatencyOffsetFrames() const noexcept {
    return autoLatencyAvailable() ? autoLatencyOffsetFrames_.load(std::memory_order_relaxed) : 0;
}

bool AudioEngine::autoLatencyAvailable() const noexcept {
    return alignedGeneration_.load(std::memory_order_acquire) ==
               clockGeneration_.load(std::memory_order_acquire) &&
           !hasOutputStreamError();
}

std::int64_t AudioEngine::totalLatencyOffsetFrames() const noexcept {
    const dsp::LatencyState state{autoLatencyOffsetFrames(), autoLatencyAvailable(),
                                  isAutoLatencyEnabled(), manualLatencyOffsetMs_.load(),
                                  kDefaultOutputSampleRate};
    return state.totalOffsetFrames();
}

std::int64_t
AudioEngine::computeClipStartFrame(std::int64_t engineFrameAtRecordStart) const noexcept {
    return dsp::placeCapture(engineFrameAtRecordStart, totalLatencyOffsetFrames(), 0);
}

std::int64_t AudioEngine::recordingClipStartFrameLocked() const noexcept {
    const auto frame = firstCaptureFrame_.load(std::memory_order_acquire);
    return computeClipStartFrame(frame < 0 ? recordStartFrame_ : firstCaptureProjectFrame_.load());
}

std::int64_t AudioEngine::recordingClipStartFrame() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    return workerMode_ == WorkerMode::Recording ? recordingClipStartFrameLocked()
                                                : finishedClipStartFrame_;
}

std::array<std::int32_t, 3> AudioEngine::calibrationRoute() {
    std::lock_guard<std::mutex> lock(controlMutex_);
    if (!inputStream_ || !hasLiveOutput() || inputStreamError_.load()) {
        return {};
    }
    return {inputStream_->getDeviceId(), outputStream_->getDeviceId(),
            inputStream_->getSampleRate()};
}

void AudioEngine::setMetronomeEnabled(bool enabled) noexcept { metronome_.setEnabled(enabled); }

bool AudioEngine::isMetronomeEnabled() const noexcept { return metronome_.isEnabled(); }

void AudioEngine::setBpm(double bpm) {
    const double safeBpm =
        std::isfinite(bpm) ? std::clamp(bpm, dsp::kMinBpm, dsp::kMaxBpm) : dsp::kDefaultBpm;
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (metronome_.bpm() != safeBpm) {
        stopActiveM5Locked(lock);
        bumpM5SettingsRevisionLocked();
    }
    metronome_.setBpm(safeBpm);
    tempoGrid_.setBpm(safeBpm);
}

double AudioEngine::bpm() const noexcept { return metronome_.bpm(); }

void AudioEngine::setTimeSignature(int numerator, int denominator) {
    dsp::TimeSignature signature{};
    signature.numerator = static_cast<std::uint32_t>(std::clamp(numerator, 1, 16));
    signature.denominator = static_cast<std::uint32_t>(std::clamp(denominator, 1, 16));
    const CompetingTransportCommand command(*this);
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    const auto old = tempoGrid_.timeSignature();
    if (old.numerator != signature.numerator || old.denominator != signature.denominator) {
        stopActiveM5Locked(lock);
        bumpM5SettingsRevisionLocked();
    }
    metronome_.setTimeSignature(signature);
    tempoGrid_.setTimeSignature(signature);
}

void AudioEngine::setMetronomeGain(float gain) noexcept { metronome_.setGain(gain); }

void AudioEngine::setMasterGainDb(float gainDb) noexcept {
    const float safeGainDb = std::clamp(gainDb, -60.0F, kMaxMasterGainDb);
    masterGainLinear_.store(std::pow(10.0F, safeGainDb / 20.0F), std::memory_order_relaxed);
}

void AudioEngine::setOutputDeviceId(std::int32_t deviceId) {
    const std::int32_t requested = deviceId == 0 ? oboe::kUnspecified : deviceId;
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (outputDeviceId_ == requested || recordingActive_.load(std::memory_order_acquire))
        return;
    const bool restart = isTransportActive();
    const auto position = playheadFrames();
    outputDeviceId_ = requested;
    if (!restart)
        return;
    isPlaying_.store(false, std::memory_order_release);
    playbackActive_.store(false, std::memory_order_release);
    closeOutputStream(lock);
    pendingSeekFrame_.store(position, std::memory_order_release);
    if (!openTransportOutputLocked(lock, loadedTrackSampleRateLocked())) {
        isPlaying_.store(false, std::memory_order_release);
        return;
    }
    publishPlaybackActiveLocked();
}

void AudioEngine::playReferenceTone(float freqHz, std::int32_t durationMs) noexcept {
    const std::lock_guard operation(streamOperationMutex_);
    ControlLock lock(controlMutex_);
    if (!std::isfinite(freqHz) || freqHz <= 0.0F) {
        refToneCommand_.writable() = {};
        refToneCommand_.publish();
        return;
    }
    const std::int32_t sr = referenceOutputRate_.load(std::memory_order_relaxed);
    const std::int32_t sampleRate = sr > 0 ? sr : kDefaultOutputSampleRate;
    // Ensure the output stream is running even when the transport is stopped, so the
    // reference tone is actually audible.
    if (!hasLiveOutput()) {
        closeOutputStream(lock);
        detachM5Locked();
        std::shared_ptr<oboe::AudioStream> candidate;
        lock.unlock();
        const auto result = openOutputStream(sampleRate, candidate);
        lock.lock();
        outputStream_ = std::move(candidate);
        if (result == oboe::Result::OK && outputStream_) {
            const auto actualSampleRate = outputStream_->getSampleRate();
            if (actualSampleRate > 0) {
                referenceOutputRate_.store(actualSampleRate, std::memory_order_relaxed);
            }
            isPlaying_.store(false, std::memory_order_release);
            outputIdentity_.store(reinterpret_cast<std::uintptr_t>(outputStream_.get()),
                                  std::memory_order_release);
            outputCallback_->admit(*this);
            lock.unlock();
            const auto start = outputStream_->requestStart();
            lock.lock();
            if (start != oboe::Result::OK) {
                closeOutputStream(lock);
                outputIdentity_.store(kFailedOutput, std::memory_order_release);
            }
        } else {
            closeOutputStream(lock);
            outputIdentity_.store(kFailedOutput, std::memory_order_release);
        }
    }
    const std::int32_t actualSr = referenceOutputRate_.load(std::memory_order_relaxed);
    const std::int32_t rate = actualSr > 0 ? actualSr : sampleRate;
    const auto total = std::clamp<std::int64_t>(static_cast<std::int64_t>(durationMs) * rate / 1000,
                                                0, std::numeric_limits<std::int32_t>::max());
    refToneCommand_.writable() = {freqHz, static_cast<std::int32_t>(total)};
    refToneCommand_.publish();
}
std::int64_t AudioEngine::playheadFrames() const noexcept {
    const auto seek = pendingSeekFrame_.load(std::memory_order_acquire);
    return seek >= 0 ? seek : playheadFrames_.load(std::memory_order_relaxed);
}
std::int64_t AudioEngine::recordedFrames() const noexcept {
    return recordedFrames_.load(std::memory_order_relaxed);
}

std::array<std::int32_t, 3> AudioEngine::barBeatTick() const {
    std::lock_guard<std::mutex> lock(controlMutex_);
    const dsp::BarBeatTick position = tempoGrid_.frameToBarBeatTick(playheadFrames());
    return {static_cast<std::int32_t>(position.bar), position.beat, position.tick};
}

std::array<float, 2> AudioEngine::masterPeaks() const noexcept {
    const std::array peaks{masterPeakLeft_.load(std::memory_order_relaxed),
                           masterPeakRight_.load(std::memory_order_relaxed)};
    return hasLiveOutput() ? peaks : decltype(peaks){};
}

bool AudioEngine::isTransportActive() const noexcept {
    return isPlaying_.load(std::memory_order_acquire) && hasLiveOutput();
}

bool AudioEngine::hasOutputStreamError() const noexcept {
    return outputIdentity_.load(std::memory_order_acquire) == kFailedOutput;
}

bool AudioEngine::hasLiveOutput() const noexcept {
    return outputIdentity_.load(std::memory_order_acquire) > kFailedOutput;
}

} // namespace daw
