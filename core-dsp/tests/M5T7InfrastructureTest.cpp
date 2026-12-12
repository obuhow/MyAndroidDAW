#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5PagePool.h"
#include "dsp/m5/M5Prefetch.h"
#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/M5ResidentReader.h"
#include "dsp/m5/M5TimelineBuilder.h"
#include "dsp/m5/M5TimelineStore.h"

#include "TemporaryPath.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <limits>
#include <vector>

#include <gtest/gtest.h>

using namespace dsp::m5;

TEST(M5T7InfrastructureTest, TimelineRoundTripAndTruncationAreValidated) {
    dsp::test::UniqueTempDirectory temp("m5_timeline");
    const auto path = temp.path() / "timeline.bin";
    M5TimelineStoreConfig cfg{7, 48000, 2048, 512, 2048 + 512, 3, 256};
    std::string error;
    auto store = M5TimelineStore::create(path, cfg, &error);
    ASSERT_TRUE(store.valid()) << error;
    ModulationFrame frame = ModulationFrame::neutral();
    frame.frameIndex = 2048;
    frame.revision = 7;
    frame.validFlags = ModulationFrame::ValidEnvelope;
    ASSERT_TRUE(store.append(frame, &error)) << error;
    ASSERT_TRUE(store.finalize(&error)) << error;
    auto opened = M5TimelineStore::open(path, &error);
    ASSERT_TRUE(opened.valid()) << error;
    ModulationFrame read{};
    EXPECT_EQ(opened.read(0, 7, &read), M5ReadStatus::Ready);
    EXPECT_EQ(read.frameIndex, frame.frameIndex);
    EXPECT_EQ(opened.read(0, 8, &read), M5ReadStatus::Stale);
    std::filesystem::resize_file(path, opened.serializedBytes() - 1);
    EXPECT_FALSE(M5TimelineStore::open(path, &error).valid());
}

TEST(M5T7InfrastructureTest, PcmRoundTripAndIdentityMismatchAreRejected) {
    dsp::test::UniqueTempDirectory temp("m5_pcm");
    M5RenderIdentity id{};
    id.project = 1;
    id.sourceRevision = 2;
    id.request = 3;
    id.startSample = 0;
    id.endSample = 4;
    M5PcmConfig cfg{id, 4, 2, 4096, 0, 4};
    std::string error;
    auto store = M5PcmStore::create(temp.path() / "pcm.bin", cfg, &error);
    ASSERT_TRUE(store.valid()) << error;
    const std::array<float, 8> samples{0, 1, 2, 3, 4, 5, 6, 7};
    ASSERT_TRUE(store.append(samples, &error));
    ASSERT_TRUE(store.finalize(&error));
    auto opened = M5PcmStore::open(temp.path() / "pcm.bin", &error);
    ASSERT_TRUE(opened.valid()) << error;
    std::array<float, 4> output{};
    EXPECT_EQ(opened.read(1, output, id), M5CacheStatus::Ready);
    EXPECT_EQ(output[0], 2.0f);
    id.request = 4;
    EXPECT_EQ(opened.read(1, output, id), M5CacheStatus::Stale);
}

TEST(M5T7InfrastructureTest, BundleCannotPublishPartialStreamsAndQuotaIsChecked) {
    M5RenderIdentity id{};
    id.project = 1;
    id.sourceRevision = 1;
    id.request = 1;
    M5RenderBundle bundle(id, M5PcmStream | M5ModulationStream, 0, 10);
    EXPECT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Pending);
    EXPECT_TRUE(bundle.markStreamComplete());
    EXPECT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Pending);
    EXPECT_TRUE(bundle.markStreamComplete());
    EXPECT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Ready);
    M5Quota quota(10);
    EXPECT_TRUE(quota.reserve(10));
    EXPECT_FALSE(quota.reserve(1));
    quota.release(10);
    EXPECT_TRUE(quota.reserve(1));
}

TEST(M5T7InfrastructureTest, FixedPagePublicationRequiresAcknowledgementBeforeReuse) {
    M5PagePool pool(1, 32);
    auto *slot = pool.tryAcquireFill();
    ASSERT_NE(slot, nullptr);
    ASSERT_TRUE(pool.setMetadata(*slot, 0, 9));
    ASSERT_TRUE(pool.publish(*slot));
    auto *reading = pool.acquirePublished(9);
    ASSERT_EQ(reading, slot);
    EXPECT_EQ(pool.tryAcquireFill(), nullptr);
    ASSERT_TRUE(pool.acknowledge(*slot));
    EXPECT_EQ(pool.tryAcquireFill(), nullptr);
    ASSERT_TRUE(pool.retire(*slot));
    EXPECT_EQ(pool.tryAcquireFill(), slot);
}

namespace {
M5RenderIdentity testIdentity() {
    M5RenderIdentity id{};
    id.project = 11;
    id.sourceRevision = 12;
    id.settingsRevision = 13;
    id.request = 14;
    id.startSample = 0;
    id.endSample = 8;
    id.modulation = 21;
    id.harmonic = 22;
    return id;
}
} // namespace

TEST(M5T7InfrastructureTest, TransactionPublishesOnlyCompleteIdentityValidatedBundle) {
    dsp::test::UniqueTempDirectory temp("m5_transaction");
    auto id = testIdentity();
    M5Quota quota(1024 * 1024);
    std::string error;
    auto tx = M5CacheTransaction::begin(temp.path(), "ready", id, M5PcmStream, quota, 256, &error);
    ASSERT_TRUE(tx.valid()) << error;
    M5PcmConfig config{id, 7, 2, 4, 0, 8};
    auto pcm = M5PcmStore::create(tx.pcmPath(), config, &error);
    ASSERT_TRUE(pcm.valid()) << error;
    const std::array<float, 16> samples{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    ASSERT_TRUE(pcm.append(samples, &error)) << error;
    ASSERT_TRUE(pcm.finalize(&error)) << error;
    EXPECT_FALSE(std::filesystem::exists(tx.finalPath()));
    ASSERT_TRUE(tx.commit(&error)) << error;
    EXPECT_TRUE(std::filesystem::exists(tx.finalPath() / "manifest.bin"));
    M5CacheManifest manifest{};
    EXPECT_TRUE(M5CacheTransaction::readReady(tx.finalPath(), id, &manifest, &error)) << error;
    EXPECT_EQ(manifest.completedStreams, M5PcmStream);
    EXPECT_EQ(quota.used(), 256u);
    auto wrong = id;
    ++wrong.request;
    EXPECT_FALSE(M5CacheTransaction::readReady(tx.finalPath(), wrong, &manifest, &error));
}

TEST(M5T7InfrastructureTest, CancellationAndIncompleteTransactionReleaseQuota) {
    dsp::test::UniqueTempDirectory temp("m5_transaction_cancel");
    auto id = testIdentity();
    M5Quota quota(10);
    std::string error;
    {
        auto tx =
            M5CacheTransaction::begin(temp.path(), "cancelled", id, M5PcmStream, quota, 10, &error);
        ASSERT_TRUE(tx.valid()) << error;
        tx.cancel();
        EXPECT_FALSE(std::filesystem::exists(tx.finalPath()));
    }
    EXPECT_EQ(quota.used(), 0u);
    auto tx = M5CacheTransaction::begin(temp.path(), "missing", id, M5PcmStream, quota, 10, &error);
    ASSERT_TRUE(tx.valid()) << error;
    EXPECT_FALSE(tx.commit(&error));
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_FALSE(std::filesystem::exists(tx.finalPath()));
}

TEST(M5T7InfrastructureTest, ObsoleteRequestCannotReplaceAnEffectiveReadyBundle) {
    dsp::test::UniqueTempDirectory temp("m5_transaction_supersede");
    auto id = testIdentity();
    M5Quota quota(1000);
    std::string error;
    auto first =
        M5CacheTransaction::begin(temp.path(), "effective", id, M5PcmStream, quota, 100, &error);
    ASSERT_TRUE(first.valid()) << error;
    auto pcm = M5PcmStore::create(first.pcmPath(), M5PcmConfig{id, 7, 2, 4, 0, 8}, &error);
    ASSERT_TRUE(pcm.valid()) << error;
    const std::array<float, 16> samples{};
    ASSERT_TRUE(pcm.append(samples, &error));
    ASSERT_TRUE(pcm.finalize(&error));
    ASSERT_TRUE(first.commit(&error)) << error;
    auto newer = id;
    ++newer.request;
    auto late =
        M5CacheTransaction::begin(temp.path(), "effective", newer, M5PcmStream, quota, 100, &error);
    ASSERT_TRUE(late.valid()) << error;
    EXPECT_FALSE(late.commit(&error));
    M5CacheManifest manifest{};
    EXPECT_TRUE(M5CacheTransaction::readReady(temp.path() / "effective", id, &manifest, &error));
    EXPECT_FALSE(
        M5CacheTransaction::readReady(temp.path() / "effective", newer, &manifest, &error));
}

TEST(M5T7InfrastructureTest, SupersededRequestCannotCommitUnderCurrentIdentity) {
    dsp::test::UniqueTempDirectory temp("m5_transaction_current");
    auto oldId = testIdentity();
    auto current = oldId;
    ++current.request;
    M5Quota quota(1000);
    std::string error;
    auto old =
        M5CacheTransaction::begin(temp.path(), "old", oldId, M5PcmStream, quota, 100, &error);
    ASSERT_TRUE(old.valid()) << error;
    EXPECT_FALSE(old.commitIfCurrent(current, &error));
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "old"));
}

TEST(M5T7InfrastructureTest, CompleteManifestRequiresTimelineAndPcmStreams) {
    dsp::test::UniqueTempDirectory temp("m5_transaction_complete");
    auto id = testIdentity();
    M5Quota quota(100000);
    std::string error;
    constexpr std::uint32_t streams = M5PcmStream | M5ModulationStream | M5HarmonicStream;
    auto tx = M5CacheTransaction::begin(temp.path(), "complete", id, streams, quota, 1000, &error);
    ASSERT_TRUE(tx.valid()) << error;
    auto pcm = M5PcmStore::create(tx.pcmPath(), M5PcmConfig{id, 7, 2, 4, 0, 8}, &error);
    ASSERT_TRUE(pcm.valid()) << error;
    const std::array<float, 16> samples{};
    ASSERT_TRUE(pcm.append(samples, &error));
    ASSERT_TRUE(pcm.finalize(&error));
    const M5TimelineStoreConfig timelineConfig{21, 48000, 2048, 512, 8, 1, 2};
    auto modulation = M5TimelineStore::create(tx.modulationPath(), timelineConfig, &error);
    ASSERT_TRUE(modulation.valid()) << error;
    auto harmonicConfig = timelineConfig;
    harmonicConfig.revision = 22;
    auto harmonic = M5TimelineStore::create(tx.harmonicPath(), harmonicConfig, &error);
    ASSERT_TRUE(harmonic.valid()) << error;
    ModulationFrame modulationFrame = ModulationFrame::neutral();
    modulationFrame.revision = 21;
    modulationFrame.frameIndex = 2048;
    HarmonicContextFrame harmonicFrame{};
    harmonicFrame.revision = 22;
    harmonicFrame.frameIndex = 2048;
    ASSERT_TRUE(modulation.append(modulationFrame, &error));
    ASSERT_TRUE(harmonic.append(harmonicFrame, &error));
    ASSERT_TRUE(modulation.finalize(&error));
    ASSERT_TRUE(harmonic.finalize(&error));
    ASSERT_TRUE(tx.commit(&error)) << error;
    M5CacheManifest manifest{};
    ASSERT_TRUE(M5CacheTransaction::readReady(tx.finalPath(), id, &manifest, &error)) << error;
    EXPECT_EQ(manifest.completedStreams, streams);
    EXPECT_EQ(manifest.modulationFrames, 1u);
    EXPECT_EQ(manifest.harmonicFrames, 1u);
}

TEST(M5T7InfrastructureTest, PrefetchFillsResidentPcmAcrossPageBoundaryWithoutReaderIo) {
    dsp::test::UniqueTempDirectory temp("m5_resident_pcm");
    auto id = testIdentity();
    M5PcmConfig config{id, 7, 2, 4, 0, 8};
    std::string error;
    auto store = M5PcmStore::create(temp.path() / "pcm.bin", config, &error);
    ASSERT_TRUE(store.valid()) << error;
    const std::array<float, 16> source{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    ASSERT_TRUE(store.append(source, &error));
    ASSERT_TRUE(store.finalize(&error));
    M5PagePool pool(2, 4 * 2 * sizeof(float));
    M5Prefetch prefetch(2);
    ASSERT_TRUE(prefetch.requestPage(0, 0, 4));
    ASSERT_TRUE(prefetch.requestPage(1, 4, 4));
    EXPECT_EQ(prefetch.service(store, pool, id, 77), M5PrefetchStatus::Ready);
    EXPECT_EQ(prefetch.service(store, pool, id, 77), M5PrefetchStatus::Ready);
    M5ResidentPcmReader reader(&pool, id, 2, 4, 0, 8, 77);
    std::array<float, 12> output{};
    EXPECT_EQ(reader.read(1, output, id), M5CacheStatus::Ready);
    EXPECT_EQ(output[0], 2.0f);
    EXPECT_EQ(output[10], 12.0f);
    auto stale = id;
    ++stale.request;
    EXPECT_EQ(reader.read(1, output, stale), M5CacheStatus::Stale);
    EXPECT_EQ(reader.read(1, output, id), M5CacheStatus::Ready);
}

TEST(M5T7InfrastructureTest, MissingLaterPageIsAllOrNothingAndStaleGenerationIsRejected) {
    dsp::test::UniqueTempDirectory temp("m5_resident_missing");
    auto id = testIdentity();
    M5PcmConfig config{id, 7, 2, 4, 0, 8};
    std::string error;
    auto store = M5PcmStore::create(temp.path() / "pcm.bin", config, &error);
    ASSERT_TRUE(store.valid());
    const std::array<float, 16> source{};
    ASSERT_TRUE(store.append(source, &error));
    ASSERT_TRUE(store.finalize(&error));
    M5PagePool pool(2, 4 * 2 * sizeof(float));
    M5Prefetch prefetch(2);
    ASSERT_TRUE(prefetch.requestPage(0, 0, 4));
    EXPECT_EQ(prefetch.service(store, pool, id, 9), M5PrefetchStatus::Ready);
    M5ResidentPcmReader reader(&pool, id, 2, 4, 0, 8, 9);
    std::array<float, 12> output{};
    output.fill(42.0f);
    EXPECT_EQ(reader.read(1, output, id), M5CacheStatus::Missing);
    EXPECT_TRUE(
        std::all_of(output.begin(), output.end(), [](float value) { return value == 42.0f; }));
    M5Prefetch replacement(1);
    ASSERT_TRUE(replacement.requestPage(1, 4, 4));
    M5Prefetch queue(1);
    ASSERT_TRUE(queue.requestPage(1, 4, 4));
    EXPECT_FALSE(queue.requestPage(2, 8, 4));
}

TEST(M5T7InfrastructureTest,
     ForcedOwnershipInterleavingsRejectPrematureReuseAndObsoletePublication) {
    M5PagePool pool(1, 32);
    auto *slot = pool.tryAcquireFill();
    ASSERT_NE(slot, nullptr);
    ASSERT_TRUE(pool.setMetadata(*slot, 4, 100));
    ASSERT_TRUE(pool.publish(*slot));
    EXPECT_FALSE(pool.tryAcquireFill());
    auto *reading = pool.acquirePublishedPage(4, 100);
    ASSERT_EQ(reading, slot);
    EXPECT_FALSE(pool.tryAcquireFill());
    EXPECT_TRUE(pool.releaseRead(*reading));
    EXPECT_FALSE(pool.retire(*reading));
    EXPECT_TRUE(pool.retirePublished(*reading));
    EXPECT_TRUE(pool.retire(*reading));
    auto *replacement = pool.tryAcquireFill();
    ASSERT_EQ(replacement, slot);
    ASSERT_TRUE(pool.setMetadata(*replacement, 4, 101));
    ASSERT_TRUE(pool.publish(*replacement));
    EXPECT_EQ(pool.acquirePublishedPage(4, 100), nullptr);
    EXPECT_NE(pool.acquirePublishedPage(4, 101), nullptr);
}

TEST(M5T7InfrastructureTest, GenerationExhaustionAndZeroIdentityAreRejected) {
    std::uint64_t next = 0;
    EXPECT_TRUE(M5PagePool::nextGeneration(1, &next));
    EXPECT_EQ(next, 2u);
    EXPECT_FALSE(M5PagePool::nextGeneration(0, &next));
    EXPECT_FALSE(M5PagePool::nextGeneration(std::numeric_limits<std::uint64_t>::max(), &next));
    M5PagePool pool(1, 8);
    auto *slot = pool.tryAcquireFill();
    ASSERT_NE(slot, nullptr);
    EXPECT_FALSE(pool.setMetadata(*slot, 0, 0));
    EXPECT_TRUE(pool.abortFill(*slot));
}

TEST(M5T7InfrastructureTest, IncrementalBuilderCallsProducerPerFrameAcrossPageBoundaries) {
    dsp::test::UniqueTempDirectory temp("m5_builder");
    M5TimelineStoreConfig config{31, 48000, 2048, 512, 2048 + 512 * 513, 4, 256};
    std::string error;
    auto store = M5TimelineStore::create(temp.path() / "timeline.bin", config, &error);
    ASSERT_TRUE(store.valid()) << error;
    std::uint64_t calls = 0;
    ASSERT_TRUE(M5TimelineBuilder::buildModulation(
        store, 513,
        [&](std::uint64_t index, ModulationFrame &frame) {
            ++calls;
            frame = ModulationFrame::neutral();
            frame.frameIndex = 2048 + static_cast<std::int64_t>(index) * 512;
            frame.revision = 31;
            frame.freqHz = static_cast<float>(index);
            return true;
        },
        &error))
        << error;
    EXPECT_EQ(calls, 513u);
    EXPECT_EQ(store.frameCount(), 513u);
    auto opened = M5TimelineStore::open(temp.path() / "timeline.bin", &error);
    ASSERT_TRUE(opened.valid()) << error;
    ModulationFrame frame{};
    EXPECT_EQ(opened.read(512, 31, &frame), M5ReadStatus::Ready);
    EXPECT_EQ(frame.freqHz, 512.0f);
}

TEST(M5T7InfrastructureTest, ResidentTimelineReaderIsCausalAndUsesPublishedPagesOnly) {
    dsp::test::UniqueTempDirectory temp("m5_resident_timeline");
    M5TimelineStoreConfig config{41, 48000, 2048, 512, 2048 + 512 * 3, 5, 2};
    std::string error;
    auto store = M5TimelineStore::create(temp.path() / "modulation.bin", config, &error);
    ASSERT_TRUE(store.valid()) << error;
    for (std::uint64_t index = 0; index < 3; ++index) {
        ModulationFrame frame = ModulationFrame::neutral();
        frame.frameIndex = 2048 + static_cast<std::int64_t>(index) * 512;
        frame.revision = 41;
        frame.freqHz = 100.0f + static_cast<float>(index);
        ASSERT_TRUE(store.append(frame, &error)) << error;
    }
    ASSERT_TRUE(store.finalize(&error)) << error;
    M5PagePool pool(2, 2 * sizeof(ModulationFrame));
    M5Prefetch worker(2);
    ASSERT_TRUE(worker.requestPage(0, 0, 2));
    ASSERT_TRUE(worker.requestPage(1, 2, 1));
    EXPECT_EQ(worker.service(store, pool, 41, true, 55), M5PrefetchStatus::Ready);
    EXPECT_EQ(worker.service(store, pool, 41, true, 55), M5PrefetchStatus::Ready);
    M5ResidentTimelineReader reader(&pool, config, 3, true, 55);
    ModulationFrame frame{};
    EXPECT_EQ(reader.readAtSample(2047, 41, &frame), M5ReadStatus::Neutral);
    EXPECT_EQ(reader.readAtSample(2048, 41, &frame), M5ReadStatus::Ready);
    EXPECT_EQ(frame.freqHz, 100.0f);
    EXPECT_EQ(reader.readAtSample(2049, 41, &frame), M5ReadStatus::Ready);
    EXPECT_EQ(frame.freqHz, 100.0f);
    EXPECT_EQ(reader.read(2, 41, &frame), M5ReadStatus::Ready);
    EXPECT_EQ(frame.freqHz, 102.0f);
    EXPECT_EQ(reader.read(0, 42, &frame), M5ReadStatus::Stale);
    EXPECT_EQ(reader.read(3, 41, &frame), M5ReadStatus::Missing);
}

TEST(M5T7InfrastructureTest, PrefetchCancellationAndRetirementAreExplicit) {
    M5Prefetch worker(2);
    ASSERT_TRUE(worker.requestPage(0, 0, 1));
    worker.cancel();
    EXPECT_TRUE(worker.cancelled());
    EXPECT_FALSE(worker.pending());
    EXPECT_EQ(worker.requestPage(0, 0, 1), false);
    worker.replace();
    EXPECT_FALSE(worker.cancelled());
    ASSERT_TRUE(worker.requestPage(0, 0, 1));
    M5PagePool pool(1, 16);
    auto *slot = pool.tryAcquireFill();
    ASSERT_NE(slot, nullptr);
    slot->generation.store(7, std::memory_order_relaxed);
    slot->pageIndex.store(0, std::memory_order_relaxed);
    ASSERT_TRUE(pool.publish(*slot));
    ASSERT_TRUE(pool.retirePublished(*slot));
    EXPECT_FALSE(pool.tryAcquireFill());
    EXPECT_TRUE(pool.retire(*slot));
    EXPECT_NE(pool.tryAcquireFill(), nullptr);
}

TEST(M5T7InfrastructureTest, FullPoolRejectsWorkerPublicationWithoutOverwritingReaderData) {
    dsp::test::UniqueTempDirectory temp("m5_queue_full");
    auto id = testIdentity();
    M5PcmStore store = M5PcmStore::create(temp.path() / "pcm.bin", M5PcmConfig{id, 7, 2, 4, 0, 8});
    ASSERT_TRUE(store.valid());
    const std::array<float, 16> samples{};
    ASSERT_TRUE(store.append(samples));
    ASSERT_TRUE(store.finalize());
    M5PagePool pool(1, 4 * 2 * sizeof(float));
    auto *held = pool.tryAcquireFill();
    ASSERT_NE(held, nullptr);
    ASSERT_TRUE(pool.setMetadata(*held, 99, 1));
    ASSERT_TRUE(pool.publish(*held));
    M5Prefetch worker(1);
    ASSERT_TRUE(worker.requestPage(0, 0, 4));
    EXPECT_EQ(worker.service(store, pool, id, 2), M5PrefetchStatus::QueueFull);
    auto *read = pool.acquirePublishedPage(99, 1);
    ASSERT_EQ(read, held);
    EXPECT_TRUE(pool.releaseRead(*read));
    EXPECT_TRUE(pool.retirePublished(*read));
    EXPECT_TRUE(pool.retire(*read));
}

TEST(M5T7InfrastructureTest, QuotaChecksExactBoundaryAndRejectsOverflow) {
    M5Quota quota(10);
    EXPECT_TRUE(quota.reserve(10));
    EXPECT_FALSE(quota.reserve(1));
    quota.release(10);
    EXPECT_TRUE(quota.reserve(0));
    M5Quota zero(0);
    EXPECT_FALSE(zero.reserve(1));
    EXPECT_EQ(zero.used(), 0u);
}

TEST(M5T7InfrastructureTest, InvalidLaterPayloadLeavesWholePcmOutputUntouched) {
    auto id = testIdentity();
    M5PagePool pool(2, 4 * 2 * sizeof(float));
    auto *first = pool.tryAcquireFill();
    ASSERT_NE(first, nullptr);
    ASSERT_TRUE(pool.setMetadata(*first, 0, 19));
    ASSERT_TRUE(pool.publish(*first));
    auto *second = pool.tryAcquireFill();
    ASSERT_NE(second, nullptr);
    second->payload.resize(sizeof(float));
    ASSERT_TRUE(pool.setMetadata(*second, 1, 19));
    ASSERT_TRUE(pool.publish(*second));
    M5ResidentPcmReader reader(&pool, id, 2, 4, 0, 8, 19);
    std::array<float, 12> output{};
    output.fill(42.0f);
    EXPECT_EQ(reader.read(1, output, id), M5CacheStatus::Invalid);
    EXPECT_TRUE(
        std::all_of(output.begin(), output.end(), [](float value) { return value == 42.0f; }));
    EXPECT_TRUE(pool.retirePublishedPage(0, 19));
    EXPECT_TRUE(pool.retirePublishedPage(1, 19));
}
