#pragma once

#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/M5SignalPath.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

// T7.3a's bounded control-plane coordinator.  It owns request identity and
// lifecycle metadata; render workers own the actual non-RT stream builders.
// The callback never calls this class.  A stopped-boundary consumer may use
// the published immutable slot through the returned view.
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
        Stale,
    };

    enum class RequestResult : std::uint8_t {
        Accepted,
        Coalesced,
        ResourceLimited,
        Invalid,
    };

    struct Request {
        M5RenderIdentity identity{};
        std::uint32_t requiredStreams = 0;
        std::int64_t startSample = 0;
        std::int64_t endSample = 0;
        std::uint64_t reservationBytes = 0;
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

    M5RenderCoordinator(const M5RenderCoordinator &) = delete;
    M5RenderCoordinator &operator=(const M5RenderCoordinator &) = delete;

    // Control/worker thread only.  A newer request supersedes pending and
    // rendering requests; it never replaces the active slot while playing.
    RequestResult request(const Request &request) noexcept;
    bool beginRendering(const M5RenderIdentity &identity) noexcept;
    bool completeStream(const M5RenderIdentity &identity) noexcept;
    bool fail(const M5RenderIdentity &identity) noexcept;
    bool cancel(const M5RenderIdentity &identity) noexcept;

    // Stopped transport boundary.  Only a complete, current bundle becomes
    // active.  The old active bundle is retired after the callback epoch has
    // been acknowledged through acknowledgeActiveRead().
    bool activateAtStoppedBoundary(const M5RenderIdentity &identity) noexcept;
    bool acknowledgeActiveRead() noexcept;
    bool reclaimRetired() noexcept;

    // Copies the immutable stopped-boundary configuration into the coordinator
    // only after the corresponding request is Active.  The caller owns all
    // borrowed providers and PCM until the next stopped-boundary replacement.
    bool activateConfiguration(const M5RenderIdentity &identity,
                               const M5SignalPathConfig &config) noexcept;
    [[nodiscard]] const M5SignalPathConfig *activeConfiguration() const noexcept {
        return activeConfigValid_ ? &activeConfig_ : nullptr;
    }

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const M5RenderIdentity &requestedIdentity() const noexcept { return requested_; }
    [[nodiscard]] const M5RenderIdentity &activeIdentity() const noexcept { return active_; }
    [[nodiscard]] const PublishedBundle *activeBundle() const noexcept;
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t residentBundleCount() const noexcept { return residentCount_; }
    [[nodiscard]] std::uint64_t reservedBytes() const noexcept { return reservedBytes_; }

  private:
    struct Entry {
        PublishedBundle bundle{};
        State state = State::Disabled;
        std::uint64_t reservationBytes = 0;
        bool callbackReadOutstanding = false;
    };

    Entry *find(const M5RenderIdentity &identity) noexcept;
    const Entry *find(const M5RenderIdentity &identity) const noexcept;
    Entry *findFree() noexcept;
    bool releaseEntry(Entry &) noexcept;
    void setRequested(const Request &request) noexcept;

    M5Quota *quota_ = nullptr;
    std::size_t capacity_ = 0;
    std::array<Entry, 8> entries_{};
    std::uint64_t generation_ = 1;
    std::uint64_t reservedBytes_ = 0;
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
