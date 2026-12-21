#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/SignalPath.h"
#include "dsp/m5/M5RenderWorker.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace {
using namespace dsp::m5;

M5RenderIdentity identity(std::uint64_t request) {
    M5RenderIdentity result{};
    result.project = 1;
    result.sourceRevision = 2;
    result.settingsRevision = 3;
    result.request = request;
    result.startSample = 0;
    result.endSample = 4096;
    return result;
}

M5RenderCoordinator::Request request(std::uint64_t requestNumber,
                                     std::uint32_t streams = M5PcmStream,
                                     std::uint64_t reservation = 100) {
    return {.identity = identity(requestNumber),
            .requiredStreams = streams,
            .startSample = 0,
            .endSample = 4096,
            .reservationBytes = reservation,
            .workerTempBytes = 0,
            .residentPcmBytes = 0,
            .residentTimelineBytes = 0,
            .diskCacheBytes = 0,
            .sourcePcm = nullptr,
            .renderFunction = {}};
}

std::unique_ptr<M5FinalizedResource> resource(M5RenderStream stream, std::uint64_t dependency = 0) {
    M5FinalizedResource::Metadata metadata{};
    metadata.stream = stream;
    metadata.dependencyIdentity = dependency;
    metadata.sampleRate = 48000;
    metadata.startSample = 0;
    metadata.endSample = 4096;
    metadata.residentBytes = 1;
    return std::make_unique<M5MemoryResource>(metadata, std::vector<std::byte>(1));
}

M5StreamCompletion completion(const M5RenderIdentity &id, std::uint64_t generation,
                              M5RenderStream stream, std::uint64_t dependency = 0) {
    M5StreamCompletion result{};
    result.identity = id;
    result.requestGeneration = generation;
    result.stream = stream;
    result.dependencyIdentity = dependency;
    result.sampleRate = 48000;
    result.startSample = 0;
    result.endSample = 4096;
    result.status = M5CompletionStatus::Ready;
    result.resource = resource(stream, dependency);
    return result;
}

void start(M5RenderCoordinator &coordinator, const M5RenderIdentity &id) {
    ASSERT_TRUE(coordinator.beginRendering(id));
}

TEST(M5RenderCoordinatorTest, A_TypedCompletionsRequireEveryDistinctFinalizedStream) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto id = identity(1);
    ASSERT_EQ(coordinator.request(request(1, M5PcmStream | M5ModulationStream)),
              M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, id);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(id, 1, M5RenderStream::Pcm)));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Rendering);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(id, 1, M5RenderStream::Modulation)));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Ready);
    EXPECT_EQ(coordinator.activeResources(), nullptr);
}

TEST(M5RenderCoordinatorTest, B_DuplicateUnexpectedAndCountOnlyCompletionsAreRejected) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto id = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, id);
    EXPECT_FALSE(coordinator.completeStream(id));
    ASSERT_TRUE(coordinator.acceptCompletion(completion(id, 1, M5RenderStream::Pcm)));
    EXPECT_FALSE(coordinator.acceptCompletion(completion(id, 1, M5RenderStream::Pcm)));
    EXPECT_FALSE(coordinator.acceptCompletion(completion(id, 1, M5RenderStream::Modulation)));
}

TEST(M5RenderCoordinatorTest, ExportPinsDiskReservationUntilFinalRelease) {
    M5RenderCoordinator::ResourceBudget budget;
    budget.diskCache = 100;
    const auto ledger = std::make_shared<dsp::m5::M5DiskReservation::Ledger>(0);
    auto owner = std::make_unique<M5RenderCoordinator>(nullptr, 2, 1, budget, ledger);
    auto &coordinator = *owner;
    auto first = request(1);
    first.diskCacheBytes = 70;
    ASSERT_EQ(coordinator.request(first), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, first.identity);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(first.identity, 1, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(first.identity, 1));
    auto pin = coordinator.readyResources()->sharedResource(M5RenderStream::Pcm);
    auto secondPin = pin;
    ASSERT_TRUE(coordinator.invalidateRequested());
    coordinator.advance();
    EXPECT_EQ(coordinator.residentBundleCount(), 0u);
    EXPECT_EQ(coordinator.diskCacheBytes(), 70u);
    auto next = request(2);
    next.diskCacheBytes = 40;
    EXPECT_EQ(coordinator.request(next), M5RenderCoordinator::RequestResult::ResourceLimited);
    owner.reset();
    M5RenderCoordinator reopened(nullptr, 2, 1, budget, ledger);
    EXPECT_EQ(reopened.request(next), M5RenderCoordinator::RequestResult::ResourceLimited);
    pin.reset();
    EXPECT_EQ(reopened.diskCacheBytes(), 70u);
    secondPin.reset();
    EXPECT_EQ(reopened.diskCacheBytes(), 0u);
    EXPECT_EQ(reopened.request(next), M5RenderCoordinator::RequestResult::Accepted);
}

TEST(M5RenderCoordinatorTest, ProductionLimitsIncludeDeferredLiveResources) {
    using Result = M5RenderCoordinator::RequestResult;
    const auto disk = std::make_shared<M5DiskReservation::Ledger>(0);
    const auto memory = std::make_shared<M5MemoryReservation::Ledger>();
    auto first = request(1, M5PcmStream, M5RenderBudget::kWorkerTemp);
    first.residentPcmBytes = M5RenderBudget::kResidentPcm;
    first.residentTimelineBytes = M5RenderBudget::kResidentTimeline;
    first.diskCacheBytes = M5RenderBudget::kDiskCache - 1;
    std::shared_ptr<const M5FinalizedResource> pin;
    {
        M5RenderCoordinator coordinator(nullptr, 2, 1, {}, disk, memory);
        ASSERT_EQ(coordinator.request(first), Result::Accepted);
        ASSERT_TRUE(coordinator.beginRendering(first.identity));
        ASSERT_TRUE(
            coordinator.acceptCompletion(completion(first.identity, 1, M5RenderStream::Pcm)));
        ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(first.identity, 1));
        ASSERT_NE(coordinator.readyResources(), nullptr);
        pin = coordinator.readyResources()->sharedResource(M5RenderStream::Pcm);
    }
    auto otherPin = pin;
    M5RenderCoordinator replacement(nullptr, 2, 1, {}, disk, memory);
    const auto pinned = replacement.memoryUsage();
    const auto resident = M5RenderBudget::kResidentPcm + M5RenderBudget::kResidentTimeline;
    EXPECT_EQ(pinned.aggregate, resident);
    EXPECT_EQ(pinned.worker, 0u);
    EXPECT_EQ(pinned.pcm, M5RenderBudget::kResidentPcm);
    EXPECT_EQ(pinned.timeline, M5RenderBudget::kResidentTimeline);
    RecordProperty("pinned_worker_bytes", std::to_string(pinned.worker));
    RecordProperty("pinned_pcm_bytes", std::to_string(pinned.pcm));
    RecordProperty("pinned_timeline_bytes", std::to_string(pinned.timeline));
    RecordProperty("pinned_disk_bytes", std::to_string(replacement.diskCacheBytes()));
    auto next = request(2, M5PcmStream, 0);
    next.diskCacheBytes = 2;
    EXPECT_EQ(replacement.request(next), Result::ResourceLimited);
    next.diskCacheBytes = 1;
    for (auto category : {&M5RenderCoordinator::Request::residentPcmBytes,
                          &M5RenderCoordinator::Request::residentTimelineBytes}) {
        next.*category = 1;
        EXPECT_EQ(replacement.request(next), Result::ResourceLimited);
        EXPECT_EQ(replacement.diskCacheBytes(), first.diskCacheBytes);
        next.*category = 0;
    }
    next.workerTempBytes = M5RenderBudget::kWorkerTemp;
    ASSERT_EQ(replacement.request(next), Result::Accepted);
    EXPECT_EQ(replacement.diskCacheBytes(), M5RenderBudget::kDiskCache);
    RecordProperty("admitted_disk_bytes", std::to_string(replacement.diskCacheBytes()));
    ASSERT_TRUE(replacement.fail(next.identity));
    ASSERT_TRUE(replacement.acknowledgeWorkerStopped(next.identity, 1));
    EXPECT_EQ(replacement.diskCacheBytes(), first.diskCacheBytes);
    pin.reset();
    EXPECT_EQ(replacement.aggregateBytes(), resident);
    otherPin.reset();
    EXPECT_EQ(replacement.aggregateBytes(), 0u);
    EXPECT_EQ(replacement.diskCacheBytes(), 0u);
    EXPECT_EQ(replacement.memoryUsage().peakAggregate, M5RenderBudget::kAggregate);
    next.diskCacheBytes = M5RenderBudget::kDiskCache;
    ASSERT_EQ(replacement.request(next), Result::Accepted);
    ASSERT_TRUE(replacement.cancel(next.identity));
    ASSERT_TRUE(replacement.acknowledgeWorkerStopped(next.identity, 2));
    RecordProperty("production_disk_limit_bytes", std::to_string(M5RenderBudget::kDiskCache));
    RecordProperty("peak_reserved_bytes", std::to_string(replacement.memoryUsage().peakAggregate));
    EXPECT_EQ(replacement.diskCacheBytes(), 0u);
}

TEST(M5RenderCoordinatorTest, FailedCacheRemovalRetainsQuotaUntilRetrySucceeds) {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() /
                      ("m5-cleanup-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(fs::create_directory(root));
    struct RemoveRoot {
        fs::path path;
        ~RemoveRoot() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup{root};

    const auto parent = root / "cache";
    const auto hidden = root / "temporarily-unreachable";
    ASSERT_TRUE(fs::create_directory(parent));
    const auto ledger = std::make_shared<M5DiskReservation::Ledger>(0);
    auto reservation =
        M5DiskReservation::acquire(ledger, M5RenderBudget::kDiskCache, M5RenderBudget::kDiskCache);
    ASSERT_TRUE(reservation);
    auto directory = std::make_unique<M5CacheDirectory>(parent / "generation", reservation);
    ASSERT_TRUE(directory->create());
    ASSERT_TRUE(std::ofstream(directory->path() / "stream") << "cache payload");
    fs::rename(parent, hidden);
    // A loop in a parent component makes removal fail independently of file permissions.
    fs::create_directory_symlink(parent.filename(), parent);
    directory.reset();
    reservation.reset();

    EXPECT_TRUE(fs::is_regular_file(hidden / "generation" / "stream"));
    M5RenderCoordinator replacement(nullptr, 2, 1, {}, ledger);
    auto next = request(1);
    next.diskCacheBytes = 1;
    EXPECT_EQ(replacement.request(next), M5RenderCoordinator::RequestResult::ResourceLimited);
    EXPECT_EQ(replacement.diskCacheBytes(), M5RenderBudget::kDiskCache);

    ASSERT_TRUE(fs::remove(parent));
    fs::rename(hidden, parent);
    EXPECT_EQ(replacement.request(next), M5RenderCoordinator::RequestResult::Accepted);
    EXPECT_FALSE(fs::exists(parent / "generation"));
    EXPECT_EQ(replacement.diskCacheBytes(), 1u);
}

TEST(M5RenderCoordinatorTest, C_StaleGenerationCannotCompleteReusedIdentity) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto id = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, id);
    EXPECT_FALSE(coordinator.acceptCompletion(completion(id, 2, M5RenderStream::Pcm)));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Rendering);
}

TEST(M5RenderCoordinatorTest, D_LatestWinsDoesNotReleaseReservationBeforeWorkerStops) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto id = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, id);
    ASSERT_TRUE(coordinator.cancel(id));
    EXPECT_EQ(quota.used(), 100u);
    EXPECT_FALSE(coordinator.request(request(2, M5PcmStream, 950)) ==
                 M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(id, 1));
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_EQ(coordinator.request(request(2, M5PcmStream, 950)),
              M5RenderCoordinator::RequestResult::Accepted);
}

TEST(M5RenderCoordinatorTest, E_OverflowNeverReusesGeneration) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 1, std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Invalid);
}

TEST(M5RenderCoordinatorTest, F_CategoryAndAggregateBudgetsRejectWithoutPartialAdmission) {
    M5Quota quota(1ull << 30);
    M5RenderCoordinator::ResourceBudget budget{};
    budget.workerTemp = 10;
    budget.residentPcm = 10;
    budget.residentTimeline = 10;
    budget.aggregate = 20;
    budget.diskCache = 10;
    M5RenderCoordinator coordinator(&quota, 2, 1, budget);
    auto tooMuch = request(1, M5PcmStream, 1);
    tooMuch.workerTempBytes = 8;
    tooMuch.residentPcmBytes = 8;
    tooMuch.residentTimelineBytes = 8;
    EXPECT_EQ(coordinator.request(tooMuch), M5RenderCoordinator::RequestResult::ResourceLimited);
    EXPECT_EQ(coordinator.workerTempBytes(), 0u);
    EXPECT_EQ(coordinator.residentPcmBytes(), 0u);
    EXPECT_EQ(coordinator.residentTimelineBytes(), 0u);
}

TEST(M5RenderCoordinatorTest, StoppedValidationScratchRollsBackOnReleaseAndRejection) {
    constexpr std::uint64_t scratchBytes = 64 * 1024;
    auto ledger = std::make_shared<M5MemoryReservation::Ledger>();
    M5RenderBudget budget;
    budget.workerTemp = scratchBytes;
    M5RenderCoordinator coordinator(nullptr, 2, 1, budget, {}, ledger);
    const auto initial = ledger->usage();
    {
        const auto scratch = coordinator.reserveScratch(scratchBytes);
        ASSERT_TRUE(scratch.worker);
        const auto charged = ledger->usage();
        EXPECT_EQ(charged.worker - initial.worker, scratchBytes);
        EXPECT_FALSE(coordinator.reserveScratch(1).worker);
        EXPECT_EQ(ledger->usage().aggregate, charged.aggregate);
    }
    EXPECT_EQ(ledger->usage().aggregate, initial.aggregate);
}

TEST(M5RenderCoordinatorTest, G_ActivationRetiresOnlyAfterGenerationSpecificAcknowledgement) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto first = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, first);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(first, 1, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(first, 1));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(first));
    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    const auto second = identity(2);
    start(coordinator, second);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(second, 2, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(second, 2));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(second));
    EXPECT_FALSE(coordinator.acknowledgeActiveRead(first, 2));
    EXPECT_FALSE(coordinator.reclaimRetired());
    ASSERT_TRUE(coordinator.acknowledgeActiveRead(first, 1));
    ASSERT_TRUE(coordinator.reclaimRetired());
    EXPECT_EQ(coordinator.residentBundleCount(), 1u);
}

TEST(M5RenderCoordinatorTest, H_WorkerHasOnePendingSlotAndCooperativeStopBarrier) {
    M5RenderWorkRequest first{};
    first.identity = identity(1);
    first.requestGeneration = 1;
    first.sampleRate = 48000;
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false;
    bool release = false;
    M5RenderWorker worker(4);
    ASSERT_TRUE(
        worker.submit(first, [&](const M5RenderWorkRequest &, const std::atomic_bool &cancel,
                                 M5RenderWorker::CompletionSink) {
            std::unique_lock lock(mutex);
            entered = true;
            condition.notify_one();
            condition.wait(lock, [&] { return release || cancel.load(std::memory_order_acquire); });
        }));
    {
        std::unique_lock lock(mutex);
        condition.wait(lock, [&] { return entered; });
    }
    M5RenderWorkRequest second = first;
    second.identity = identity(2);
    second.requestGeneration = 2;
    const auto render = [](const M5RenderWorkRequest &, const std::atomic_bool &,
                           M5RenderWorker::CompletionSink) {};
    EXPECT_TRUE(worker.submit(second, render));
    M5RenderWorkRequest third = second;
    third.identity = identity(3);
    third.requestGeneration = 3;
    EXPECT_FALSE(worker.submit(third, render));
    EXPECT_TRUE(worker.cancel(second.identity, second.requestGeneration));
    EXPECT_TRUE(worker.waitForStoppedForTest(second.identity, second.requestGeneration));
    EXPECT_FALSE(worker.waitForStoppedForTest(second.identity, first.requestGeneration));
    EXPECT_FALSE(worker.waitForStoppedForTest(third.identity, second.requestGeneration));

    // The active render needs one of the 32 stopped slots. Fill the other
    // slots with pending cancellations while the worker is still held.
    for (std::uint64_t generation = 3; generation <= 32; ++generation) {
        second.identity = identity(generation);
        second.requestGeneration = generation;
        EXPECT_TRUE(worker.submit(second, render));
        EXPECT_TRUE(worker.cancel(second.identity, generation));
    }
    EXPECT_FALSE(worker.submit(third, render));
    M5RenderWorker::StoppedWork stopped{};
    EXPECT_TRUE(worker.pollStopped(stopped));
    EXPECT_EQ(stopped.requestGeneration, 2u);
    EXPECT_TRUE(worker.submit(third, render));
    EXPECT_TRUE(worker.cancel(third.identity, third.requestGeneration));
    {
        std::lock_guard lock(mutex);
        release = true;
    }
    condition.notify_one();
    EXPECT_TRUE(worker.waitForStoppedForTest(first.identity, first.requestGeneration));
    worker.stop();
    for (std::uint64_t generation = 3; generation <= 32; ++generation) {
        ASSERT_TRUE(worker.pollStopped(stopped));
        EXPECT_EQ(stopped.requestGeneration, generation);
    }
    ASSERT_TRUE(worker.pollStopped(stopped));
    EXPECT_EQ(stopped.requestGeneration, 3u);
    ASSERT_TRUE(worker.pollStopped(stopped));
    EXPECT_EQ(stopped.requestGeneration, 1u);
    EXPECT_FALSE(worker.pollStopped(stopped));
    EXPECT_FALSE(worker.waitForStoppedForTest(first.identity, first.requestGeneration));
}

TEST(M5RenderCoordinatorTest, LateWorkerStopReleasesRetiringSlotForReuse) {
    M5Quota quota(200);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto first = identity(1);
    const auto second = identity(2);
    const auto third = identity(3);
    for (const auto &id : {first, second}) {
        ASSERT_EQ(coordinator.request(request(id.request)),
                  M5RenderCoordinator::RequestResult::Accepted);
        start(coordinator, id);
        ASSERT_TRUE(coordinator.acceptCompletion(completion(id, id.request, M5RenderStream::Pcm)));
        ASSERT_TRUE(coordinator.activateAtStoppedBoundary(id));
    }
    ASSERT_TRUE(coordinator.acknowledgeActiveRead(first, 1));
    EXPECT_FALSE(coordinator.reclaimRetired());
    EXPECT_FALSE(coordinator.hasReplacementSlot());
    EXPECT_EQ(coordinator.request(request(3)), M5RenderCoordinator::RequestResult::Backpressured);
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Deferred);
    EXPECT_EQ(coordinator.residentBundleCount(), 2u);
    EXPECT_EQ(coordinator.activeIdentity(), second);
    EXPECT_EQ(quota.used(), 200u);
    EXPECT_FALSE(coordinator.acknowledgeWorkerStopped(first, 2));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(first, 1));
    EXPECT_TRUE(coordinator.hasReplacementSlot());
    EXPECT_EQ(quota.used(), 100u);
    ASSERT_EQ(coordinator.request(request(3)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, third);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(third, 3, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(third));
    ASSERT_NE(coordinator.activeBundle(), nullptr);
    EXPECT_EQ(coordinator.activeBundle()->identity, third);
    EXPECT_EQ(quota.used(), 200u);
}

TEST(M5RenderCoordinatorTest, OldReadyFailureAndResourceLimitCannotOverwriteNewReady) {
    M5RenderCoordinator coordinator;
    const auto active = identity(1);
    const auto old = identity(2);
    const auto latest = identity(3);
    using Result = M5RenderCoordinator::RequestResult;
    ASSERT_EQ(coordinator.request(request(1)), Result::Accepted);
    start(coordinator, active);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(active, 1, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(active, 1));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(active));
    ASSERT_EQ(coordinator.request(request(2)), Result::Accepted);
    start(coordinator, old);
    ASSERT_EQ(coordinator.request(request(3)), Result::Backpressured);
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(old, 2));
    ASSERT_EQ(coordinator.request(request(3)), Result::Accepted);
    start(coordinator, latest);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(latest, 3, M5RenderStream::Pcm)));
    for (const auto outcome : {M5CompletionStatus::Ready, M5CompletionStatus::Failed,
                               M5CompletionStatus::ResourceLimited}) {
        auto stale = completion(old, 2, M5RenderStream::Pcm);
        stale.status = outcome;
        EXPECT_FALSE(coordinator.acceptCompletion(std::move(stale)));
        ASSERT_NE(coordinator.readyResources(), nullptr);
        EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Ready);
        EXPECT_EQ(coordinator.requestedBundle()->identity, latest);
        EXPECT_EQ(coordinator.activeIdentity(), active);
    }
}

TEST(M5RenderCoordinatorTest, ConfigurationIsStillCopiedOnlyForActiveCurrentBundle) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto current = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, current);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(current, 1, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(current));
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = false;
    ASSERT_TRUE(coordinator.activateConfiguration(current, config));
    EXPECT_NE(coordinator.activeConfiguration(), nullptr);
    EXPECT_FALSE(coordinator.activateConfiguration(identity(2), config));
}

TEST(M5RenderCoordinatorTest, StoppedDeactivationLeavesNewerReadyBundleIntact) {
    using State = M5RenderCoordinator::State;
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto first = identity(1);
    const auto second = identity(2);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, first);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(first, 1, M5RenderStream::Pcm)));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(first, 1));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(first));
    M5SignalPathConfig config{};
    config.enabled = true;
    ASSERT_TRUE(coordinator.activateConfiguration(first, config));

    auto next = request(2, M5PcmStream | M5ModulationStream);
    next.residentPcmBytes = 20;
    next.residentTimelineBytes = 30;
    ASSERT_EQ(coordinator.request(next), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_NE(coordinator.requestedBundle(), nullptr);
    EXPECT_EQ(coordinator.requestedBundle()->identity, second);
    EXPECT_EQ(coordinator.requestedBundle()->generation, 2u);
    EXPECT_EQ(coordinator.aggregateBytes(), 150u);
    start(coordinator, second);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(second, 2, M5RenderStream::Pcm)));
    EXPECT_EQ(coordinator.readyResources(), nullptr);
    ASSERT_TRUE(coordinator.acceptCompletion(completion(second, 2, M5RenderStream::Modulation)));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(second, 2));
    ASSERT_NE(coordinator.readyResources(), nullptr);

    EXPECT_TRUE(coordinator.deactivateAtStoppedBoundary());
    EXPECT_FALSE(coordinator.activeIdentity().valid());
    EXPECT_EQ(coordinator.activeBundle(), nullptr);
    EXPECT_EQ(coordinator.activeResources(), nullptr);
    EXPECT_EQ(coordinator.activeConfiguration(), nullptr);
    EXPECT_EQ(coordinator.state(), State::Ready);
    EXPECT_EQ(coordinator.residentBundleCount(), 1u);
    EXPECT_EQ(coordinator.aggregateBytes(), 50u);
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(first));
    EXPECT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Coalesced);
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(second));
    EXPECT_EQ(coordinator.readyResources(), nullptr);

    EXPECT_EQ(coordinator.request(request(3, M5PcmStream, 1001)),
              M5RenderCoordinator::RequestResult::ResourceLimited);
    EXPECT_TRUE(coordinator.deactivateAtStoppedBoundary());
    EXPECT_EQ(coordinator.state(), State::ResourceLimited);
    EXPECT_EQ(coordinator.aggregateBytes(), 0u);
}

TEST(M5RenderCoordinatorTest, StoppedDeactivationReclaimsBothEntriesAfterTheirWorkerBarriers) {
    using State = M5RenderCoordinator::State;
    M5Quota quota(200);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto first = identity(1);
    const auto second = identity(2);
    for (const auto &id : {first, second}) {
        ASSERT_EQ(coordinator.request(request(id.request)),
                  M5RenderCoordinator::RequestResult::Accepted);
        start(coordinator, id);
        ASSERT_TRUE(coordinator.acceptCompletion(completion(id, id.request, M5RenderStream::Pcm)));
        ASSERT_TRUE(coordinator.activateAtStoppedBoundary(id));
    }

    EXPECT_TRUE(coordinator.deactivateAtStoppedBoundary());
    EXPECT_TRUE(coordinator.deactivateAtStoppedBoundary());
    EXPECT_EQ(coordinator.state(), State::Disabled);
    EXPECT_EQ(coordinator.requestedIdentity(), second);
    EXPECT_EQ(coordinator.requestedBundle(), nullptr);
    EXPECT_EQ(coordinator.readyResources(), nullptr);
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(first));
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(second));
    EXPECT_EQ(coordinator.residentBundleCount(), 2u);
    EXPECT_EQ(quota.used(), 200u);
    EXPECT_FALSE(coordinator.acknowledgeWorkerStopped(first, 2));
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(first, 1));
    EXPECT_EQ(quota.used(), 100u);
    ASSERT_TRUE(coordinator.acknowledgeWorkerStopped(second, 2));
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_EQ(coordinator.residentBundleCount(), 0u);
    EXPECT_EQ(coordinator.aggregateBytes(), 0u);

    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    start(coordinator, second);
    EXPECT_FALSE(coordinator.acceptCompletion(completion(second, 2, M5RenderStream::Pcm)));
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(second));
    ASSERT_TRUE(coordinator.acceptCompletion(completion(second, 3, M5RenderStream::Pcm)));
    EXPECT_TRUE(coordinator.activateAtStoppedBoundary(second));
}

} // namespace
