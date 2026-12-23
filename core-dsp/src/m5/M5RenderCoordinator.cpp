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

M5MemoryReservation::Ledger::Usage M5MemoryReservation::Ledger::usage() const noexcept {
    const std::lock_guard lock(mutex_);
    return usage_;
}

bool M5MemoryReservation::Ledger::chargeMetadata(std::uint64_t bytes,
                                                 std::uint64_t limit) noexcept {
    const std::lock_guard lock(mutex_);
    const auto committed = usage_.aggregate + borrowedPcm_;
    if (committed > limit || bytes > limit - committed)
        return false;
    usage_.aggregate += bytes;
    usage_.metadata += bytes;
    usage_.peakAggregate = std::max(usage_.peakAggregate, usage_.aggregate);
    return true;
}

void M5MemoryReservation::Ledger::releaseMetadata(std::uint64_t bytes) noexcept {
    const std::lock_guard lock(mutex_);
    usage_.metadata -= bytes;
    usage_.aggregate -= bytes;
}

M5MetadataAllocator<char> M5MemoryReservation::metadataAllocator() const noexcept {
    return {ledger_, aggregateLimit_};
}

M5MemoryReservation::Admission M5MemoryReservation::acquire(const std::shared_ptr<Ledger> &ledger,
                                                            const Ledger::Usage &requested,
                                                            const M5RenderBudget &limits,
                                                            bool chargeOwners,
                                                            std::uint64_t voiceDecisionBytes) {
    if (requested.worker > requested.aggregate ||
        requested.metadata > requested.aggregate - requested.worker ||
        voiceDecisionBytes > requested.timeline)
        return {};
    const auto residentOnly = requested.aggregate - requested.worker - requested.metadata;
    if (requested.pcm > residentOnly || requested.timeline != residentOnly - requested.pcm)
        return {};
    const auto allocator = chargeOwners ? M5MetadataAllocator<char>{ledger, limits.aggregate}
                                        : M5MetadataAllocator<char>{};
    auto worker = std::allocate_shared<M5MemoryReservation>(allocator, AllocationKey{}, ledger,
                                                            limits.aggregate);
    auto resident = std::allocate_shared<M5MemoryReservation>(allocator, AllocationKey{}, ledger,
                                                              limits.aggregate);
    auto voiceDecisions = voiceDecisionBytes == 0
                              ? nullptr
                              : std::allocate_shared<M5MemoryReservation>(
                                    allocator, AllocationKey{}, ledger, limits.aggregate);
    const std::lock_guard lock(ledger->mutex_);
    auto &used = ledger->usage_;
    const auto fits = [](std::uint64_t current, std::uint64_t bytes, std::uint64_t limit) {
        return current <= limit && bytes <= limit - current;
    };
    if (!fits(used.worker, requested.worker, limits.workerTemp) ||
        !fits(used.pcm + ledger->borrowedPcm_, requested.pcm, limits.residentPcm) ||
        !fits(used.timeline, requested.timeline, limits.residentTimeline) ||
        !fits(used.aggregate + ledger->borrowedPcm_, requested.aggregate, limits.aggregate))
        return {};
    used.worker += requested.worker;
    used.pcm += requested.pcm;
    used.timeline += requested.timeline;
    used.metadata += requested.metadata;
    used.aggregate += requested.aggregate;
    used.peakAggregate = std::max(used.peakAggregate, used.aggregate);
    worker->charged_ = {requested.worker, 0, 0, 0, requested.worker, 0};
    // The metadata counter is bookkeeping only: the resident token still
    // releases every aggregate byte it was admitted for.
    resident->charged_ = {0,
                          requested.pcm,
                          requested.timeline - voiceDecisionBytes,
                          requested.metadata,
                          requested.aggregate - requested.worker - voiceDecisionBytes,
                          0};
    if (voiceDecisions)
        voiceDecisions->charged_ = {0, 0, voiceDecisionBytes, 0, voiceDecisionBytes, 0};
    return {std::move(worker), std::move(resident), std::move(voiceDecisions)};
}

std::shared_ptr<M5MemoryReservation>
M5MemoryReservation::borrowSource(const std::shared_ptr<Ledger> &ledger, std::uint64_t bytes,
                                  const M5RenderBudget &limits) {
    const M5MetadataAllocator<char> allocator{ledger, limits.aggregate};
    auto pin = std::allocate_shared<M5MemoryReservation>(allocator, AllocationKey{}, ledger,
                                                         limits.aggregate);
    const std::lock_guard lock(ledger->mutex_);
    const auto pcm = ledger->usage_.pcm + ledger->borrowedPcm_;
    const auto total = ledger->usage_.aggregate + ledger->borrowedPcm_;
    if (pcm > limits.residentPcm || bytes > limits.residentPcm - pcm || total > limits.aggregate ||
        bytes > limits.aggregate - total)
        return {};
    ledger->borrowedPcm_ += bytes;
    pin->sourceBytes_ = bytes;
    return pin;
}

void M5MemoryReservation::setSourceOwned(bool owned) noexcept {
    const std::lock_guard lock(ledger_->mutex_);
    if (sourceOwned_ == owned)
        return;
    auto &used = ledger_->usage_;
    if (owned) {
        ledger_->borrowedPcm_ -= sourceBytes_;
        used.pcm += sourceBytes_;
        used.aggregate += sourceBytes_;
        used.peakAggregate = std::max(used.peakAggregate, used.aggregate);
    } else {
        ledger_->borrowedPcm_ += sourceBytes_;
        used.pcm -= sourceBytes_;
        used.aggregate -= sourceBytes_;
    }
    sourceOwned_ = owned;
}

M5MemoryReservation::~M5MemoryReservation() {
    const std::lock_guard lock(ledger_->mutex_);
    auto &used = ledger_->usage_;
    used.worker -= charged_.worker;
    used.pcm -= charged_.pcm;
    used.timeline -= charged_.timeline;
    used.metadata -= charged_.metadata;
    used.aggregate -= charged_.aggregate;
    if (sourceOwned_) {
        used.pcm -= sourceBytes_;
        used.aggregate -= sourceBytes_;
    } else {
        ledger_->borrowedPcm_ -= sourceBytes_;
    }
}

M5RenderCoordinator::M5RenderCoordinator(M5Quota *quota, std::size_t capacity,
                                         std::uint64_t initialGeneration) noexcept
    : M5RenderCoordinator(quota, capacity, initialGeneration, ResourceBudget{}) {}

M5RenderCoordinator::M5RenderCoordinator(
    M5Quota *quota, std::size_t capacity, std::uint64_t initialGeneration,
    const ResourceBudget &budget, std::shared_ptr<M5DiskReservation::Ledger> diskLedger,
    std::shared_ptr<M5MemoryReservation::Ledger> memoryLedger) noexcept
    : quota_(quota), capacity_(std::min(capacity, kMaxEntries)),
      budget_{std::min(budget.workerTemp, ResourceBudget::kWorkerTemp),
              std::min(budget.residentPcm, ResourceBudget::kResidentPcm),
              std::min(budget.residentTimeline, ResourceBudget::kResidentTimeline),
              std::min(budget.aggregate, ResourceBudget::kAggregate),
              std::min(budget.diskCache, ResourceBudget::kDiskCache)},
      nextGeneration_(initialGeneration == 0 ? 1 : initialGeneration),
      diskLedger_(std::move(diskLedger)), memoryLedger_(std::move(memoryLedger)) {}

M5RenderCoordinator::~M5RenderCoordinator() {
    // The worker owns request snapshots and may still be executing a render
    // callback.  Stop and join it before releasing entries or their backing
    // resources.  Destruction is the final ownership boundary, so there is no
    // callback reader left that can observe the entries afterwards.
    worker_.reset();
    for (std::size_t i = 0; i < capacity_; ++i) {
        entries_[i].workerStopped = true;
        entries_[i].callbackReadOutstanding = false;
    }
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

bool M5RenderCoordinator::hasReplacementSlot() const noexcept {
    return std::any_of(entries_.begin(), entries_.begin() + capacity_, [](const auto &entry) {
        return entry.state != State::Active && entry.workerStopped &&
               !entry.callbackReadOutstanding;
    });
}

bool M5RenderCoordinator::releaseEntry(Entry &entry, Reclamation *reclamation) noexcept {
    if (entry.bundle == nullptr || entry.callbackReadOutstanding || !entry.workerStopped)
        return false;
    const auto workerBytes = entry.workerTempBytes;
    const auto index = static_cast<std::size_t>(&entry - entries_.data());
    // Keep the ledger charged even when the bundle or its worker completions
    // are being moved out of the entry for destruction outside the lock.
    auto reservation = std::move(entry.memoryReservation);
    if (reclamation != nullptr) {
        reclamation->bundles_[index] = std::move(entry.bundle);
        reclamation->reservations_[index] = std::move(reservation);
    }
    entry = Entry{};
    if (retiringIndex_ == index)
        retiringIndex_ = kNoIndex;
    if (quota_ != nullptr && workerBytes != 0)
        quota_->release(workerBytes);
    if (residentCount_ != 0)
        --residentCount_;
    return true;
}

bool M5RenderCoordinator::reserve(const Request &request, Entry &entry) noexcept {
    const auto worker =
        request.workerTempBytes == 0 ? request.reservationBytes : request.workerTempBytes;
    std::uint64_t requestAggregate = 0;
    if (request.diskCacheBytes > budget_.diskCache ||
        addOverflow(worker, request.residentPcmBytes, requestAggregate) ||
        addOverflow(requestAggregate, request.residentTimelineBytes, requestAggregate))
        return false;
    std::uint64_t liveMetadata = 0;
    if (request.renderFunction) {
        // The typed resource wrappers and the bundle are Live-only.
        const auto streams = request.requiredStreams;
        liveMetadata = sizeof(M5RenderBundle) +
                       ((streams & M5PcmStream) ? sizeof(M5PcmResource) : 0) +
                       ((streams & M5KeysWetStream) ? sizeof(M5WetResource) : 0) +
                       ((streams & M5ModulationStream) ? sizeof(M5TimelineResource) : 0) +
                       ((streams & M5HarmonicStream) ? sizeof(M5TimelineResource) : 0);
        if (addOverflow(requestAggregate, liveMetadata, requestAggregate))
            return false;
    }
    std::shared_ptr<const M5DiskReservation> diskReservation;
    try {
        if (!memoryLedger_)
            memoryLedger_ = std::make_shared<M5MemoryReservation::Ledger>();
        if (request.cacheRoot || request.diskCacheBytes != 0) {
            if (!diskLedger_)
                diskLedger_ = std::make_shared<M5DiskReservation::Ledger>(0, metadataAllocator());
            const auto allocator = request.renderFunction
                                       ? M5MetadataAllocator<char>{memoryLedger_, budget_.aggregate}
                                       : M5MetadataAllocator<char>{};
            if (request.cacheRoot &&
                !diskLedger_->reconcile(std::filesystem::path(request.cacheRoot->c_str())))
                return false;
            if (request.diskCacheBytes != 0) {
                diskReservation = M5DiskReservation::acquire(diskLedger_, request.diskCacheBytes,
                                                             budget_.diskCache, allocator);
                if (!diskReservation)
                    return false;
            }
        }
    } catch (...) {
        return false;
    }
    if (quota_ != nullptr && !quota_->reserve(worker))
        return false;
    try {
        auto admission = M5MemoryReservation::acquire(
            memoryLedger_,
            {worker, request.residentPcmBytes, request.residentTimelineBytes, liveMetadata,
             requestAggregate, 0},
            budget_, static_cast<bool>(request.renderFunction), request.voiceDecisionBytes);
        entry.workerReservation = std::move(admission.worker);
        entry.memoryReservation = std::move(admission.resident);
        entry.voiceDecisionReservation = std::move(admission.voiceDecisions);
    } catch (...) {
    }
    if (!entry.memoryReservation) {
        if (quota_ != nullptr)
            quota_->release(worker);
        return false;
    }
    entry.workerTempBytes = worker;
    entry.residentPcmBytes = request.residentPcmBytes;
    entry.residentTimelineBytes = request.residentTimelineBytes;
    entry.aggregateBytes = requestAggregate;
    entry.diskCacheBytes = request.diskCacheBytes;
    entry.diskReservation = std::move(diskReservation);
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
        (requestValue.voicePolicy &&
         (!requestValue.renderFunction || requestValue.voiceDecisionBytes == 0 ||
          (requestValue.requiredStreams & M5ModulationStream) == 0)) ||
        (!requestValue.voicePolicy && requestValue.voiceDecisionBytes != 0) ||
        nextGeneration_ == std::numeric_limits<std::uint64_t>::max())
        return RequestResult::Invalid;
    if (requested_.valid() && identity.request < requested_.request)
        return RequestResult::Coalesced;
    if (const auto *existing = find(identity);
        existing != nullptr &&
        (existing->state == State::Ready || existing->state == State::Active ||
         existing->state == State::Pending || existing->state == State::Rendering)) {
        requested_ = identity;
        state_ = existing->state;
        return RequestResult::Coalesced;
    }
    if (const auto *existing = find(identity);
        existing != nullptr && (!existing->workerStopped || existing->callbackReadOutstanding))
        return RequestResult::Coalesced;

    M5RenderWorker::RenderFunction renderFunction;
    try {
        renderFunction = requestValue.renderFunction;
    } catch (...) {
        requested_ = identity;
        state_ = State::ResourceLimited;
        return RequestResult::ResourceLimited;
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

    // A newer request supersedes every non-active older entry.  Cancellation
    // is cooperative: releaseEntry below can run only after the worker has
    // emitted its generation-specific stopped barrier.
    for (std::size_t i = 0; i < capacity_; ++i) {
        auto &entry = entries_[i];
        if (entry.bundle == nullptr || entry.state == State::Active ||
            entry.published.identity == identity)
            continue;
        if (entry.published.identity.request < identity.request) {
            cancelWorker(entry);
            entry.bundle->cancel();
            entry.state = State::Cancelled;
        }
    }

    // A cancellation of a pending worker item produces a stopped barrier
    // synchronously in M5RenderWorker::cancel().  It is still consumed by
    // advance(), which keeps all entry transitions on this control thread.
    for (std::size_t i = 0; i < capacity_; ++i) {
        auto &entry = entries_[i];
        if (entry.bundle != nullptr && entry.state == State::Cancelled &&
            !entry.callbackReadOutstanding && entry.workerStopped)
            static_cast<void>(releaseEntry(entry));
    }
    auto *entry = findFree();
    if (entry == nullptr) {
        requested_ = identity;
        state_ = State::Deferred;
        return RequestResult::Backpressured;
    }
    if (!reserve(requestValue, *entry)) {
        requested_ = identity;
        state_ = State::ResourceLimited;
        return RequestResult::ResourceLimited;
    }
    std::unique_ptr<M5RenderBundle> bundle;
    try {
        bundle = std::make_unique<M5RenderBundle>(identity, requestValue.requiredStreams,
                                                  requestValue.startSample, requestValue.endSample);
    } catch (...) {
        if (quota_ != nullptr && entry->workerTempBytes != 0)
            quota_->release(entry->workerTempBytes);
        *entry = Entry{};
        requested_ = identity;
        state_ = State::ResourceLimited;
        return RequestResult::ResourceLimited;
    }
    entry->bundle = std::move(bundle);
    entry->published.identity = identity;
    entry->published.requiredStreams = requestValue.requiredStreams;
    entry->published.startSample = requestValue.startSample;
    entry->published.endSample = requestValue.endSample;
    entry->published.generation = nextGeneration_++;
    entry->published.valid = true;
    entry->generation = entry->published.generation;
    entry->state = State::Pending;
    entry->workerStopped = false;
    entry->renderFunction = std::move(renderFunction);
    entry->sourcePcm = requestValue.sourcePcm;
    entry->vocalPcm = requestValue.vocalPcm;
    entry->keysPcm = requestValue.keysPcm;
    entry->keysSendPcm = requestValue.keysSendPcm;
    entry->tuneKeys = requestValue.tuneKeys;
    entry->engineEpoch = requestValue.engineEpoch;
    entry->projectProvenance = requestValue.projectProvenance;
    entry->cacheRoot = requestValue.cacheRoot;
    entry->backings = requestValue.backings;
    entry->preparationLimit = requestValue.preparationLimit;
    entry->tuner = requestValue.tuner;
    entry->keysTail = requestValue.keysTail;
    entry->voicePolicy = requestValue.voicePolicy;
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

    if (entry->renderFunction) {
        try {
            if (worker_ == nullptr) {
                const auto allocator = entry->memoryReservation->metadataAllocator();
                worker_ = std::allocate_shared<M5RenderWorker>(allocator, 32, allocator);
            }
        } catch (...) {
            entry->state = state_ = State::ResourceLimited;
            entry->workerStopped = true;
            static_cast<void>(releaseEntry(*entry));
            return false;
        }
        static_cast<void>(submit(*entry));
        return state_ == State::Rendering;
    }
    return true;
}

std::size_t M5RenderCoordinator::advance() noexcept {
    Reclamation reclamation;
    return advance(reclamation);
}

std::size_t M5RenderCoordinator::advance(Reclamation &reclamation) noexcept {
    std::size_t processed = 0;
    auto &events = reclamation.events_;
    const bool idle = worker_ && worker_->takeEvents(events);
    // Reclaim the idle thread before releasing its last workspace reservation.
    // No producer can submit between takeEvents and this reset.
    if (idle && std::none_of(entries_.begin(), entries_.begin() + capacity_, [](const auto &entry) {
            return entry.state == State::Rendering && !entry.submitted && entry.renderFunction;
        }))
        worker_.reset();
    for (std::size_t i = 0; i < events.completionCount; ++i) {
        static_cast<void>(acceptWorkerCompletion(events.completions[i]));
        ++processed;
    }
    for (std::size_t i = 0; i < events.stoppedCount; ++i) {
        const auto &stopped = events.stopped[i];
        if (auto *entry = find(stopped.identity);
            entry != nullptr && entry->generation == stopped.requestGeneration) {
            if (entry->state == State::Rendering) {
                entry->bundle->fail();
                entry->state = State::Failed;
                if (stopped.identity == requested_)
                    state_ = State::Failed;
            }
            entry->submitted = false;
            static_cast<void>(acknowledgeWorkerStopped(*entry, &reclamation));
        }
        ++processed;
    }

    // A latest-wins request can be admitted while the cancelled predecessor
    // is still unwinding.  Retry the one bounded submission slot after all
    // available stop barriers have been consumed.
    for (std::size_t i = 0; i < capacity_; ++i) {
        auto &entry = entries_[i];
        if (entry.bundle == nullptr)
            continue;
        if (entry.state == State::Cancelled || (entry.state == State::Stale && i != retiringIndex_))
            static_cast<void>(releaseEntry(entry, &reclamation));
        else if (worker_ != nullptr && entry.state == State::Rendering && !entry.submitted &&
                 entry.renderFunction && submit(entry))
            ++processed;
    }
    return processed;
}

bool M5RenderCoordinator::submit(Entry &entry) noexcept {
    const auto &published = entry.published;
    M5RenderWorkRequest work{published.identity,
                             entry.generation,
                             published.requiredStreams,
                             published.startSample,
                             published.endSample,
                             published.identity.sampleRate,
                             entry.sourcePcm,
                             {entry.workerTempBytes, entry.residentPcmBytes,
                              entry.residentTimelineBytes, entry.aggregateBytes,
                              entry.diskCacheBytes},
                             entry.vocalPcm,
                             entry.keysPcm,
                             entry.keysSendPcm,
                             entry.tuneKeys,
                             entry.engineEpoch,
                             entry.projectProvenance,
                             entry.diskReservation,
                             entry.memoryReservation,
                             entry.cacheRoot,
                             entry.backings,
                             entry.preparationLimit,
                             entry.tuner,
                             entry.keysTail,
                             entry.voicePolicy,
                             entry.voiceDecisionReservation};
    try {
        entry.submitted = worker_->submit(std::move(work), entry.renderFunction);
        if (entry.submitted)
            entry.voiceDecisionReservation.reset();
        return entry.submitted;
    } catch (...) {
        if (published.identity == requested_)
            state_ = State::ResourceLimited;
        entry.workerStopped = true;
        static_cast<void>(releaseEntry(entry));
        return true;
    }
}

bool M5RenderCoordinator::acceptCompletion(M5StreamCompletion completion) noexcept {
    return acceptWorkerCompletion(completion);
}

bool M5RenderCoordinator::acceptWorkerCompletion(M5StreamCompletion &completion) noexcept {
    auto *entry = find(completion.identity);
    if (entry == nullptr || entry->state != State::Rendering || completion.identity != requested_ ||
        completion.requestGeneration != entry->generation)
        return false;
    if (completion.status == M5CompletionStatus::Cancelled) {
        entry->bundle->cancel();
        entry->state = State::Cancelled;
        if (completion.identity == requested_)
            state_ = State::Cancelled;
        return true;
    }
    if (completion.status == M5CompletionStatus::Failed ||
        completion.status == M5CompletionStatus::ResourceLimited) {
        entry->bundle->fail();
        entry->state = completion.status == M5CompletionStatus::ResourceLimited
                           ? State::ResourceLimited
                           : State::Failed;
        if (completion.identity == requested_)
            state_ = entry->state;
        return true;
    }
    if (entry->renderFunction) {
        const auto *pcm = dynamic_cast<const M5PcmResource *>(completion.resource.get());
        const auto *timeline = dynamic_cast<const M5TimelineResource *>(completion.resource.get());
        if ((!pcm && !timeline) || (pcm && pcm->residentGeneration() != entry->generation) ||
            (timeline && timeline->residentGeneration() != entry->generation))
            return false;
        if (completion.stream == M5RenderStream::Modulation &&
            (timeline && timeline->voiceDecisions()) != static_cast<bool>(entry->voicePolicy))
            return false;
    }
    auto *resource = completion.resource.get();
    if (!entry->bundle->acceptRetainingRejected(completion))
        return false;
    resource->diskReservation_ = entry->diskReservation;
    resource->memoryReservation_ = entry->memoryReservation;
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
    cancelWorker(*entry);
    entry->bundle->fail();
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
    cancelWorker(*entry);
    entry->bundle->cancel();
    entry->state = State::Cancelled;
    if (identity == requested_)
        state_ = State::Cancelled;
    static_cast<void>(releaseEntry(*entry));
    return true;
}

bool M5RenderCoordinator::invalidateRequested() noexcept {
    auto *entry = find(requested_);
    if (entry == nullptr || entry->state == State::Active)
        return false;
    cancelWorker(*entry);
    entry->bundle->cancel();
    entry->state = state_ = State::Cancelled;
    return true;
}

void M5RenderCoordinator::stopWorker() noexcept {
    if (worker_)
        worker_->stop();
}

bool M5RenderCoordinator::acknowledgeWorkerStopped(const M5RenderIdentity &identity,
                                                   std::uint64_t requestGeneration) noexcept {
    auto *entry = find(identity);
    return entry != nullptr && entry->generation == requestGeneration &&
           acknowledgeWorkerStopped(*entry, nullptr);
}

bool M5RenderCoordinator::acknowledgeWorkerStopped(Entry &value,
                                                   Reclamation *reclamation) noexcept {
    auto *entry = &value;
    if (entry->submitted || entry->workerStopped)
        return false;
    entry->workerStopped = true;
    entry->sourcePcm.reset();
    entry->vocalPcm.reset();
    entry->keysPcm.reset();
    entry->projectProvenance.reset();
    entry->cacheRoot.reset();
    entry->backings = {};
    entry->renderFunction = {};
    // The stop barrier follows destruction of the worker's request and workspace.
    entry->workerReservation.reset();
    if (quota_ != nullptr && entry->workerTempBytes != 0)
        quota_->release(entry->workerTempBytes);
    entry->workerTempBytes = 0;
    // Deactivation clears both callback slots. Ordinary retirement still uses reclaimRetired().
    const bool detached = entry->state == State::Stale &&
                          retiringIndex_ != static_cast<std::size_t>(entry - entries_.data());
    if (entry->state == State::Cancelled || entry->state == State::Failed ||
        entry->state == State::ResourceLimited || detached ||
        entry->bundle->readiness() == M5RenderBundle::Readiness::Stale)
        static_cast<void>(releaseEntry(*entry, reclamation));
    return true;
}

bool M5RenderCoordinator::waitForWorkerStoppedForTest(const M5RenderIdentity &identity,
                                                      std::uint64_t generation) {
    return worker_ != nullptr && worker_->waitForStoppedForTest(identity, generation);
}

void M5RenderCoordinator::cancelWorker(Entry &entry) noexcept {
    if (entry.submitted)
        static_cast<void>(worker_->cancel(entry.published.identity, entry.generation));
    else if (entry.renderFunction)
        entry.workerStopped = true;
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

bool M5RenderCoordinator::deactivateAtStoppedBoundary(bool keepRequestedReady) noexcept {
    for (const auto index : {activeIndex_, retiringIndex_}) {
        if (index == kNoIndex)
            continue;
        auto &entry = entries_[index];
        entry.callbackReadOutstanding = false;
        if (keepRequestedReady && index == activeIndex_ && state_ == State::Active &&
            entry.published.identity == requested_) {
            entry.state = state_ = State::Ready;
        } else {
            entry.state = State::Stale;
            if (!keepRequestedReady)
                static_cast<void>(releaseEntry(entry));
        }
    }
    activeIndex_ = kNoIndex;
    retiringIndex_ = kNoIndex;
    active_ = {};
    activeConfig_ = {};
    activeConfigValid_ = false;
    // Keep the request watermark and any newer request's state intact.
    if (state_ == State::Active)
        state_ = State::Disabled;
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
    return retiringIndex_ != kNoIndex && releaseEntry(entries_[retiringIndex_]);
}

bool M5RenderCoordinator::activateConfiguration(const M5RenderIdentity &identity,
                                                const M5SignalPathConfig &config) noexcept {
    if (activeIndex_ == kNoIndex || entries_[activeIndex_].state != State::Active ||
        entries_[activeIndex_].published.identity != identity || !config.enabled ||
        (config.sampleRate != 44100 && config.sampleRate != 48000) ||
        config.sampleRate != identity.sampleRate || config.projectSample < 0)
        return false;
    activeConfig_ = config;
    activeConfigValid_ = true;
    return true;
}

const M5RenderCoordinator::PublishedBundle *M5RenderCoordinator::activeBundle() const noexcept {
    return activeIndex_ == kNoIndex ? nullptr : &entries_[activeIndex_].published;
}

const M5RenderCoordinator::PublishedBundle *M5RenderCoordinator::requestedBundle() const noexcept {
    const auto *entry = find(requested_);
    return entry != nullptr && entry->state != State::Stale ? &entry->published : nullptr;
}

const M5RenderBundle *M5RenderCoordinator::activeResources() const noexcept {
    return activeIndex_ == kNoIndex ? nullptr : entries_[activeIndex_].bundle.get();
}

const M5RenderBundle *M5RenderCoordinator::readyResources() const noexcept {
    const auto *entry = find(requested_);
    return entry != nullptr && entry->state == State::Ready ? entry->bundle.get() : nullptr;
}

} // namespace dsp::m5
