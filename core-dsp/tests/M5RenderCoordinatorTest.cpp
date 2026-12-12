#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/SignalPath.h"

#include <gtest/gtest.h>

namespace {

using dsp::m5::M5PcmStream;
using dsp::m5::M5Quota;
using dsp::m5::M5RenderCoordinator;
using dsp::m5::M5RenderIdentity;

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

M5RenderCoordinator::Request request(std::uint64_t requestNumber, std::uint64_t reservation = 100) {
    return {.identity = identity(requestNumber),
            .requiredStreams = M5PcmStream,
            .startSample = 0,
            .endSample = 4096,
            .reservationBytes = reservation};
}

TEST(M5RenderCoordinatorTest, RequestDagReachesReadyOnlyAfterEveryStream) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto current = identity(1);
    auto submitted = request(1);
    submitted.requiredStreams = 2;
    ASSERT_EQ(coordinator.request(submitted), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(current));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Rendering);
    ASSERT_TRUE(coordinator.completeStream(current));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Rendering);
    ASSERT_TRUE(coordinator.completeStream(current));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Ready);
    EXPECT_EQ(coordinator.reservedBytes(), 100u);
}

TEST(M5RenderCoordinatorTest, NewestRequestCoalescesOlderPendingWork) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    EXPECT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Coalesced);
    EXPECT_EQ(coordinator.requestedIdentity().request, 2u);
    EXPECT_EQ(quota.used(), 100u);
    EXPECT_TRUE(coordinator.beginRendering(identity(2)));
}

TEST(M5RenderCoordinatorTest, LateCompletionCannotAdvanceCurrentRequestState) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 3);
    auto first = request(1);
    first.requiredStreams = 2;
    ASSERT_EQ(coordinator.request(first), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(identity(1)));
    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    EXPECT_FALSE(coordinator.completeStream(identity(1)));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Pending);
    EXPECT_TRUE(coordinator.beginRendering(identity(2)));
}

TEST(M5RenderCoordinatorTest, ResourceAdmissionDoesNotPartiallyReserve) {
    M5Quota quota(100);
    M5RenderCoordinator coordinator(&quota, 2);
    EXPECT_EQ(coordinator.request(request(1, 101)),
              M5RenderCoordinator::RequestResult::ResourceLimited);
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::ResourceLimited);
}

TEST(M5RenderCoordinatorTest, ActivationRetiresOnlyAtAcknowledgedStoppedBoundary) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(identity(1)));
    ASSERT_TRUE(coordinator.completeStream(identity(1)));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(identity(1)));
    ASSERT_EQ(coordinator.state(), M5RenderCoordinator::State::Active);
    ASSERT_EQ(coordinator.activeBundle()->generation, 1u);

    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(identity(2)));
    ASSERT_TRUE(coordinator.completeStream(identity(2)));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(identity(2)));
    EXPECT_EQ(coordinator.residentBundleCount(), 2u);
    EXPECT_FALSE(coordinator.reclaimRetired());
    ASSERT_TRUE(coordinator.acknowledgeActiveRead());
    ASSERT_TRUE(coordinator.reclaimRetired());
    EXPECT_EQ(coordinator.residentBundleCount(), 1u);
    EXPECT_EQ(quota.used(), 100u);
}

TEST(M5RenderCoordinatorTest, CancellationAndFailureNeverBecomeActive) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.cancel(identity(1)));
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(identity(1)));
    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.fail(identity(2)));
    EXPECT_EQ(coordinator.state(), M5RenderCoordinator::State::Failed);
}

TEST(M5RenderCoordinatorTest, InvalidAndStaleRequestsAreRejected) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    auto invalid = request(1);
    invalid.identity.project = 0;
    EXPECT_EQ(coordinator.request(invalid), M5RenderCoordinator::RequestResult::Invalid);
    ASSERT_EQ(coordinator.request(request(2)), M5RenderCoordinator::RequestResult::Accepted);
    EXPECT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Coalesced);
}

TEST(M5RenderCoordinatorTest, ConfigurationIsCopiedOnlyForActiveCurrentBundle) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto current = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(current));
    ASSERT_TRUE(coordinator.completeStream(current));

    dsp::m5::M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = false;
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(current));
    ASSERT_TRUE(coordinator.activateConfiguration(current, config));
    ASSERT_NE(coordinator.activeConfiguration(), nullptr);
    EXPECT_TRUE(coordinator.activeConfiguration()->enabled);

    auto disabled = config;
    disabled.enabled = false;
    EXPECT_FALSE(coordinator.activateConfiguration(current, disabled));
    auto invalidRate = config;
    invalidRate.sampleRate = 96000;
    EXPECT_FALSE(coordinator.activateConfiguration(current, invalidRate));
    EXPECT_FALSE(coordinator.activateConfiguration(identity(2), config));
}

TEST(M5RenderCoordinatorTest, ActiveConfigurationPreparesTheProductionSignalPath) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    const auto current = identity(1);
    ASSERT_EQ(coordinator.request(request(1)), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(current));
    ASSERT_TRUE(coordinator.completeStream(current));
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(current));

    dsp::m5::M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = false;
    ASSERT_TRUE(coordinator.activateConfiguration(current, config));

    dsp::SignalPath signalPath;
    signalPath.prepare(48000.0);
    ASSERT_TRUE(signalPath.configureM5(*coordinator.activeConfiguration()));
    EXPECT_EQ(signalPath.m5Status(), dsp::m5::M5PathStatus::Ready);
    EXPECT_EQ(signalPath.m5LatencySamples(), 0);
}

TEST(M5RenderCoordinatorTest, ReferencedRetiringBundleLimitsResidentCapacity) {
    M5Quota quota(1000);
    M5RenderCoordinator coordinator(&quota, 2);
    for (std::uint64_t number = 1; number <= 2; ++number) {
        const auto current = identity(number);
        ASSERT_EQ(coordinator.request(request(number)),
                  M5RenderCoordinator::RequestResult::Accepted);
        ASSERT_TRUE(coordinator.beginRendering(current));
        ASSERT_TRUE(coordinator.completeStream(current));
        ASSERT_TRUE(coordinator.activateAtStoppedBoundary(current));
    }
    EXPECT_EQ(coordinator.request(request(3)), M5RenderCoordinator::RequestResult::ResourceLimited);
    EXPECT_EQ(coordinator.residentBundleCount(), 2u);
}

} // namespace
