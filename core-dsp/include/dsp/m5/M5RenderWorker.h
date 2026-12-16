#pragma once

#include "dsp/m5/M5RenderBundle.h"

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

struct M5RenderBudget {
    static constexpr std::uint64_t kWorkerTemp = 128ull * 1024 * 1024;
    static constexpr std::uint64_t kResidentPcm = 64ull * 1024 * 1024;
    static constexpr std::uint64_t kResidentTimeline = 32ull * 1024 * 1024;
    static constexpr std::uint64_t kAggregate = 224ull * 1024 * 1024;
    static constexpr std::uint64_t kDiskCache = 1024ull * 1024 * 1024;
    std::uint64_t workerTemp = kWorkerTemp;
    std::uint64_t residentPcm = kResidentPcm;
    std::uint64_t residentTimeline = kResidentTimeline;
    std::uint64_t aggregate = kAggregate;
    std::uint64_t diskCache = kDiskCache;
};

// Non-RT ledger shared across coordinators and export-pinned resources. A single
// admission covers all categories atomically and remains charged through the
// last reference to that reservation.
class M5MemoryReservation final {
  public:
    class Ledger {
      public:
        struct Usage {
            std::uint64_t worker = 0;
            std::uint64_t pcm = 0;
            std::uint64_t timeline = 0;
            std::uint64_t aggregate = 0;
            std::uint64_t peakAggregate = 0;
        };
        [[nodiscard]] Usage usage() const noexcept;

      private:
        friend class M5MemoryReservation;
        mutable std::mutex mutex_;
        Usage usage_;
    };

    static std::shared_ptr<const M5MemoryReservation> acquire(const std::shared_ptr<Ledger> &ledger,
                                                              const Ledger::Usage &requested,
                                                              const M5RenderBudget &limits);
    ~M5MemoryReservation();
    M5MemoryReservation(const M5MemoryReservation &) = delete;
    M5MemoryReservation &operator=(const M5MemoryReservation &) = delete;

  private:
    explicit M5MemoryReservation(std::shared_ptr<Ledger> ledger) : ledger_(std::move(ledger)) {}
    std::shared_ptr<Ledger> ledger_;
    Ledger::Usage charged_;
};

struct M5RenderWorkRequest;
class M5DiskReservation;

struct M5RenderProjectProvenance {
    std::string projectId;
    std::uint64_t sessionGeneration = 0;
};

// An immutable, non-RT stereo source. Implementations fill bounded blocks in
// absolute project coordinates without copying the project's PCM into the request.
class M5PreparationPcmSource {
  public:
    virtual ~M5PreparationPcmSource() = default;
    virtual bool covers(std::int64_t start, std::int64_t end, std::int32_t rate) const noexcept = 0;
    virtual bool read(std::int64_t start, std::span<float> interleaved) const = 0;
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
    std::shared_ptr<const M5PreparationPcmSource> sourcePcm;
    M5RenderBudget budget{};
    // Optional aligned stereo roles. Bass supplies omitted Keys, never Vocal.
    std::shared_ptr<const M5PreparationPcmSource> vocalPcm{};
    std::shared_ptr<const M5PreparationPcmSource> keysPcm{};
    // Runtime provenance for AudioEngine captures; not part of the cache identity.
    std::uint64_t engineEpoch = 0;
    std::shared_ptr<const M5RenderProjectProvenance> projectProvenance{};
    std::shared_ptr<const M5DiskReservation> diskReservation{};
    std::shared_ptr<const M5MemoryReservation> memoryReservation{};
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

    explicit M5RenderWorker(std::size_t completionCapacity = 32);
    ~M5RenderWorker();
    M5RenderWorker(const M5RenderWorker &) = delete;
    M5RenderWorker &operator=(const M5RenderWorker &) = delete;

    bool submit(M5RenderWorkRequest request, RenderFunction render);
    bool cancel(const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
    bool pollCompletion(M5StreamCompletion &completion);
    bool pollStopped(StoppedWork &stopped);
    // A single snapshot: every completion preceding a returned barrier is visible.
    // The output must be empty so no resources are destroyed under the worker mutex.
    void takeEvents(Events &empty) noexcept;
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
    std::deque<WorkItem> pending_;
    std::deque<M5StreamCompletion> completions_;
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
