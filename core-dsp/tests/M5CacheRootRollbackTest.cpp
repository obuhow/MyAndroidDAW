#include "TemporaryPath.h"
#include "dsp/m5/M5CacheStore.h"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <unistd.h>

namespace {
using namespace dsp::m5;

bool cacheRootIsUnlocked(const std::filesystem::path &path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        ADD_FAILURE() << "Could not open " << path << " for independent lease check";
        return false;
    }
    const int result = ::flock(fd, LOCK_EX | LOCK_NB);
    const int lockError = errno;
    EXPECT_EQ(::close(fd), 0);
    EXPECT_TRUE(result == 0 || lockError == EWOULDBLOCK);
    return result == 0;
}

TEST(M5CacheRootRollbackTest, CapacityDenialRollsBackStaleDiskCharge) {
    dsp::test::UniqueTempDirectory temp("m5-disk-rollback");
    const auto firstRoot = std::filesystem::canonical(temp.path()) / "first-cache";
    const auto secondRoot = firstRoot.parent_path() / "second-cache";
    const auto firstStale = firstRoot / "old.prep.1";
    const auto secondStale = secondRoot / "old.prep.2";
    constexpr std::uint64_t retainedBytes = 193;
    constexpr std::uint64_t attemptedBytes = 257;
    constexpr std::uint64_t liveBytes = 7;
    // Empty files plus resize give the production scan precise byte counts.
    for (const auto &[stale, bytes] :
         {std::pair{firstStale, retainedBytes}, std::pair{secondStale, attemptedBytes}}) {
        ASSERT_TRUE(std::filesystem::create_directories(stale));
        const auto payload = stale / "bass.pcm";
        std::ofstream file(payload, std::ios::binary);
        file.close();
        ASSERT_TRUE(file);
        std::filesystem::resize_file(payload, bytes);
    }

    // Calibrate the actual allocator using exactly the same roots and stale files.
    // Reconcile scans and registers them; cleanup only runs on a disk admission.
    const auto controlMemory = std::make_shared<M5MemoryReservation::Ledger>();
    {
        M5DiskReservation::Ledger control(0, {controlMemory, M5RenderBudget::kAggregate});
        ASSERT_TRUE(control.reconcile(firstRoot));
        ASSERT_TRUE(control.reconcile(secondRoot));
        ASSERT_EQ(control.load(), retainedBytes + attemptedBytes);
    }
    ASSERT_EQ(controlMemory->usage().aggregate, 0u);
    const auto successPeak = controlMemory->usage().peakAggregate;
    ASSERT_GT(successPeak, 0u);
    const auto limit = successPeak - 1;

    const auto memory = std::make_shared<M5MemoryReservation::Ledger>();
    auto disk =
        std::make_shared<M5DiskReservation::Ledger>(0, M5MetadataAllocator<char>{memory, limit});
    auto live = M5DiskReservation::acquire(disk, liveBytes, M5RenderBudget::kDiskCache);
    ASSERT_TRUE(live);
    ASSERT_TRUE(disk->reconcile(firstRoot));
    ASSERT_EQ(disk->load(), retainedBytes + liveBytes);
    const auto before = memory->usage();
    ASSERT_GT(before.metadata, 0u);
    ASSERT_FALSE(cacheRootIsUnlocked(firstRoot));
    ASSERT_TRUE(cacheRootIsUnlocked(secondRoot));
    std::printf(
        "cache_root_disk_rollback stage=before memory=%llu disk=%llu live=%llu stale=%llu\n",
        static_cast<unsigned long long>(before.aggregate),
        static_cast<unsigned long long>(disk->load()), static_cast<unsigned long long>(liveBytes),
        static_cast<unsigned long long>(retainedBytes));

    // The peak on success includes the old and new vector allocations together
    // with all scanned stale metadata and the new path. Just below that peak,
    // every preceding allocation still fits, but the vector's growth does not.
    ASSERT_FALSE(disk->reconcile(secondRoot));
    const auto after = memory->usage();
    EXPECT_GT(after.peakAggregate, before.peakAggregate);
    EXPECT_LE(after.peakAggregate, limit);
    EXPECT_EQ(after.metadata, before.metadata);
    EXPECT_EQ(after.aggregate, before.aggregate);
    EXPECT_EQ(disk->load(), retainedBytes + liveBytes);
    EXPECT_FALSE(cacheRootIsUnlocked(firstRoot));
    EXPECT_TRUE(cacheRootIsUnlocked(secondRoot));
    ASSERT_TRUE(disk->reconcile(firstRoot));
    EXPECT_EQ(disk->load(), retainedBytes + liveBytes);
    EXPECT_EQ(memory->usage().aggregate, before.aggregate);
    EXPECT_EQ(std::filesystem::file_size(secondStale / "bass.pcm"), attemptedBytes);
    std::printf("cache_root_disk_rollback stage=rollback memory=%llu peak_during_attempt=%llu "
                "success_peak=%llu limit=%llu disk=%llu rejected_stale=%llu\n",
                static_cast<unsigned long long>(after.aggregate),
                static_cast<unsigned long long>(after.peakAggregate),
                static_cast<unsigned long long>(successPeak),
                static_cast<unsigned long long>(limit),
                static_cast<unsigned long long>(disk->load()),
                static_cast<unsigned long long>(attemptedBytes));

    // A symlink loop in the parent makes cleanup fail even for a privileged
    // test runner. The original resource remains under the retained root lease.
    const auto moved = firstRoot.parent_path() / "retained-cache";
    std::filesystem::rename(firstRoot, moved);
    std::filesystem::create_directory_symlink(firstRoot.filename(), firstRoot);
    constexpr auto retryBytes = M5RenderBudget::kDiskCache - retainedBytes - liveBytes + 1;
    EXPECT_FALSE(M5DiskReservation::acquire(disk, retryBytes, M5RenderBudget::kDiskCache));
    EXPECT_EQ(disk->load(), retainedBytes + liveBytes);
    EXPECT_EQ(memory->usage().aggregate, before.aggregate);
    EXPECT_EQ(std::filesystem::file_size(moved / firstStale.filename() / "bass.pcm"),
              retainedBytes);
    EXPECT_FALSE(cacheRootIsUnlocked(moved));
    std::printf("cache_root_disk_rollback stage=cleanup_blocked memory=%llu disk=%llu\n",
                static_cast<unsigned long long>(memory->usage().aggregate),
                static_cast<unsigned long long>(disk->load()));
    std::filesystem::remove(firstRoot);
    std::filesystem::rename(moved, firstRoot);

    auto retry = M5DiskReservation::acquire(disk, retryBytes, M5RenderBudget::kDiskCache);
    ASSERT_TRUE(retry);
    EXPECT_FALSE(std::filesystem::exists(firstStale));
    EXPECT_TRUE(std::filesystem::exists(secondStale));
    EXPECT_EQ(disk->load(), liveBytes + retryBytes);
    std::printf("cache_root_disk_rollback stage=cleanup_retried memory=%llu disk=%llu\n",
                static_cast<unsigned long long>(memory->usage().aggregate),
                static_cast<unsigned long long>(disk->load()));
    retry.reset();
    EXPECT_EQ(disk->load(), liveBytes);
    live.reset();
    EXPECT_EQ(disk->load(), 0u);
    disk.reset();
    EXPECT_EQ(memory->usage().aggregate, 0u);
    EXPECT_TRUE(cacheRootIsUnlocked(firstRoot));

    // The failed root was not enrolled for cleanup. A separate, successful
    // registration must discover and remove precisely those retained files.
    auto recovered = std::make_shared<M5DiskReservation::Ledger>(
        0, M5MetadataAllocator<char>{memory, M5RenderBudget::kAggregate});
    ASSERT_TRUE(recovered->reconcile(secondRoot));
    EXPECT_EQ(recovered->load(), attemptedBytes);
    std::printf("cache_root_disk_rollback stage=second_reconciled memory=%llu disk=%llu\n",
                static_cast<unsigned long long>(memory->usage().aggregate),
                static_cast<unsigned long long>(recovered->load()));
    auto cleanup = M5DiskReservation::acquire(recovered, 0, M5RenderBudget::kDiskCache);
    ASSERT_TRUE(cleanup);
    EXPECT_FALSE(std::filesystem::exists(secondStale));
    EXPECT_EQ(recovered->load(), 0u);
    cleanup.reset();
    recovered.reset();
    EXPECT_EQ(memory->usage().aggregate, 0u);
    EXPECT_TRUE(cacheRootIsUnlocked(secondRoot));
    std::printf("cache_root_disk_rollback stage=released memory=%llu disk=0\n",
                static_cast<unsigned long long>(memory->usage().aggregate));
}
} // namespace
