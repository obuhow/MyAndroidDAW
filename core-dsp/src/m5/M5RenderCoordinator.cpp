#include "dsp/m5/M5RenderCoordinator.h"

#include <algorithm>
#include <limits>

namespace dsp::m5 {

namespace {
constexpr auto kNoIndex = static_cast<std::size_t>(-1);
}

M5RenderCoordinator::M5RenderCoordinator(M5Quota *quota, std::size_t capacity,
                                         std::uint64_t initialGeneration) noexcept
    : quota_(quota), capacity_(std::min(capacity, entries_.size())),
      generation_(initialGeneration == 0 ? 1 : initialGeneration) {}

M5RenderCoordinator::Entry *M5RenderCoordinator::find(const M5RenderIdentity &identity) noexcept {
    for (std::size_t i = 0; i < capacity_; ++i) {
        if (entries_[i].bundle.valid && entries_[i].bundle.identity == identity)
            return &entries_[i];
    }
    return nullptr;
}

const M5RenderCoordinator::Entry *
M5RenderCoordinator::find(const M5RenderIdentity &identity) const noexcept {
    for (std::size_t i = 0; i < capacity_; ++i) {
        if (entries_[i].bundle.valid && entries_[i].bundle.identity == identity)
            return &entries_[i];
    }
    return nullptr;
}

M5RenderCoordinator::Entry *M5RenderCoordinator::findFree() noexcept {
    for (std::size_t i = 0; i < capacity_; ++i) {
        if (entries_[i].state == State::Disabled && !entries_[i].bundle.valid)
            return &entries_[i];
    }
    return nullptr;
}

bool M5RenderCoordinator::releaseEntry(Entry &entry) noexcept {
    if (entry.callbackReadOutstanding)
        return false;
    if (quota_ != nullptr && entry.reservationBytes != 0)
        quota_->release(entry.reservationBytes);
    reservedBytes_ =
        entry.reservationBytes >= reservedBytes_ ? 0 : reservedBytes_ - entry.reservationBytes;
    entry = Entry{};
    if (residentCount_ != 0)
        --residentCount_;
    return true;
}

void M5RenderCoordinator::setRequested(const Request &request) noexcept {
    requested_ = request.identity;
    state_ = State::Pending;
}

M5RenderCoordinator::RequestResult
M5RenderCoordinator::request(const Request &requestValue) noexcept {
    const auto &identity = requestValue.identity;
    if (!identity.valid() || requestValue.requiredStreams == 0 ||
        requestValue.endSample < requestValue.startSample || capacity_ == 0)
        return RequestResult::Invalid;
    if (requested_.valid() && identity.request < requested_.request)
        return RequestResult::Coalesced;
    if (const auto *existing = find(identity);
        existing != nullptr &&
        (existing->state == State::Ready || existing->state == State::Active)) {
        requested_ = identity;
        state_ = existing->state;
        return RequestResult::Coalesced;
    }

    // Latest-request-wins: remove only non-active, non-referenced work.  An
    // active bundle remains immutable until the stopped boundary retires it.
    for (std::size_t i = 0; i < capacity_; ++i) {
        auto &entry = entries_[i];
        if (entry.bundle.valid && entry.state != State::Active && !entry.callbackReadOutstanding)
            static_cast<void>(releaseEntry(entry));
    }
    if (quota_ != nullptr && quota_->used() > quota_->limit())
        return (state_ = State::ResourceLimited, RequestResult::ResourceLimited);
    if (quota_ != nullptr && requestValue.reservationBytes > quota_->limit() - quota_->used())
        return (state_ = State::ResourceLimited, RequestResult::ResourceLimited);
    auto *entry = findFree();
    if (entry == nullptr)
        return (state_ = State::ResourceLimited, RequestResult::ResourceLimited);
    if (quota_ != nullptr && !quota_->reserve(requestValue.reservationBytes))
        return (state_ = State::ResourceLimited, RequestResult::ResourceLimited);
    entry->bundle.identity = identity;
    entry->bundle.requiredStreams = requestValue.requiredStreams;
    entry->bundle.startSample = requestValue.startSample;
    entry->bundle.endSample = requestValue.endSample;
    entry->bundle.generation = generation_;
    if (generation_ != std::numeric_limits<std::uint64_t>::max())
        ++generation_;
    entry->bundle.valid = true;
    entry->state = State::Pending;
    entry->reservationBytes = requestValue.reservationBytes;
    ++residentCount_;
    reservedBytes_ += requestValue.reservationBytes;
    setRequested(requestValue);
    return RequestResult::Accepted;
}

bool M5RenderCoordinator::beginRendering(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state != State::Pending || identity != requested_)
        return false;
    entry->state = State::Rendering;
    state_ = State::Rendering;
    return true;
}

bool M5RenderCoordinator::completeStream(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state != State::Rendering || identity != requested_)
        return false;
    if (entry->bundle.completedStreams == entry->bundle.requiredStreams)
        return false;
    ++entry->bundle.completedStreams;
    if (entry->bundle.completedStreams == entry->bundle.requiredStreams) {
        entry->state = State::Ready;
        state_ = State::Ready;
    }
    return true;
}

bool M5RenderCoordinator::fail(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state == State::Active)
        return false;
    entry->state = State::Failed;
    if (identity == requested_)
        state_ = State::Failed;
    static_cast<void>(releaseEntry(*entry));
    return true;
}

bool M5RenderCoordinator::cancel(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state == State::Active)
        return false;
    entry->state = State::Cancelled;
    if (identity == requested_)
        state_ = State::Cancelled;
    static_cast<void>(releaseEntry(*entry));
    return true;
}

bool M5RenderCoordinator::activateAtStoppedBoundary(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state != State::Ready || identity != requested_)
        return false;
    if (activeIndex_ != kNoIndex) {
        if (retiringIndex_ != kNoIndex && !releaseEntry(entries_[retiringIndex_]))
            return false;
        retiringIndex_ = activeIndex_;
        entries_[retiringIndex_].state = State::Stale;
        entries_[retiringIndex_].callbackReadOutstanding = true;
    }
    activeIndex_ = static_cast<std::size_t>(entry - entries_.data());
    entry->state = State::Active;
    active_ = identity;
    activeConfigValid_ = false;
    state_ = State::Active;
    return true;
}

bool M5RenderCoordinator::acknowledgeActiveRead() noexcept {
    if (activeIndex_ == kNoIndex)
        return false;
    entries_[activeIndex_].callbackReadOutstanding = false;
    if (retiringIndex_ != kNoIndex)
        entries_[retiringIndex_].callbackReadOutstanding = false;
    return true;
}

bool M5RenderCoordinator::reclaimRetired() noexcept {
    if (retiringIndex_ == kNoIndex || !releaseEntry(entries_[retiringIndex_]))
        return false;
    retiringIndex_ = kNoIndex;
    return true;
}

bool M5RenderCoordinator::activateConfiguration(const M5RenderIdentity &identity,
                                                const M5SignalPathConfig &config) noexcept {
    if (activeIndex_ == kNoIndex || entries_[activeIndex_].state != State::Active ||
        entries_[activeIndex_].bundle.identity != identity || !config.enabled ||
        (config.sampleRate != 44100 && config.sampleRate != 48000) || config.projectSample < 0)
        return false;
    activeConfig_ = config;
    activeConfigValid_ = true;
    return true;
}

const M5RenderCoordinator::PublishedBundle *M5RenderCoordinator::activeBundle() const noexcept {
    return activeIndex_ == kNoIndex ? nullptr : &entries_[activeIndex_].bundle;
}

} // namespace dsp::m5
