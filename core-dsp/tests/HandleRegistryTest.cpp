#include "dsp/HandleRegistry.h"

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
} // namespace
