#include "dsp/m5/M5RenderCoordinator.h"

#include <algorithm>
#include <limits>

namespace dsp::m5 {
namespace {
constexpr auto kNoIndex = static_cast<std::size_t>(-1);

bool addOverflow(std::uint64_t a, std::uint64_t b, std::uint64_t &out) noexcept {
    if (b > std::numeric_limits<std::uint64_t>::max() - a)
        return true;
    out = a + b;
    return false;
}
} // namespace

M5RenderCoordinator::M5RenderCoordinator(M5Quota *quota, std::size_t capacity,
                                         std::uint64_t initialGeneration) noexcept
    : M5RenderCoordinator(quota, capacity, initialGeneration, ResourceBudget{}) {}

M5RenderCoordinator::M5RenderCoordinator(M5Quota *quota, std::size_t capacity,
                                         std::uint64_t initialGeneration,
                                         const ResourceBudget &budget) noexcept
    : quota_(quota), capacity_(std::min(capacity, entries_.size())), budget_(budget),
      nextGeneration_(initialGeneration == 0 ? 1 : initialGeneration) {}

M5RenderCoordinator::~M5RenderCoordinator() {
    for (std::size_t i = 0; i < capacity_; ++i)
        static_cast<void>(releaseEntry(entries_[i]));
}

M5RenderCoordinator::Entry *M5RenderCoordinator::find(const M5RenderIdentity &identity) noexcept {
    for (std::size_t i = 0; i < capacity_; ++i)
        if (entries_[i].bundle != nullptr && entries_[i].published.identity == identity)
            return &entries_[i];
    return nullptr;
}

const M5RenderCoordinator::Entry *
M5RenderCoordinator::find(const M5RenderIdentity &identity) const noexcept {
    for (std::size_t i = 0; i < capacity_; ++i)
        if (entries_[i].bundle != nullptr && entries_[i].published.identity == identity)
            return &entries_[i];
    return nullptr;
}

M5RenderCoordinator::Entry *M5RenderCoordinator::findFree() noexcept {
    for (std::size_t i = 0; i < capacity_; ++i)
        if (entries_[i].bundle == nullptr && entries_[i].state == State::Disabled)
            return &entries_[i];
    return nullptr;
}

bool M5RenderCoordinator::releaseEntry(Entry &entry) noexcept {
    if (entry.bundle == nullptr || entry.callbackReadOutstanding || !entry.workerStopped)
        return false;
    if (quota_ != nullptr && entry.workerTempBytes != 0)
        quota_->release(entry.workerTempBytes);
    reservedBytes_ =
        entry.workerTempBytes > reservedBytes_ ? 0 : reservedBytes_ - entry.workerTempBytes;
    workerTempBytes_ =
        entry.workerTempBytes > workerTempBytes_ ? 0 : workerTempBytes_ - entry.workerTempBytes;
    residentPcmBytes_ =
        entry.residentPcmBytes > residentPcmBytes_ ? 0 : residentPcmBytes_ - entry.residentPcmBytes;
    residentTimelineBytes_ = entry.residentTimelineBytes > residentTimelineBytes_
                                 ? 0
                                 : residentTimelineBytes_ - entry.residentTimelineBytes;
    diskCacheBytes_ =
        entry.diskCacheBytes > diskCacheBytes_ ? 0 : diskCacheBytes_ - entry.diskCacheBytes;
    entry = Entry{};
    if (residentCount_ != 0)
        --residentCount_;
    return true;
}

bool M5RenderCoordinator::reserve(const Request &request, Entry &entry) noexcept {
    const auto worker =
        request.workerTempBytes == 0 ? request.reservationBytes : request.workerTempBytes;
    std::uint64_t aggregate = 0;
    if (addOverflow(worker, request.residentPcmBytes, aggregate) ||
        addOverflow(aggregate, request.residentTimelineBytes, aggregate) ||
        aggregate > budget_.aggregate || worker > budget_.workerTemp ||
        request.residentPcmBytes > budget_.residentPcm ||
        request.residentTimelineBytes > budget_.residentTimeline ||
        request.diskCacheBytes > budget_.diskCache ||
        addOverflow(workerTempBytes_, worker, aggregate) || aggregate > budget_.workerTemp ||
        addOverflow(residentPcmBytes_, request.residentPcmBytes, aggregate) ||
        aggregate > budget_.residentPcm ||
        addOverflow(residentTimelineBytes_, request.residentTimelineBytes, aggregate) ||
        aggregate > budget_.residentTimeline ||
        addOverflow(diskCacheBytes_, request.diskCacheBytes, aggregate) ||
        aggregate > budget_.diskCache)
        return false;
    if (quota_ != nullptr && !quota_->reserve(worker))
        return false;
    entry.workerTempBytes = worker;
    entry.residentPcmBytes = request.residentPcmBytes;
    entry.residentTimelineBytes = request.residentTimelineBytes;
    entry.diskCacheBytes = request.diskCacheBytes;
    reservedBytes_ += worker;
    workerTempBytes_ += worker;
    residentPcmBytes_ += request.residentPcmBytes;
    residentTimelineBytes_ += request.residentTimelineBytes;
    diskCacheBytes_ += request.diskCacheBytes;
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
        requestValue.endSample < requestValue.startSample || capacity_ == 0 ||
        nextGeneration_ == std::numeric_limits<std::uint64_t>::max())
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

    // A superseded request remains resident until its worker has stopped.
    // This is the lifetime proof that keeps source snapshots and reservations
    // valid while cancellation is cooperative.
    for (std::size_t i = 0; i < capacity_; ++i) {
        auto &entry = entries_[i];
        if (entry.bundle != nullptr && entry.state != State::Active &&
            !entry.callbackReadOutstanding && entry.workerStopped)
            static_cast<void>(releaseEntry(entry));
    }
    auto *entry = findFree();
    if (entry == nullptr || !reserve(requestValue, *entry)) {
        state_ = State::ResourceLimited;
        return RequestResult::ResourceLimited;
    }
    entry->bundle = std::make_unique<M5RenderBundle>(
        identity, requestValue.requiredStreams, requestValue.startSample, requestValue.endSample);
    entry->published.identity = identity;
    entry->published.requiredStreams = requestValue.requiredStreams;
    entry->published.startSample = requestValue.startSample;
    entry->published.endSample = requestValue.endSample;
    entry->published.generation = nextGeneration_++;
    entry->published.valid = true;
    entry->generation = entry->published.generation;
    entry->state = State::Pending;
    entry->workerStopped = false;
    ++residentCount_;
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

bool M5RenderCoordinator::acceptCompletion(M5StreamCompletion completion) noexcept {
    auto *entry = find(completion.identity);
    if (entry == nullptr || entry->state != State::Rendering || completion.identity != requested_ ||
        completion.requestGeneration != entry->generation)
        return false;
    if (!entry->bundle->accept(std::move(completion)))
        return false;
    entry->published.completedStreams = entry->bundle->completedStreams();
    if (entry->bundle->readiness() == M5RenderBundle::Readiness::Ready) {
        entry->state = State::Ready;
        state_ = State::Ready;
    }
    return true;
}

bool M5RenderCoordinator::completeStream(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state != State::Rendering || identity != requested_)
        return false;
    return false; // Count-only completion is deliberately removed.
}

bool M5RenderCoordinator::fail(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state == State::Active)
        return false;
    entry->bundle->fail();
    entry->state = State::Failed;
    if (identity == requested_)
        state_ = State::Failed;
    return true;
}

bool M5RenderCoordinator::cancel(const M5RenderIdentity &identity) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->state == State::Active)
        return false;
    entry->bundle->cancel();
    entry->state = State::Cancelled;
    if (identity == requested_)
        state_ = State::Cancelled;
    return true;
}

bool M5RenderCoordinator::acknowledgeWorkerStopped(const M5RenderIdentity &identity,
                                                   std::uint64_t requestGeneration) noexcept {
    auto *entry = find(identity);
    if (entry == nullptr || entry->generation != requestGeneration)
        return false;
    entry->workerStopped = true;
    if (entry->state == State::Cancelled || entry->state == State::Failed ||
        entry->bundle->readiness() == M5RenderBundle::Readiness::Stale)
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

bool M5RenderCoordinator::acknowledgeActiveRead(const M5RenderIdentity &identity,
                                                std::uint64_t generation) noexcept {
    const auto acknowledge = [&](std::size_t index) noexcept {
        if (index == kNoIndex || entries_[index].published.identity != identity ||
            entries_[index].generation != generation || !entries_[index].callbackReadOutstanding)
            return false;
        entries_[index].callbackReadOutstanding = false;
        return true;
    };
    if (acknowledge(retiringIndex_))
        return true;
    return acknowledge(activeIndex_);
}

bool M5RenderCoordinator::acknowledgeActiveRead() noexcept {
    return activeIndex_ != kNoIndex &&
           acknowledgeActiveRead(entries_[activeIndex_].published.identity,
                                 entries_[activeIndex_].generation);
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
        entries_[activeIndex_].published.identity != identity || !config.enabled ||
        (config.sampleRate != 44100 && config.sampleRate != 48000) || config.projectSample < 0)
        return false;
    activeConfig_ = config;
    activeConfigValid_ = true;
    return true;
}

const M5RenderCoordinator::PublishedBundle *M5RenderCoordinator::activeBundle() const noexcept {
    return activeIndex_ == kNoIndex ? nullptr : &entries_[activeIndex_].published;
}

const M5RenderBundle *M5RenderCoordinator::activeResources() const noexcept {
    return activeIndex_ == kNoIndex ? nullptr : entries_[activeIndex_].bundle.get();
}

} // namespace dsp::m5
