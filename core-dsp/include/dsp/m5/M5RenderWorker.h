#pragma once

#include "dsp/m5/KeysWetRouting.h"
#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/VoiceMasterMicroTuner.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace dsp::m5 {

struct M5RenderWorkRequest;
class M5DiskReservation;

struct M5RenderProjectProvenance {
    M5CachePath projectId;
    std::uint64_t sessionGeneration = 0;
};

// Mutable insert history belongs to one offline pass, never to a captured source.
class M5PreparationPcmReader {
  public:
    virtual ~M5PreparationPcmReader() = default;
    virtual bool read(std::int64_t start, std::span<float> interleaved) = 0;
};

// An immutable, non-RT stereo source. Implementations fill bounded blocks in
// absolute project coordinates without copying the project's PCM into the request.
class M5PreparationPcmSource {
  public:
    virtual ~M5PreparationPcmSource() = default;
    virtual bool covers(std::int64_t start, std::int64_t end, std::int32_t rate) const noexcept = 0;
    virtual bool read(std::int64_t start, std::span<float> interleaved) const = 0;
    // A reader borrows this source and starts at the captured range start.
    // Sources with no inserts can use their stateless read directly.
    virtual std::unique_ptr<M5PreparationPcmReader> openRenderReader() const { return {}; }
    // Project-backed sources can bind the complete role set to one request.
    virtual bool matchesRequest(const M5RenderWorkRequest &, std::uint64_t) const noexcept {
        return true;
    }
};

struct M5RenderWorkRequest {
    M5RenderIdentity identity{};
    std::uint64_t requestGeneration = 0;
    std::uint32_t requiredStreams = 0;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    std::int32_t sampleRate = 0;
    // Committed project tempo captured with the preparation request. A zero,
    // non-finite, or out-of-range value uses the deterministic fallback and
    // must not enable ValidTempo.
    double tempoBpm = 0.0;
    std::shared_ptr<const M5PreparationPcmSource> sourcePcm;
    M5RenderBudget budget{};
    // Optional aligned stereo roles. keysPcm is the unsent dry Riff target;
    // keysSendPcm is the post-fader send owned by the prepared wet return.
    std::shared_ptr<const M5PreparationPcmSource> vocalPcm{};
    std::shared_ptr<const M5PreparationPcmSource> keysPcm{};
    std::shared_ptr<const M5PreparationPcmSource> keysSendPcm{};
    bool tuneKeys = false;
    // Runtime provenance for AudioEngine captures; not part of the cache identity.
    std::uint64_t engineEpoch = 0;
    std::shared_ptr<const M5RenderProjectProvenance> projectProvenance{};
    std::shared_ptr<const M5DiskReservation> diskReservation{};
    std::shared_ptr<const M5MemoryReservation> memoryReservation{};
    std::shared_ptr<const M5CachePath> cacheRoot{};
    M5PreparedBackings backings{};
    M5RenderBudget preparationLimit{};
    MicroTunerConfig tuner{};
    KeysWetConfig keysWet{};
    std::shared_ptr<const VoiceProfileProjectionConfig> voicePolicy{};
    std::shared_ptr<const M5MemoryReservation> voiceDecisionReservation{};
};

class M5RenderWorker {
  public:
    using CompletionSink = std::function<void(M5StreamCompletion)>;
    using RenderFunction =
        std::function<void(const M5RenderWorkRequest &, const std::atomic_bool &, CompletionSink)>;

    struct StoppedWork {
        M5RenderIdentity identity{};
        std::uint64_t requestGeneration = 0;
    };

    struct Events {
        static constexpr std::size_t kCapacity = 32;
        std::array<M5StreamCompletion, kCapacity> completions{};
        std::array<StoppedWork, kCapacity> stopped{};
        std::size_t completionCount = 0;
        std::size_t stoppedCount = 0;
    };

    explicit M5RenderWorker(std::size_t completionCapacity = 32,
                            M5MetadataAllocator<char> allocator = {});
    ~M5RenderWorker();
    M5RenderWorker(const M5RenderWorker &) = delete;
    M5RenderWorker &operator=(const M5RenderWorker &) = delete;

    bool submit(M5RenderWorkRequest request, RenderFunction render);
    bool cancel(const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
    bool pollCompletion(M5StreamCompletion &completion);
    bool pollStopped(StoppedWork &stopped);
    // A single snapshot: every completion preceding a returned barrier is visible.
    // The output must be empty so no resources are destroyed under the worker mutex.
    // True if the worker has no running or queued work at this snapshot.
    bool takeEvents(Events &empty) noexcept;
    bool waitForStart(const M5RenderIdentity &identity, std::uint64_t generation);
    // Test control thread only, after submit. Observes but does not dequeue the barrier.
    // Returns false if the pair is neither in flight nor in the stopped queue.
    bool waitForStoppedForTest(const M5RenderIdentity &identity, std::uint64_t generation);
    void stop() noexcept;
    bool running() const noexcept;

  private:
    struct WorkItem {
        M5RenderWorkRequest request;
        RenderFunction render;
    };
    void run();
    void pushStopped(StoppedWork stopped) noexcept;

    static constexpr std::size_t kStoppedCapacity = Events::kCapacity;
    const std::size_t completionCapacity_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::condition_variable stateCondition_;
    std::deque<WorkItem, M5MetadataAllocator<WorkItem>> pending_;
    std::deque<M5StreamCompletion, M5MetadataAllocator<M5StreamCompletion>> completions_;
    std::array<StoppedWork, kStoppedCapacity> stopped_{};
    std::size_t stoppedHead_ = 0;
    std::size_t stoppedCount_ = 0;
    std::atomic_bool cancelActive_{false};
    bool stopping_ = false;
    bool active_ = false;
    M5RenderIdentity activeIdentity_{};
    std::uint64_t activeGeneration_ = 0;
    std::thread thread_;
};

} // namespace dsp::m5
