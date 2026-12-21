#include "dsp/HandleRegistry.h"
#include "dsp/OfflineMixdown.h"

#include <atomic>
#include <barrier>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {
struct Tracked {
    explicit Tracked(std::atomic<int> &destroyed) : destroyed(destroyed) {}
    ~Tracked() { ++destroyed; }
    std::atomic<int> &destroyed;
};

TEST(HandleRegistryTest, AcquireThenDestroyRejectsNewAcquisitions) {
    dsp::HandleRegistry<Tracked> registry;
    std::atomic<int> destroyed{0};
    const auto token = registry.insert(std::make_shared<Tracked>(destroyed));
    const auto owner = registry.acquire(token);
    registry.erase(token);
    EXPECT_FALSE(registry.acquire(token));
    EXPECT_EQ(destroyed.load(), 0);
}

TEST(HandleRegistryTest, ExistingOwnerKeepsObjectAliveUntilReleased) {
    dsp::HandleRegistry<Tracked> registry;
    std::atomic<int> destroyed{0};
    const auto token = registry.insert(std::make_shared<Tracked>(destroyed));
    auto owner = registry.acquire(token);
    registry.erase(token);
    EXPECT_EQ(destroyed.load(), 0);
    owner.reset();
    EXPECT_EQ(destroyed.load(), 1);
}

TEST(HandleRegistryTest, ConcurrentAcquireAndDestroyHaveDeterministicOwnership) {
    dsp::HandleRegistry<Tracked> registry;
    std::atomic<int> destroyed{0};
    const auto token = registry.insert(std::make_shared<Tracked>(destroyed));
    std::barrier gate(2);
    std::shared_ptr<Tracked> owner;
    std::thread acquirer([&] {
        gate.arrive_and_wait();
        owner = registry.acquire(token);
        gate.arrive_and_wait();
    });
    gate.arrive_and_wait();
    registry.erase(token);
    gate.arrive_and_wait();
    acquirer.join();
    EXPECT_FALSE(registry.acquire(token));
    EXPECT_EQ(destroyed.load(), owner ? 0 : 1);
    owner.reset();
    EXPECT_EQ(destroyed.load(), 1);
}

TEST(HandleRegistryTest, DoubleDestroyDestroysExactlyOnce) {
    dsp::HandleRegistry<Tracked> registry;
    std::atomic<int> destroyed{0};
    const auto token = registry.insert(std::make_shared<Tracked>(destroyed));
    registry.erase(token);
    registry.erase(token);
    EXPECT_EQ(destroyed.load(), 1);
}

TEST(HandleRegistryTest, OldTokenNeverAliasesNewObject) {
    dsp::HandleRegistry<Tracked> registry;
    std::atomic<int> destroyed{0};
    const auto oldToken = registry.insert(std::make_shared<Tracked>(destroyed));
    registry.erase(oldToken);
    const auto newToken = registry.insert(std::make_shared<Tracked>(destroyed));
    EXPECT_NE(oldToken, newToken);
    EXPECT_FALSE(registry.acquire(oldToken));
    EXPECT_TRUE(registry.acquire(newToken));
}

TEST(HandleRegistryTest, NullAndUnknownTokensAreRejected) {
    dsp::HandleRegistry<Tracked> registry;
    EXPECT_FALSE(registry.acquire(0));
    EXPECT_FALSE(registry.acquire(900));
    registry.erase(0);
    registry.erase(900);
}

TEST(HandleRegistryTest, LongOperationDoesNotHoldRegistryLock) {
    dsp::HandleRegistry<Tracked> registry;
    std::atomic<int> destroyed{0};
    const auto token = registry.insert(std::make_shared<Tracked>(destroyed));
    auto owner = registry.acquire(token);
    registry.erase(token);
    const auto next = registry.insert(std::make_shared<Tracked>(destroyed));
    EXPECT_TRUE(registry.acquire(next));
    EXPECT_EQ(destroyed.load(), 0);
}
TEST(HandleRegistryTest, ExportJobRetainsChargedSnapshotAfterTokenRelease) {
    using dsp::M5ExportSnapshot;
    using namespace dsp::m5;
    const auto ledger = std::make_shared<M5MemoryReservation::Ledger>();
    const M5MetadataAllocator<char> allocator{ledger, M5RenderBudget::kAggregate};
    dsp::HandleRegistry<const M5ExportSnapshot, M5MetadataAllocator<char>> registry(allocator);

    const auto token = registry.insert(std::allocate_shared<const M5ExportSnapshot>(allocator));
    const auto captured = ledger->usage();
    EXPECT_GT(captured.metadata, sizeof(M5ExportSnapshot));
    auto jobPin = registry.acquire(token);
    ASSERT_TRUE(jobPin);
    registry.erase(token);
    EXPECT_FALSE(registry.acquire(token));
    const auto running = ledger->usage();
    EXPECT_GE(running.metadata, sizeof(M5ExportSnapshot));
    EXPECT_LT(running.metadata, captured.metadata);
    EXPECT_EQ(running.worker + running.pcm + running.timeline, 0u);
    jobPin.reset();
    EXPECT_EQ(ledger->usage().aggregate, 0u);
}
} // namespace
