#pragma once

#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/M5RenderWorker.h"
#include "dsp/m5/M5SignalPath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

namespace dsp::m5 {

class M5RenderCoordinator {
    static constexpr std::size_t kMaxEntries = 8;

  public:
    enum class State : std::uint8_t {
        Disabled,
        Pending,
        Rendering,
        Ready,
        Active,
        Cancelled,
        Failed,
        ResourceLimited,
        Stale,
        Shutdown,
        Deferred
    };
    enum class RequestResult : std::uint8_t {
        Accepted,
        Coalesced,
        ResourceLimited,
        Invalid,
        Stale,
        Cancelled,
        Shutdown,
        Backpressured
    };

    using ResourceBudget = M5RenderBudget;

    struct Request {
        M5RenderIdentity identity{};
        std::uint32_t requiredStreams = 0;
        std::int64_t startSample = 0;
        std::int64_t endSample = 0;
        // Legacy alias for worker/temp reservation.
        std::uint64_t reservationBytes = 0;
        std::uint64_t workerTempBytes = 0;
        std::uint64_t residentPcmBytes = 0;
        std::uint64_t residentTimelineBytes = 0;
        std::uint64_t aggregateBytes = 0;
        std::uint64_t diskCacheBytes = 0;
        double tempoBpm = 0.0;
        // Optional immutable input for the real non-RT preparation path.  A
        // request without this snapshot keeps the deterministic manual
        // completion seam used by the coordinator tests.
        std::shared_ptr<const M5PreparationPcmSource> sourcePcm;
        M5RenderWorker::RenderFunction renderFunction;
        std::shared_ptr<const M5PreparationPcmSource> vocalPcm{};
        std::shared_ptr<const M5PreparationPcmSource> keysPcm{};
        std::shared_ptr<const M5PreparationPcmSource> keysSendPcm{};
        bool tuneKeys = false;
        std::uint64_t engineEpoch = 0;
        std::shared_ptr<const M5RenderProjectProvenance> projectProvenance{};
        std::shared_ptr<const M5CachePath> cacheRoot{};
        M5PreparedBackings backings{};
        ResourceBudget preparationLimit{};
        MicroTunerConfig tuner{};
        KeysWetConfig keysWet{};
        std::shared_ptr<const VoiceProfileProjectionConfig> voicePolicy{};
        // Part of residentTimelineBytes; may outlive Live with an export pin.
        std::uint64_t voiceDecisionBytes = 0;
    };

    struct PublishedBundle {
        M5RenderIdentity identity{};
        std::uint32_t requiredStreams = 0;
        std::uint32_t completedStreams = 0;
        std::int64_t startSample = 0;
        std::int64_t endSample = 0;
        std::uint64_t generation = 0;
        bool valid = false;
    };

    explicit M5RenderCoordinator(M5Quota *quota = nullptr, std::size_t capacity = 2,
                                 std::uint64_t initialGeneration = 1) noexcept;
    M5RenderCoordinator(M5Quota *quota, std::size_t capacity, std::uint64_t initialGeneration,
                        const ResourceBudget &budget,
                        std::shared_ptr<M5DiskReservation::Ledger> diskLedger = {},
                        std::shared_ptr<M5MemoryReservation::Ledger> memoryLedger = {}) noexcept;
    ~M5RenderCoordinator();
    M5RenderCoordinator(const M5RenderCoordinator &) = delete;
    M5RenderCoordinator &operator=(const M5RenderCoordinator &) = delete;

    RequestResult request(const Request &request) noexcept;
    // True if a request can get an entry without waiting for a lifetime barrier.
    [[nodiscard]] bool hasReplacementSlot() const noexcept;
    bool beginRendering(const M5RenderIdentity &identity) noexcept;
    // Control-thread pump.  It transfers worker completions and stop barriers
    // into the coordinator; it is never called from the audio callback.
    std::size_t advance() noexcept;
    // Pass an empty batch. Destroy it outside the caller's publication lock and
    // before admitting more work: retired files and pages still occupy resources.
    class Reclamation {
        friend class M5RenderCoordinator;
        std::array<std::shared_ptr<const M5MemoryReservation>, kMaxEntries> reservations_;
        M5RenderWorker::Events events_;
        std::array<std::unique_ptr<M5RenderBundle>, kMaxEntries> bundles_;
    };
    std::size_t advance(Reclamation &empty) noexcept;
    // Excludes current work from publication immediately. advance() reaps it.
    bool invalidateRequested() noexcept;
    // The owner must exclude concurrent coordinator operations and release its
    // publication lock before joining. advance() can then drain the final events.
    void stopWorker() noexcept;
    bool completeStream(const M5RenderIdentity &identity) noexcept;
    bool acceptCompletion(M5StreamCompletion completion) noexcept;
    bool fail(const M5RenderIdentity &identity) noexcept;
    bool cancel(const M5RenderIdentity &identity) noexcept;
    bool acknowledgeWorkerStopped(const M5RenderIdentity &identity,
                                  std::uint64_t requestGeneration) noexcept;
    bool waitForWorkerStoppedForTest(const M5RenderIdentity &identity, std::uint64_t generation);

    bool activateAtStoppedBoundary(const M5RenderIdentity &identity) noexcept;
    // Control thread only, after output callbacks are quiescent and their borrowed
    // views have been detached. Entries still held by the worker await its stop barrier.
    // A compatible stop can return the currently requested entry to Ready without
    // allocating a replacement. In that mode detached stale entries are reaped by advance().
    bool deactivateAtStoppedBoundary(bool keepRequestedReady = false) noexcept;
    bool acknowledgeActiveRead(const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
    bool acknowledgeActiveRead() noexcept;
    bool reclaimRetired() noexcept;

    bool activateConfiguration(const M5RenderIdentity &identity,
                               const M5SignalPathConfig &config) noexcept;
    [[nodiscard]] const M5SignalPathConfig *activeConfiguration() const noexcept {
        return activeConfigValid_ ? &activeConfig_ : nullptr;
    }
    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const M5RenderIdentity &requestedIdentity() const noexcept { return requested_; }
    [[nodiscard]] const M5RenderIdentity &activeIdentity() const noexcept { return active_; }
    [[nodiscard]] const PublishedBundle *activeBundle() const noexcept;
    [[nodiscard]] const M5RenderBundle *activeResources() const noexcept;
    // Borrowed control-thread views. Reacquire after coordinator mutations.
    [[nodiscard]] const PublishedBundle *requestedBundle() const noexcept;
    [[nodiscard]] const M5RenderBundle *readyResources() const noexcept;
    [[nodiscard]] std::uint64_t generation() const noexcept { return nextGeneration_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t residentBundleCount() const noexcept { return residentCount_; }
    [[nodiscard]] M5MemoryReservation::Ledger::Usage memoryUsage() const noexcept {
        return memoryLedger_ ? memoryLedger_->usage() : M5MemoryReservation::Ledger::Usage{};
    }
    [[nodiscard]] M5MetadataAllocator<char> metadataAllocator() const noexcept {
        return {memoryLedger_, budget_.aggregate};
    }
    [[nodiscard]] M5MemoryReservation::Admission reserveScratch(std::uint64_t bytes) const {
        return M5MemoryReservation::acquire(memoryLedger_, {.worker = bytes, .aggregate = bytes},
                                            budget_, true);
    }
    [[nodiscard]] std::shared_ptr<M5MemoryReservation> borrowSourcePcm(std::uint64_t bytes) const {
        return M5MemoryReservation::borrowSource(memoryLedger_, bytes, budget_);
    }
    [[nodiscard]] std::uint64_t reservedBytes() const noexcept { return workerTempBytes(); }
    [[nodiscard]] std::uint64_t workerTempBytes() const noexcept { return memoryUsage().worker; }
    [[nodiscard]] std::uint64_t residentPcmBytes() const noexcept { return memoryUsage().pcm; }
    [[nodiscard]] std::uint64_t residentTimelineBytes() const noexcept {
        return memoryUsage().timeline;
    }
    [[nodiscard]] std::uint64_t diskCacheBytes() const noexcept {
        return diskLedger_ ? diskLedger_->load() : 0;
    }
    [[nodiscard]] std::uint64_t aggregateBytes() const noexcept { return memoryUsage().aggregate; }

  private:
    struct Entry {
        std::shared_ptr<const M5MemoryReservation> workerReservation;
        std::shared_ptr<const M5MemoryReservation> memoryReservation;
        std::shared_ptr<const M5MemoryReservation> voiceDecisionReservation;
        std::unique_ptr<M5RenderBundle> bundle;
        PublishedBundle published{};
        State state = State::Disabled;
        std::uint64_t generation = 0;
        std::uint64_t workerTempBytes = 0;
        std::uint64_t residentPcmBytes = 0;
        std::uint64_t residentTimelineBytes = 0;
        std::uint64_t aggregateBytes = 0;
        std::uint64_t diskCacheBytes = 0;
        std::shared_ptr<const M5DiskReservation> diskReservation;
        bool callbackReadOutstanding = false;
        bool workerStopped = true;
        bool submitted = false;
        M5RenderWorker::RenderFunction renderFunction;
        std::shared_ptr<const M5PreparationPcmSource> sourcePcm;
        double tempoBpm = 0.0;
        std::shared_ptr<const M5PreparationPcmSource> vocalPcm;
        std::shared_ptr<const M5PreparationPcmSource> keysPcm;
        std::shared_ptr<const M5PreparationPcmSource> keysSendPcm;
        bool tuneKeys = false;
        std::uint64_t engineEpoch = 0;
        std::shared_ptr<const M5RenderProjectProvenance> projectProvenance;
        std::shared_ptr<const M5CachePath> cacheRoot;
        M5PreparedBackings backings;
        ResourceBudget preparationLimit{};
        MicroTunerConfig tuner{};
        KeysWetConfig keysWet{};
        std::shared_ptr<const VoiceProfileProjectionConfig> voicePolicy;
    };

    Entry *find(const M5RenderIdentity &identity) noexcept;
    const Entry *find(const M5RenderIdentity &identity) const noexcept;
    Entry *findFree() noexcept;
    bool releaseEntry(Entry &, Reclamation * = nullptr) noexcept;
    bool acknowledgeWorkerStopped(Entry &, Reclamation *) noexcept;
    bool acceptWorkerCompletion(M5StreamCompletion &) noexcept;
    bool reserve(const Request &, Entry &) noexcept;
    void setRequested(const Request &) noexcept;
    void cancelWorker(Entry &) noexcept;
    bool submit(Entry &) noexcept;

    M5Quota *quota_ = nullptr;
    std::size_t capacity_ = 0;
    std::array<Entry, kMaxEntries> entries_{};
    ResourceBudget budget_{};
    std::uint64_t nextGeneration_ = 1;
    std::shared_ptr<M5DiskReservation::Ledger> diskLedger_;
    std::shared_ptr<M5MemoryReservation::Ledger> memoryLedger_;
    std::size_t residentCount_ = 0;
    std::size_t activeIndex_ = static_cast<std::size_t>(-1);
    std::size_t retiringIndex_ = static_cast<std::size_t>(-1);
    State state_ = State::Disabled;
    M5RenderIdentity requested_{};
    M5RenderIdentity active_{};
    M5SignalPathConfig activeConfig_{};
    bool activeConfigValid_ = false;
    std::shared_ptr<M5RenderWorker> worker_;
};

} // namespace dsp::m5
