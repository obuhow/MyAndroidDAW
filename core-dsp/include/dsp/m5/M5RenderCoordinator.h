#pragma once

#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/M5SignalPath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace dsp::m5 {

class M5RenderWorker;

class M5RenderCoordinator {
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
        Stale
    };
    enum class RequestResult : std::uint8_t { Accepted, Coalesced, ResourceLimited, Invalid };

    struct ResourceBudget {
        static constexpr std::uint64_t kWorkerTemp = 128ull * 1024ull * 1024ull;
        static constexpr std::uint64_t kResidentPcm = 64ull * 1024ull * 1024ull;
        static constexpr std::uint64_t kResidentTimeline = 32ull * 1024ull * 1024ull;
        static constexpr std::uint64_t kAggregate = 224ull * 1024ull * 1024ull;
        static constexpr std::uint64_t kDiskCache = 1024ull * 1024ull * 1024ull;
        std::uint64_t workerTemp = kWorkerTemp;
        std::uint64_t residentPcm = kResidentPcm;
        std::uint64_t residentTimeline = kResidentTimeline;
        std::uint64_t aggregate = kAggregate;
        std::uint64_t diskCache = kDiskCache;
    };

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
        std::uint64_t diskCacheBytes = 0;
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
                        const ResourceBudget &budget) noexcept;
    ~M5RenderCoordinator();
    M5RenderCoordinator(const M5RenderCoordinator &) = delete;
    M5RenderCoordinator &operator=(const M5RenderCoordinator &) = delete;

    RequestResult request(const Request &request) noexcept;
    bool beginRendering(const M5RenderIdentity &identity) noexcept;
    bool completeStream(const M5RenderIdentity &identity) noexcept;
    bool acceptCompletion(M5StreamCompletion completion) noexcept;
    bool fail(const M5RenderIdentity &identity) noexcept;
    bool cancel(const M5RenderIdentity &identity) noexcept;
    bool acknowledgeWorkerStopped(const M5RenderIdentity &identity,
                                  std::uint64_t requestGeneration) noexcept;

    bool activateAtStoppedBoundary(const M5RenderIdentity &identity) noexcept;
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
    [[nodiscard]] std::uint64_t generation() const noexcept { return nextGeneration_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t residentBundleCount() const noexcept { return residentCount_; }
    [[nodiscard]] std::uint64_t reservedBytes() const noexcept { return reservedBytes_; }
    [[nodiscard]] std::uint64_t workerTempBytes() const noexcept { return workerTempBytes_; }
    [[nodiscard]] std::uint64_t residentPcmBytes() const noexcept { return residentPcmBytes_; }
    [[nodiscard]] std::uint64_t residentTimelineBytes() const noexcept {
        return residentTimelineBytes_;
    }
    [[nodiscard]] std::uint64_t diskCacheBytes() const noexcept { return diskCacheBytes_; }

  private:
    struct Entry {
        std::unique_ptr<M5RenderBundle> bundle;
        PublishedBundle published{};
        State state = State::Disabled;
        std::uint64_t generation = 0;
        std::uint64_t workerTempBytes = 0;
        std::uint64_t residentPcmBytes = 0;
        std::uint64_t residentTimelineBytes = 0;
        std::uint64_t diskCacheBytes = 0;
        bool callbackReadOutstanding = false;
        bool workerStopped = true;
    };

    Entry *find(const M5RenderIdentity &identity) noexcept;
    const Entry *find(const M5RenderIdentity &identity) const noexcept;
    Entry *findFree() noexcept;
    bool releaseEntry(Entry &) noexcept;
    bool reserve(const Request &, Entry &) noexcept;
    void setRequested(const Request &) noexcept;

    M5Quota *quota_ = nullptr;
    std::size_t capacity_ = 0;
    std::array<Entry, 8> entries_{};
    ResourceBudget budget_{};
    std::uint64_t nextGeneration_ = 1;
    std::uint64_t reservedBytes_ = 0;
    std::uint64_t workerTempBytes_ = 0;
    std::uint64_t residentPcmBytes_ = 0;
    std::uint64_t residentTimelineBytes_ = 0;
    std::uint64_t diskCacheBytes_ = 0;
    std::size_t residentCount_ = 0;
    std::size_t activeIndex_ = static_cast<std::size_t>(-1);
    std::size_t retiringIndex_ = static_cast<std::size_t>(-1);
    State state_ = State::Disabled;
    M5RenderIdentity requested_{};
    M5RenderIdentity active_{};
    M5SignalPathConfig activeConfig_{};
    bool activeConfigValid_ = false;
};

} // namespace dsp::m5
