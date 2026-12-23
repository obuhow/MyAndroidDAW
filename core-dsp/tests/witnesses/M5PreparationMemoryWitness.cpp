// Standalone evidence harness; does not register or replace repository tests.
// Usage: m5_preparation_memory_witness [fresh-output-dir]
//
// This executable interposes the global allocation functions so that the
// annotated preparation translation units can be measured by category.  The
// annotated translation units are compiled into this executable with
// M5_PREPARATION_MEMORY_WITNESS defined; the ordinary core_dsp archive is linked
// afterwards and is never asked to provide those already-defined symbols.
#include "M5PreparationMemoryScope.h"

#include "AudioEngine.h"
#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/m5/M5RenderPreparation.h"
#include "dsp/m5/M5SignalPath.h"

#include <oboe/AudioStreamBuilder.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <semaphore>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace daw::test {
extern void (*beforeM5WorkerCompletion)(const dsp::m5::M5StreamCompletion &);
}

namespace dsp::m5::preparation_memory {
thread_local Category category = Category::Untracked;
}

namespace {
using namespace dsp::m5;
using Clock = std::chrono::steady_clock;
using preparation_memory::Category;

constexpr std::int64_t kRate = M5RenderPreparation::kSampleRate;
constexpr std::size_t kMiB = 1024 * 1024;
constexpr auto kCategoryCount = static_cast<std::size_t>(Category::Count);

constexpr std::array<std::string_view, kCategoryCount> kCategoryNames{"untracked",
                                                                      "source_pcm",
                                                                      "incremental_analysis",
                                                                      "micro_tuner",
                                                                      "keys_tail",
                                                                      "fft_resampler_scratch",
                                                                      "pcm_page_pool",
                                                                      "timeline_page_pool",
                                                                      "pcm_prefetch",
                                                                      "timeline_prefetch",
                                                                      "capture",
                                                                      "generation",
                                                                      "worker_queue",
                                                                      "bundle_metadata",
                                                                      "dsp_pdc_reservation"};

struct AllocationBytes {
    std::size_t requested = 0;
    std::size_t allocatorRequest = 0;
    std::size_t header = 0;
    std::size_t padding = 0;

    std::size_t owned() const noexcept { return allocatorRequest + header; }
};

struct Account {
    AllocationBytes bytes{};
    AllocationBytes atOwnedPeak{};
    std::size_t peak = 0;
    std::uint64_t allocations = 0;
    std::uint64_t deallocations = 0;
};

std::array<Account, kCategoryCount> gAccounts{};
Account gAll{};
Account gTracked{};
Account gUntracked{};
Account gPreparation{};
Account gNonPool{};
Account gPcmResident{};
Account gTimelineResident{};
std::atomic<std::uint64_t> gAllocationIdentity{0};
std::atomic<std::uint64_t> gFailedAllocations{0};

std::size_t categoryIndex(Category value) noexcept { return static_cast<std::size_t>(value); }

std::string_view categoryName(Category value) noexcept {
    const auto index = categoryIndex(value);
    return index < kCategoryNames.size() ? kCategoryNames[index] : std::string_view{"invalid"};
}

bool isM5Category(Category value) noexcept {
    return value != Category::Untracked && value != Category::SourcePcm;
}

Account &budgetAccount(Category value) noexcept {
    if (value == Category::PcmPool || value == Category::PcmPrefetch)
        return gPcmResident;
    if (value == Category::TimelinePool || value == Category::TimelinePrefetch)
        return gTimelineResident;
    return gNonPool;
}

bool isTrackedCategory(Category value) noexcept { return value != Category::Untracked; }

// Metadata is never placed before the pointer returned to C++.  A side record
// keeps strict object-pointer semantics and makes corrupt metadata detectable.
struct AllocationHeader {
    void *raw = nullptr;
    void *user = nullptr;
    std::size_t requestedBytes = 0;
    std::size_t allocatorRequestBytes = 0;
    std::size_t headerBytes = 0;
    std::size_t alignmentPaddingBytes = 0;
    std::size_t totalOwnedBytes = 0;
    std::uint64_t identity = 0;
    Category category = Category::Untracked;
    std::uint64_t checksum = 0;
    AllocationHeader *next = nullptr;
};

constexpr std::size_t kRegistryBuckets = 4096;
std::array<AllocationHeader *, kRegistryBuckets> gRegistryBuckets{};
std::atomic_flag gRegistryLock{};

class RegistryLock {
  public:
    RegistryLock() noexcept {
        while (gRegistryLock.test_and_set(std::memory_order_acquire) != false) {
        }
    }
    ~RegistryLock() { gRegistryLock.clear(std::memory_order_release); }
    RegistryLock(const RegistryLock &) = delete;
    RegistryLock &operator=(const RegistryLock &) = delete;
};

std::uint64_t metadataChecksum(const AllocationHeader &header) noexcept {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(reinterpret_cast<std::uintptr_t>(header.raw));
    mix(reinterpret_cast<std::uintptr_t>(header.user));
    mix(header.requestedBytes);
    mix(header.allocatorRequestBytes);
    mix(header.headerBytes);
    mix(header.alignmentPaddingBytes);
    mix(header.totalOwnedBytes);
    mix(header.identity);
    mix(static_cast<std::uint64_t>(header.category));
    return hash;
}

std::size_t registryBucket(const void *value) noexcept {
    auto bits = reinterpret_cast<std::uintptr_t>(value);
    bits ^= bits >> 16;
    bits *= 0x9e3779b97f4a7c15ull;
    bits ^= bits >> 32;
    return static_cast<std::size_t>(bits) & (kRegistryBuckets - 1);
}

[[noreturn]] void registryCorruption(const char *message) noexcept {
    std::fprintf(stderr, "preparation_memory_witness=FAIL: %s\n", message);
    std::fflush(stderr);
    std::abort();
}

AllocationHeader allocationInfo(const void *value) noexcept {
    AllocationHeader result;
    {
        const RegistryLock lock;
        for (auto *header = gRegistryBuckets[registryBucket(value)]; header != nullptr;
             header = header->next) {
            if (header->user == value) {
                result = *header;
                break;
            }
        }
    }
    if (result.user == nullptr)
        registryCorruption("requested metadata is missing");
    if (result.checksum != metadataChecksum(result))
        registryCorruption("allocation metadata checksum mismatch");
    return result;
}

void creditAccount(Account &account, const AllocationHeader &header) noexcept {
    account.bytes.requested += header.requestedBytes;
    account.peak = std::max(account.peak, account.bytes.requested);
    account.bytes.allocatorRequest += header.allocatorRequestBytes;
    account.bytes.header += header.headerBytes;
    account.bytes.padding += header.alignmentPaddingBytes;
    if (account.bytes.owned() > account.atOwnedPeak.owned())
        account.atOwnedPeak = account.bytes;
    ++account.allocations;
}

void debitAccount(Account &account, const AllocationHeader &header) noexcept {
    account.bytes.requested -= header.requestedBytes;
    account.bytes.allocatorRequest -= header.allocatorRequestBytes;
    account.bytes.header -= header.headerBytes;
    account.bytes.padding -= header.alignmentPaddingBytes;
    ++account.deallocations;
}

// The registry lock also linearizes every counter update. Consequently each
// global peak is a simultaneous live-byte peak, never a sum of category peaks.
void accountAllocateLocked(const AllocationHeader &header) noexcept {
    creditAccount(gAccounts[categoryIndex(header.category)], header);
    creditAccount(gAll, header);
    creditAccount(isTrackedCategory(header.category) ? gTracked : gUntracked, header);
    if (isM5Category(header.category)) {
        creditAccount(gPreparation, header);
        creditAccount(budgetAccount(header.category), header);
    }
}

void accountFreeLocked(const AllocationHeader &header) noexcept {
    debitAccount(gAccounts[categoryIndex(header.category)], header);
    debitAccount(gAll, header);
    debitAccount(isTrackedCategory(header.category) ? gTracked : gUntracked, header);
    if (isM5Category(header.category)) {
        debitAccount(gPreparation, header);
        debitAccount(budgetAccount(header.category), header);
    }
}

void *allocate(std::size_t size, std::size_t alignment) noexcept {
    const auto requestedBytes = size;
    const auto payloadBytes = size == 0 ? std::size_t{1} : size;
    alignment = std::max(alignment, alignof(std::max_align_t));
    if ((alignment & (alignment - 1)) != 0) {
        gFailedAllocations.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    const auto alignmentPaddingBytes =
        alignment > alignof(std::max_align_t) ? alignment - 1 : std::size_t{0};
    if (alignmentPaddingBytes >
            std::numeric_limits<std::size_t>::max() - sizeof(AllocationHeader) ||
        payloadBytes > std::numeric_limits<std::size_t>::max() - sizeof(AllocationHeader) -
                           alignmentPaddingBytes) {
        gFailedAllocations.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }

    const auto allocatorRequestBytes = payloadBytes + alignmentPaddingBytes;
    auto *raw = std::malloc(allocatorRequestBytes);
    if (raw == nullptr) {
        gFailedAllocations.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    auto *header = static_cast<AllocationHeader *>(std::malloc(sizeof(AllocationHeader)));
    if (header == nullptr) {
        std::free(raw);
        gFailedAllocations.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }

    const auto rawAddress = reinterpret_cast<std::uintptr_t>(raw);
    const auto userAddress =
        (rawAddress + alignment - 1) & ~static_cast<std::uintptr_t>(alignment - 1);
    *header = AllocationHeader{};
    header->raw = raw;
    header->user = reinterpret_cast<void *>(userAddress);
    header->requestedBytes = requestedBytes;
    header->allocatorRequestBytes = allocatorRequestBytes;
    header->headerBytes = sizeof(AllocationHeader);
    header->alignmentPaddingBytes = alignmentPaddingBytes;
    header->totalOwnedBytes = allocatorRequestBytes + sizeof(AllocationHeader);
    header->identity = gAllocationIdentity.fetch_add(1, std::memory_order_relaxed) + 1;
    header->category = preparation_memory::category;
    header->checksum = metadataChecksum(*header);

    bool duplicate = false;
    {
        const RegistryLock lock;
        auto &bucket = gRegistryBuckets[registryBucket(header->user)];
        for (auto *current = bucket; current != nullptr; current = current->next) {
            if (current->user == header->user) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            header->next = bucket;
            bucket = header;
            accountAllocateLocked(*header);
        }
    }
    if (duplicate)
        registryCorruption("allocation registry contains a duplicate user pointer");
    return header->user;
}

void deallocate(void *value) noexcept {
    if (value == nullptr)
        return;

    AllocationHeader header;
    AllocationHeader *match = nullptr;
    bool corrupted = false;
    {
        const RegistryLock lock;
        auto &bucket = gRegistryBuckets[registryBucket(value)];
        AllocationHeader *previous = nullptr;
        for (auto *current = bucket; current != nullptr;
             previous = current, current = current->next) {
            if (current->user != value)
                continue;
            if (current->checksum != metadataChecksum(*current)) {
                corrupted = true;
                break;
            }
            match = current;
            header = *current;
            if (previous == nullptr)
                bucket = current->next;
            else
                previous->next = current->next;
            accountFreeLocked(header);
            break;
        }
    }
    if (corrupted)
        registryCorruption("allocation metadata checksum mismatch");
    if (match == nullptr || header.user != value)
        registryCorruption("deallocation without matching allocation metadata");
    std::free(match);
    std::free(header.raw);
}

void require(bool condition, std::string_view message) {
    if (!condition)
        throw std::runtime_error(std::string(message));
}

long rssKiB() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage(RUSAGE_SELF)");
    return usage.ru_maxrss;
}

void resetAccountPeaks(Account &account) noexcept {
    account.peak = account.bytes.requested;
    account.atOwnedPeak = account.bytes;
}

void resetPeaks() noexcept {
    const RegistryLock lock;
    for (auto &account : gAccounts)
        resetAccountPeaks(account);
    resetAccountPeaks(gAll);
    resetAccountPeaks(gTracked);
    resetAccountPeaks(gUntracked);
    resetAccountPeaks(gPreparation);
    resetAccountPeaks(gNonPool);
    resetAccountPeaks(gPcmResident);
    resetAccountPeaks(gTimelineResident);
}

std::array<std::size_t, kCategoryCount> liveSnapshot() noexcept {
    const RegistryLock lock;
    std::array<std::size_t, kCategoryCount> result{};
    for (std::size_t index = 0; index < result.size(); ++index)
        result[index] = gAccounts[index].bytes.requested;
    return result;
}

std::array<std::size_t, kCategoryCount> ownedLiveSnapshot() noexcept {
    const RegistryLock lock;
    std::array<std::size_t, kCategoryCount> result{};
    for (std::size_t index = 0; index < result.size(); ++index)
        result[index] = gAccounts[index].bytes.owned();
    return result;
}

std::size_t subtractAlive(std::size_t value, std::size_t baseline) noexcept {
    return value > baseline ? value - baseline : 0;
}

struct GlobalSample {
    std::size_t preparationLive = 0;
    std::size_t preparationPeak = 0;
    std::size_t preparationOwnedLive = 0;
    std::size_t preparationOwnedPeak = 0;
    std::size_t trackedLive = 0;
    std::size_t trackedPeak = 0;
    std::size_t trackedOwnedLive = 0;
    std::size_t trackedOwnedPeak = 0;
    std::size_t untrackedLive = 0;
    std::size_t untrackedPeak = 0;
    std::size_t untrackedOwnedLive = 0;
    std::size_t untrackedOwnedPeak = 0;
    std::size_t allLive = 0;
    std::size_t allPeak = 0;
    std::size_t allOwnedLive = 0;
    std::size_t allOwnedPeak = 0;
    std::uint64_t trackedAllocations = 0;
    std::uint64_t trackedDeallocations = 0;
    std::uint64_t untrackedAllocations = 0;
    std::uint64_t untrackedDeallocations = 0;
    std::uint64_t failedAllocations = 0;
};

GlobalSample globalSnapshot() noexcept {
    const RegistryLock lock;
    return {.preparationLive = gPreparation.bytes.requested,
            .preparationPeak = gPreparation.peak,
            .preparationOwnedLive = gPreparation.bytes.owned(),
            .preparationOwnedPeak = gPreparation.atOwnedPeak.owned(),
            .trackedLive = gTracked.bytes.requested,
            .trackedPeak = gTracked.peak,
            .trackedOwnedLive = gTracked.bytes.owned(),
            .trackedOwnedPeak = gTracked.atOwnedPeak.owned(),
            .untrackedLive = gUntracked.bytes.requested,
            .untrackedPeak = gUntracked.peak,
            .untrackedOwnedLive = gUntracked.bytes.owned(),
            .untrackedOwnedPeak = gUntracked.atOwnedPeak.owned(),
            .allLive = gAll.bytes.requested,
            .allPeak = gAll.peak,
            .allOwnedLive = gAll.bytes.owned(),
            .allOwnedPeak = gAll.atOwnedPeak.owned(),
            .trackedAllocations = gTracked.allocations,
            .trackedDeallocations = gTracked.deallocations,
            .untrackedAllocations = gUntracked.allocations,
            .untrackedDeallocations = gUntracked.deallocations,
            .failedAllocations = gFailedAllocations.load(std::memory_order_relaxed)};
}

struct AllocationSample {
    AllocationBytes live;
    AllocationBytes atOwnedPeak;
};

void printAllocationBytes(std::string_view label, std::string_view account, const char *state,
                          const AllocationBytes &bytes) {
    std::printf("bytes run=%.*s account=%.*s state=%s requested=%zu allocator_request=%zu "
                "header=%zu alignment_slack=%zu owned=%zu overhead=%zu\n",
                static_cast<int>(label.size()), label.data(), static_cast<int>(account.size()),
                account.data(), state, bytes.requested, bytes.allocatorRequest, bytes.header,
                bytes.padding, bytes.owned(), bytes.owned() - bytes.requested);
}

void printGlobalAllocationBytes(std::string_view label) {
    constexpr std::array accounts{&gAll, &gTracked, &gUntracked, &gPreparation, &gNonPool};
    constexpr std::array<std::string_view, accounts.size()> names{"all", "tracked", "untracked",
                                                                  "m5", "m5_non_pool"};
    std::array<AllocationSample, accounts.size()> samples{};
    {
        const RegistryLock lock;
        for (std::size_t index = 0; index < accounts.size(); ++index)
            samples[index] = {accounts[index]->bytes, accounts[index]->atOwnedPeak};
    }
    for (std::size_t index = 0; index < samples.size(); ++index) {
        printAllocationBytes(label, names[index], "after_preparation", samples[index].live);
        printAllocationBytes(label, names[index], "at_owned_peak", samples[index].atOwnedPeak);
    }
}

const char *pathText(const std::filesystem::path &value) {
    static thread_local std::string text;
    text = value.string();
    return text.c_str();
}

class SyntheticPcmSource final : public M5PreparationPcmSource {
  public:
    SyntheticPcmSource(std::int64_t frames, std::int32_t rate)
        : end_(frames), rate_(rate), pcm_(static_cast<std::size_t>(frames) * 2) {
        for (std::int64_t frame = 0; frame < frames; ++frame) {
            const auto phase = 2.0 * 3.14159265358979323846 * 220.0 * static_cast<double>(frame) /
                               static_cast<double>(rate);
            const auto value = static_cast<float>(0.12 * std::sin(phase));
            pcm_[static_cast<std::size_t>(frame) * 2] = value;
            pcm_[static_cast<std::size_t>(frame) * 2 + 1] = 0.8F * value;
        }
    }

    bool covers(std::int64_t start, std::int64_t end, std::int32_t rate) const noexcept override {
        return start >= 0 && start <= end && end <= end_ && rate == rate_;
    }

    bool read(std::int64_t start, std::span<float> interleaved) const override {
        if (interleaved.size() % 2 != 0)
            return false;
        const auto frames = static_cast<std::int64_t>(interleaved.size() / 2);
        if (!covers(start, start + frames, rate_))
            return false;
        const auto offset = static_cast<std::size_t>(start) * 2;
        std::copy_n(pcm_.begin() + static_cast<std::ptrdiff_t>(offset), interleaved.size(),
                    interleaved.begin());
        return true;
    }

  private:
    std::int64_t end_;
    std::int32_t rate_;
    std::vector<float> pcm_;
};

std::shared_ptr<const M5PreparationPcmSource> makeSource(std::int64_t frames) {
    M5_PREPARATION_MEMORY(SourcePcm);
    return std::make_shared<const SyntheticPcmSource>(frames, kRate);
}

M5RenderIdentity renderIdentity(std::int64_t frames, std::uint32_t streams) {
    M5RenderIdentity identity{};
    identity.project = 1;
    identity.sourceRevision = 2;
    identity.settingsRevision = 3;
    identity.request = 1;
    identity.sampleRate = static_cast<std::int32_t>(kRate);
    identity.startSample = 0;
    identity.endSample = frames;
    identity.sourcePcm = 13;
    identity.clipGeometry = 1;
    identity.roles = 1;
    identity.leadVocal = 1;
    identity.modulation = (streams & M5ModulationStream) != 0 ? 21 : 0;
    identity.harmonic = (streams & M5HarmonicStream) != 0 ? 22 : 0;
    identity.microTuner = 1;
    identity.reverb = 1;
    identity.tail = 1;
    return identity;
}

struct CategorySample {
    std::size_t baseline = 0;
    std::size_t peak = 0;
    std::size_t after = 0;
    std::size_t ownedBaseline = 0;
    std::size_t ownedPeak = 0;
    std::size_t ownedAfter = 0;
    std::uint64_t allocations = 0;
    std::uint64_t deallocations = 0;
    AllocationSample bytes{};

    std::size_t peakDelta() const noexcept { return subtractAlive(peak, baseline); }
    std::size_t afterDelta() const noexcept { return subtractAlive(after, baseline); }
    std::size_t ownedPeakDelta() const noexcept { return subtractAlive(ownedPeak, ownedBaseline); }
    std::size_t ownedAfterDelta() const noexcept {
        return subtractAlive(ownedAfter, ownedBaseline);
    }
};

struct RunMetrics {
    std::string label;
    std::int64_t frames = 0;
    std::uint32_t streams = 0;
    bool ready = false;
    std::size_t sourceBytes = 0;
    std::size_t residentBytes = 0;
    std::size_t reservedBytes = 0;
    std::uint64_t reservedWorker = 0, reservedPcm = 0, reservedTimeline = 0;
    std::size_t m5Peak = 0;
    std::size_t m5After = 0;
    std::size_t m5OwnedPeak = 0;
    std::size_t m5OwnedAfter = 0;
    std::size_t m5PeakCategorySum = 0;
    std::size_t nonPoolPeak = 0;
    std::size_t nonPoolOwnedPeak = 0;
    std::size_t pcmResidentOwnedPeak = 0;
    std::size_t timelineResidentOwnedPeak = 0;
    long rss = 0;
    GlobalSample globalBaseline{};
    GlobalSample globalAfter{};
    std::array<CategorySample, kCategoryCount> categories{};

    std::size_t peak(Category value) const noexcept {
        return categories[categoryIndex(value)].peakDelta();
    }
};

RunMetrics runPreparation(const std::filesystem::path &root, std::int64_t frames,
                          std::uint32_t streams, std::string_view label,
                          bool includeRoleSources = false, std::size_t generations = 1) {
    const auto runRoot = root / std::string(label);
    std::error_code error;
    std::filesystem::remove_all(runRoot, error);
    error.clear();
    require(std::filesystem::create_directories(runRoot, error) || !error,
            "create witness run directory");

    auto source = makeSource(frames);
    auto vocal =
        includeRoleSources ? makeSource(frames) : std::shared_ptr<const M5PreparationPcmSource>{};
    auto keys =
        includeRoleSources ? makeSource(frames) : std::shared_ptr<const M5PreparationPcmSource>{};
    const auto baseline = liveSnapshot();
    const auto ownedBaseline = ownedLiveSnapshot();
    const auto globalBaseline = globalSnapshot();
    resetPeaks();

    RunMetrics metrics;
    metrics.label = std::string(label);
    metrics.frames = frames;
    metrics.streams = streams;
    metrics.globalBaseline = globalBaseline;
    std::size_t residentBytes = 0;
    {
        const auto ledger = std::make_shared<M5MemoryReservation::Ledger>();
        // Model deferred Live reclamation: resident resources from one generation
        // remain owned while the next generation prepares.
        std::array<std::array<std::shared_ptr<const M5FinalizedResource>, 4>, 2> pins{};
        std::array<std::array<std::shared_ptr<const void>, 4>, 2> exportStores{};
        require(generations <= pins.size(), "unsupported witness generation count");
        for (std::size_t i = 0; i < generations; ++i) {
            auto identity = renderIdentity(frames, streams);
            identity.request += i;
            const M5RenderWorkRequest work{.identity = identity,
                                           .requestGeneration = 1,
                                           .requiredStreams = streams,
                                           .startSample = 0,
                                           .endSample = frames,
                                           .sampleRate = static_cast<std::int32_t>(kRate),
                                           .sourcePcm = source,
                                           .budget = {},
                                           .vocalPcm = vocal,
                                           .keysPcm = keys};
            M5RenderPreparation::Config config;
            config.cacheRoot = runRoot;
            config.partition = 512;
            config.keysRevision = 16;
            const auto reserved = M5RenderPreparation::reservation(config, work);
            M5RenderCoordinator coordinator(nullptr, 2, 1, {}, {}, ledger);
            const M5RenderCoordinator::Request request{.identity = identity,
                                                       .requiredStreams = streams,
                                                       .startSample = 0,
                                                       .endSample = frames,
                                                       .workerTempBytes = reserved.workerTemp,
                                                       .residentPcmBytes = reserved.residentPcm,
                                                       .residentTimelineBytes =
                                                           reserved.residentTimeline,
                                                       .diskCacheBytes = reserved.diskCache,
                                                       .sourcePcm = {},
                                                       .renderFunction = {}};
            require(coordinator.request(request) == M5RenderCoordinator::RequestResult::Accepted &&
                        coordinator.beginRendering(identity),
                    "measured coordinator admission");
            const std::atomic_bool cancel{false};
            M5RenderPreparation preparation(std::move(config));
            preparation.prepare(work, cancel, [&coordinator](M5StreamCompletion completion) {
                require(coordinator.acceptCompletion(std::move(completion)),
                        "measured coordinator completion");
            });
            const auto admitted = ledger->usage();
            if (admitted.aggregate > metrics.reservedBytes) {
                metrics.reservedWorker = admitted.worker;
                metrics.reservedPcm = admitted.pcm;
                metrics.reservedTimeline = admitted.timeline;
                metrics.reservedBytes = admitted.aggregate;
            }
            require(coordinator.acknowledgeWorkerStopped(identity, 1), "measured worker stop");
            const auto *bundle = coordinator.readyResources();
            require(bundle != nullptr, "measured bundle did not reach Ready");
            for (const auto stream : {M5RenderStream::Pcm, M5RenderStream::Modulation,
                                      M5RenderStream::Harmonic, M5RenderStream::KeysWet}) {
                auto &pin = pins[i][static_cast<std::size_t>(stream)];
                pin = bundle->sharedResource(stream);
                if (pin) {
                    residentBytes += pin->metadata().residentBytes;
                    auto &store = exportStores[i][static_cast<std::size_t>(stream)];
                    if (const auto *pcm = dynamic_cast<const M5PcmResource *>(pin.get()))
                        store = pcm->pinStore();
                    else if (const auto *timeline =
                                 dynamic_cast<const M5TimelineResource *>(pin.get()))
                        store = timeline->pinStore();
                    require(store != nullptr, "finalized resource has no export store");
                }
            }
        }
        metrics.ready = true;
        const auto usage = ledger->usage();
        require(usage.worker == 0 && usage.aggregate == usage.pcm + usage.timeline &&
                    usage.aggregate == residentBytes &&
                    usage.peakAggregate == metrics.reservedBytes,
                "resident pins must charge only resident reservations after worker stop");
        pins = {};
        require(ledger->usage().aggregate == 0, "deferred Live ownership leaked a reservation");
        const auto kept = ownedLiveSnapshot();
        for (std::size_t index = 0; index < kCategoryCount; ++index) {
            const auto category = static_cast<Category>(index);
            if (isM5Category(category) && category != Category::Metadata)
                require(kept[index] == ownedBaseline[index], "export retains Live allocations");
        }
        const auto metadataIndex = categoryIndex(Category::Metadata);
        const auto pinnedMetadata =
            subtractAlive(kept[metadataIndex], ownedBaseline[metadataIndex]);
        require(pinnedMetadata > 0, "export store metadata lifetime was not measured");
        exportStores = {};
        const auto released = ownedLiveSnapshot();
        for (std::size_t index = 0; index < kCategoryCount; ++index) {
            if (isM5Category(static_cast<Category>(index)))
                require(released[index] == ownedBaseline[index],
                        "last export owner leaked tracked bytes");
        }
        std::printf("export_lifetime run=%s metadata_owned_bytes=%zu "
                    "live_pool_and_prefetch_owned_bytes=0 live_reserved_bytes=0 maxrss_kib=%ld\n",
                    metrics.label.c_str(), pinnedMetadata, rssKiB());
    }

    const auto after = liveSnapshot();
    metrics.globalAfter = globalSnapshot();
    {
        const RegistryLock lock;
        for (std::size_t index = 0; index < kCategoryCount; ++index) {
            const auto &account = gAccounts[index];
            metrics.categories[index] = {baseline[index],
                                         account.peak,
                                         after[index],
                                         ownedBaseline[index],
                                         account.atOwnedPeak.owned(),
                                         account.bytes.owned(),
                                         account.allocations,
                                         account.deallocations,
                                         {account.bytes, account.atOwnedPeak}};
        }
        metrics.nonPoolPeak = gNonPool.peak;
        metrics.nonPoolOwnedPeak = gNonPool.atOwnedPeak.owned();
        metrics.pcmResidentOwnedPeak = gPcmResident.atOwnedPeak.owned();
        metrics.timelineResidentOwnedPeak = gTimelineResident.atOwnedPeak.owned();
    }

    metrics.sourceBytes = baseline[categoryIndex(Category::SourcePcm)];
    metrics.residentBytes = residentBytes;
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        const auto value = static_cast<Category>(index);
        const auto &sample = metrics.categories[index];
        if (isM5Category(value)) {
            metrics.m5PeakCategorySum += sample.peakDelta();
            metrics.m5After += sample.afterDelta();
        }
    }
    metrics.m5Peak =
        subtractAlive(metrics.globalAfter.preparationPeak, metrics.globalBaseline.preparationLive);
    metrics.m5OwnedPeak = subtractAlive(metrics.globalAfter.preparationOwnedPeak,
                                        metrics.globalBaseline.preparationOwnedLive);
    metrics.m5OwnedAfter = subtractAlive(metrics.globalAfter.preparationOwnedLive,
                                         metrics.globalBaseline.preparationOwnedLive);
    metrics.rss = rssKiB();

    require(metrics.ready, "preparation did not reach Ready");
    require(metrics.m5After == 0 && metrics.m5OwnedAfter == 0, "preparation leaked M5-owned bytes");
    require(metrics.m5Peak <= M5RenderBudget::kAggregate &&
                metrics.m5OwnedPeak <= M5RenderBudget::kAggregate,
            "measured M5 peak exceeds aggregate");
    require(metrics.reservedBytes <= M5RenderBudget::kAggregate,
            "reserved M5 bytes exceed aggregate");

    std::printf("run label=%.*s frames=%lld streams=%u ready=%d source_pcm_bytes=%zu "
                "m5_simultaneous_payload_peak_bytes=%zu m5_simultaneous_owned_peak_bytes=%zu "
                "m5_category_peak_sum_bytes=%zu m5_after_bytes=%zu m5_owned_after_bytes=%zu "
                "resident_bytes=%zu reserved_bytes=%zu maxrss_kib=%ld\n",
                static_cast<int>(metrics.label.size()), metrics.label.data(),
                static_cast<long long>(frames), static_cast<unsigned>(streams),
                metrics.ready ? 1 : 0, metrics.sourceBytes, metrics.m5Peak, metrics.m5OwnedPeak,
                metrics.m5PeakCategorySum, metrics.m5After, metrics.m5OwnedAfter,
                metrics.residentBytes, metrics.reservedBytes, metrics.rss);
    const auto &afterGlobal = metrics.globalAfter;
    std::printf("global run=%.*s tracked_payload_peak=%zu untracked_payload_peak=%zu "
                "all_payload_peak=%zu failed_allocations_total=%llu\n",
                static_cast<int>(metrics.label.size()), metrics.label.data(),
                afterGlobal.trackedPeak, afterGlobal.untrackedPeak, afterGlobal.allPeak,
                static_cast<unsigned long long>(afterGlobal.failedAllocations));
    printGlobalAllocationBytes(metrics.label);
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        const auto &sample = metrics.categories[index];
        const auto name = categoryName(static_cast<Category>(index));
        std::printf("category run=%.*s name=%.*s baseline=%zu peak=%zu after=%zu peak_delta=%zu "
                    "after_delta=%zu owned_baseline=%zu owned_peak=%zu owned_after=%zu "
                    "owned_peak_delta=%zu owned_after_delta=%zu allocations_total=%llu "
                    "deallocations_total=%llu\n",
                    static_cast<int>(metrics.label.size()), metrics.label.data(),
                    static_cast<int>(name.size()), name.data(), sample.baseline, sample.peak,
                    sample.after, sample.peakDelta(), sample.afterDelta(), sample.ownedBaseline,
                    sample.ownedPeak, sample.ownedAfter, sample.ownedPeakDelta(),
                    sample.ownedAfterDelta(), static_cast<unsigned long long>(sample.allocations),
                    static_cast<unsigned long long>(sample.deallocations));
        printAllocationBytes(metrics.label, name, "category_after_preparation", sample.bytes.live);
        printAllocationBytes(metrics.label, name, "category_at_owned_peak",
                             sample.bytes.atOwnedPeak);
    }
    return metrics;
}

void verifyContract() {
    require(M5RenderPreparation::kSampleRate == 48000, "preparation sample rate");
    require(M5RenderPreparation::kDefaultPrefetchFrames == 96000, "default prefetch frames");
    require(M5RenderPreparation::kDefaultPrefetchFrames == 2 * M5RenderPreparation::kSampleRate,
            "default prefetch is two seconds");
    require(M5RenderPreparation::kWorkerWorkspaceBytes == 4 * kMiB, "worker workspace is 4 MiB");
    require(M5RenderBudget::kWorkerTemp == 128 * kMiB, "worker/temp budget");
    require(M5RenderBudget::kResidentPcm == 64 * kMiB, "resident PCM budget");
    require(M5RenderBudget::kResidentTimeline == 32 * kMiB, "resident timeline budget");
    require(M5RenderBudget::kAggregate == 224 * kMiB, "aggregate budget");
    require(M5RenderBudget::kDiskCache == 1024 * kMiB, "disk cache budget");
    require(M5RenderPreparation::kWorkerWorkspaceBytes <= M5RenderBudget::kWorkerTemp,
            "worker workspace fits worker/temp budget");

    const auto pcmSeconds = static_cast<double>(M5RenderPreparation::kPcmSlots) *
                            M5RenderPreparation::kMaxPcmPageFrames / kRate;
    std::printf(
        "contract sample_rate=48000 prefetch_frames=96000 prefetch_ms=2000 "
        "worker_workspace_bytes=%llu worker_budget_bytes=%llu resident_pcm_budget_bytes=%llu "
        "resident_timeline_budget_bytes=%llu aggregate_budget_bytes=%llu "
        "disk_budget_bytes=%llu pcm_pool_seconds=%.6f\n",
        static_cast<unsigned long long>(M5RenderPreparation::kWorkerWorkspaceBytes),
        static_cast<unsigned long long>(M5RenderBudget::kWorkerTemp),
        static_cast<unsigned long long>(M5RenderBudget::kResidentPcm),
        static_cast<unsigned long long>(M5RenderBudget::kResidentTimeline),
        static_cast<unsigned long long>(M5RenderBudget::kAggregate),
        static_cast<unsigned long long>(M5RenderBudget::kDiskCache), pcmSeconds);
}

void verifyLengthScaling(const std::filesystem::path &root) {
    constexpr std::uint32_t streams = M5PcmStream | M5ModulationStream | M5HarmonicStream;
    const auto shortRun = runPreparation(root / "scale-2s", 2 * kRate, streams, "scale-2s");
    const auto mediumRun = runPreparation(root / "scale-15s", 15 * kRate, streams, "scale-15s");
    const auto longRun = runPreparation(root / "scale-60s", 60 * kRate, streams, "scale-60s");

    require(shortRun.residentBytes == mediumRun.residentBytes &&
                mediumRun.residentBytes == longRun.residentBytes,
            "resident capacity changed with source length");
    for (const auto category : {Category::PcmPool, Category::TimelinePool, Category::PcmPrefetch,
                                Category::TimelinePrefetch}) {
        require(shortRun.peak(category) == mediumRun.peak(category) &&
                    mediumRun.peak(category) == longRun.peak(category),
                "fixed page/prefetch capacity changed with source length");
    }
    for (const auto category : {Category::Analysis, Category::MicroTuner, Category::SpectralScratch,
                                Category::Metadata}) {
        require(longRun.peak(category) <= shortRun.peak(category) + kMiB,
                "incremental category grew beyond a bounded allowance");
    }
    require(mediumRun.m5Peak <= shortRun.m5Peak + 2 * kMiB &&
                longRun.m5Peak <= shortRun.m5Peak + 2 * kMiB,
            "total M5 peak grew with source length");
    require(longRun.sourceBytes > 5 * shortRun.sourceBytes,
            "source PCM ownership did not grow with source length");

    std::printf("scaling source_grows=%d m5_peak_2s=%zu m5_peak_15s=%zu m5_peak_60s=%zu "
                "resident_2s=%zu resident_60s=%zu PASS\n",
                longRun.sourceBytes > 5 * shortRun.sourceBytes ? 1 : 0, shortRun.m5Peak,
                mediumRun.m5Peak, longRun.m5Peak, shortRun.residentBytes, longRun.residentBytes);
}

void verifyFullPreparation(const std::filesystem::path &root) {
    constexpr std::uint32_t streams =
        M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;
    const auto full = runPreparation(root / "full-2s", 2 * kRate, streams, "full-2s", true, 2);
    require(full.peak(Category::Analysis) != 0, "incremental analysis category was not measured");
    require(full.peak(Category::MicroTuner) != 0, "MicroTuner category was not measured");
    require(full.peak(Category::KeysTail) != 0, "KeysTail category was not measured");
    require(full.peak(Category::SpectralScratch) != 0,
            "FFT/resampler scratch category was not measured");
    require(full.peak(Category::PcmPool) != 0, "PCM page pool category was not measured");
    require(full.peak(Category::TimelinePool) != 0, "timeline page pool category was not measured");
    require(full.peak(Category::PcmPrefetch) != 0 && full.peak(Category::TimelinePrefetch) != 0,
            "prefetch categories were not measured");
    require(full.peak(Category::Metadata) != 0, "bundle metadata category was not measured");
    require(full.nonPoolOwnedPeak <= M5RenderBudget::kWorkerTemp,
            "measured non-pool preparation peak exceeds worker/temp budget");
    const auto pcmPeak = full.pcmResidentOwnedPeak;
    const auto timelinePeak = full.timelineResidentOwnedPeak;
    require(pcmPeak <= M5RenderBudget::kResidentPcm &&
                timelinePeak <= M5RenderBudget::kResidentTimeline,
            "measured page-pool peak exceeds category budget");
    std::printf("preparation_metrics sample_rate=%lld frames=%lld streams=%u generations=2 "
                "worker_non_pool_peak_bytes=%zu pcm_resident_peak_bytes=%zu "
                "timeline_resident_peak_bytes=%zu aggregate_owned_peak_bytes=%zu "
                "reserved_bytes=%zu reserved_worker_bytes=%llu reserved_pcm_bytes=%llu "
                "reserved_timeline_bytes=%llu retained_after_bytes=%zu\n",
                static_cast<long long>(kRate), static_cast<long long>(full.frames),
                static_cast<unsigned>(full.streams), full.nonPoolOwnedPeak, pcmPeak, timelinePeak,
                full.m5OwnedPeak, full.reservedBytes,
                static_cast<unsigned long long>(full.reservedWorker),
                static_cast<unsigned long long>(full.reservedPcm),
                static_cast<unsigned long long>(full.reservedTimeline), full.m5OwnedAfter);
    std::printf("worker_workspace declared_bytes=%llu measured_non_pool_payload_peak_bytes=%zu "
                "measured_non_pool_owned_peak_bytes=%zu "
                "within_declared=%d reserved_bytes=%zu measured_peak_bytes=%zu "
                "reserved_vs_measured=%.3f\n",
                static_cast<unsigned long long>(M5RenderPreparation::kWorkerWorkspaceBytes),
                full.nonPoolPeak, full.nonPoolOwnedPeak,
                full.nonPoolOwnedPeak <= M5RenderPreparation::kWorkerWorkspaceBytes ? 1 : 0,
                full.reservedBytes, full.m5Peak,
                full.m5Peak == 0
                    ? 0.0
                    : static_cast<double>(full.reservedBytes) / static_cast<double>(full.m5Peak));
}

std::size_t categoryPeakDelta(Category value, std::size_t baseline) noexcept {
    const RegistryLock lock;
    return subtractAlive(gAccounts[categoryIndex(value)].peak, baseline);
}

void verifyDspPdcReservation() {
    const auto baseline = liveSnapshot();
    resetPeaks();
    M5SignalPath path;
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = false;
    config.sampleRate = static_cast<std::int32_t>(kRate);
    bool prepared = false;
    {
        M5_PREPARATION_MEMORY(DspPdc);
        prepared = path.prepare(config);
    }
    const auto preparedBytes = path.preparedBytes();
    const auto latency = path.latencySamples();
    const auto peak =
        categoryPeakDelta(Category::DspPdc, baseline[categoryIndex(Category::DspPdc)]);
    require(prepared, "DSP/PDC signal path did not prepare");
    require(path.status() == M5PathStatus::Ready, "DSP/PDC signal path is not Ready");
    require(preparedBytes != 0, "DSP/PDC prepared reservation is zero");
    require(latency >= 0, "DSP/PDC latency is negative");
    require(peak <= M5RenderBudget::kResidentTimeline,
            "DSP/PDC heap reservation exceeds resident-timeline budget");
    std::printf("dsp_pdc prepared=%d prepared_bytes=%zu latency_samples=%lld heap_peak_bytes=%zu "
                "within_timeline_budget=%d\n",
                prepared ? 1 : 0, preparedBytes, static_cast<long long>(latency), peak,
                peak <= M5RenderBudget::kResidentTimeline ? 1 : 0);
}

M5RenderCoordinator::Request admissionRequest(std::uint64_t requestNumber,
                                              std::uint64_t workerTempBytes,
                                              std::uint64_t residentPcmBytes,
                                              std::uint64_t residentTimelineBytes,
                                              std::uint64_t diskCacheBytes) {
    M5RenderIdentity identity{};
    identity.project = 1;
    identity.sourceRevision = 2;
    identity.settingsRevision = 3;
    identity.request = requestNumber;
    identity.sampleRate = static_cast<std::int32_t>(kRate);
    identity.startSample = 0;
    identity.endSample = 4096;
    return {.identity = identity,
            .requiredStreams = M5PcmStream,
            .startSample = 0,
            .endSample = 4096,
            .reservationBytes = 0,
            .workerTempBytes = workerTempBytes,
            .residentPcmBytes = residentPcmBytes,
            .residentTimelineBytes = residentTimelineBytes,
            .aggregateBytes = 0,
            .diskCacheBytes = diskCacheBytes,
            .sourcePcm = nullptr,
            .renderFunction = {},
            .vocalPcm = {},
            .keysPcm = {}};
}

M5StreamCompletion memoryCompletion(const M5RenderIdentity &identity, std::uint64_t generation,
                                    M5RenderStream stream, std::uint64_t dependency = 0) {
    M5FinalizedResource::Metadata metadata{};
    metadata.stream = stream;
    metadata.dependencyIdentity = dependency;
    metadata.sampleRate = identity.sampleRate;
    metadata.startSample = identity.startSample;
    metadata.endSample = identity.endSample;
    metadata.residentBytes = 1;
    return {identity,
            generation,
            stream,
            dependency,
            identity.sampleRate,
            identity.startSample,
            identity.endSample,
            M5CompletionStatus::Ready,
            std::make_unique<M5MemoryResource>(metadata)};
}

struct Counters {
    std::uint64_t reserved = 0;
    std::uint64_t worker = 0;
    std::uint64_t pcm = 0;
    std::uint64_t timeline = 0;
    std::uint64_t disk = 0;
    std::size_t resident = 0;
};

Counters counters(const M5RenderCoordinator &coordinator) {
    return {coordinator.reservedBytes(),    coordinator.workerTempBytes(),
            coordinator.residentPcmBytes(), coordinator.residentTimelineBytes(),
            coordinator.diskCacheBytes(),   coordinator.residentBundleCount()};
}

void requireZero(const Counters &value) {
    require(value.reserved == 0 && value.worker == 0 && value.pcm == 0 && value.timeline == 0 &&
                value.disk == 0 && value.resident == 0,
            "coordinator counters are not zero");
}

void requireSame(const Counters &left, const Counters &right) {
    require(left.reserved == right.reserved && left.worker == right.worker &&
                left.pcm == right.pcm && left.timeline == right.timeline &&
                left.disk == right.disk && left.resident == right.resident,
            "coordinator counters changed unexpectedly");
}

void verifyCategoryBoundary(std::string_view name,
                            std::uint64_t M5RenderCoordinator::Request::*category,
                            std::uint64_t limit) {
    M5Quota quota(2 * M5RenderBudget::kDiskCache + M5RenderBudget::kWorkerTemp);
    M5RenderCoordinator coordinator(&quota, 2, 1);
    auto request = admissionRequest(1, 0, 0, 0, 0);
    request.*category = limit + 1;
    require(coordinator.request(request) == M5RenderCoordinator::RequestResult::ResourceLimited,
            "over-budget request was admitted");
    requireZero(counters(coordinator));
    require(quota.used() == 0, "rejected request reserved quota");

    for (const auto bytes : {limit - 1, limit}) {
        ++request.identity.request;
        request.*category = bytes;
        require(coordinator.request(request) == M5RenderCoordinator::RequestResult::Accepted,
                "within-budget request was rejected");
        const auto admitted = counters(coordinator);
        require(admitted.reserved == request.workerTempBytes &&
                    admitted.worker == request.workerTempBytes &&
                    admitted.pcm == request.residentPcmBytes &&
                    admitted.timeline == request.residentTimelineBytes &&
                    admitted.disk == request.diskCacheBytes && admitted.resident == 1,
                "admitted counters do not match the request");
        require(quota.used() == request.workerTempBytes,
                "admitted quota does not match worker/temp");
        const auto generation = coordinator.generation() - 1;
        require(coordinator.cancel(request.identity), "request could not be cancelled");
        require(coordinator.acknowledgeWorkerStopped(request.identity, generation),
                "cancelled request's worker stop was not acknowledged");
        requireZero(counters(coordinator));
        require(quota.used() == 0, "cancelled request did not release quota");
    }
    std::printf(
        "admission name=%.*s limit=%llu below=PASS exact=PASS over_reject=PASS no_partial=PASS\n",
        static_cast<int>(name.size()), name.data(), static_cast<unsigned long long>(limit));
}

void verifyBackingMetadataAdmission() {
    auto ledger = std::make_shared<M5MemoryReservation::Ledger>();
    const M5MetadataAllocator<char> allocator{ledger, M5RenderBudget::kAggregate};
    for (const auto length : {63u, 511u, 1023u}) {
        const std::string path(length, 'p');
        std::uint64_t bytes = 0;
        {
            const M5CachePath accounted(path.c_str(), allocator);
            bytes = ledger->usage().aggregate;
            require(bytes >= length + 1, "variable-length path bytes were not reserved");
        }
        for (const auto available : {bytes - 1, bytes, bytes + 1}) {
            const auto occupied = M5RenderBudget::kAggregate - available;
            // Existing owners fill the ledger up to the tested boundary.
            const M5RenderBudget limits{};
            const auto live = M5MemoryReservation::acquire(
                ledger,
                {limits.workerTemp, limits.residentPcm,
                 occupied - limits.workerTemp - limits.residentPcm, 0, occupied, 0},
                limits);
            require(live.resident != nullptr, "could not arrange metadata boundary");
            bool admitted = false;
            try {
                const M5CachePath accounted(path.c_str(), allocator);
                admitted = true;
                require(ledger->usage().aggregate == occupied + bytes,
                        "backing path was charged twice or not up to the boundary");
            } catch (const std::bad_alloc &) {
            }
            require(admitted == (available >= bytes) && ledger->usage().aggregate == occupied,
                    "metadata admission or final release violated the aggregate limit");
        }
    }
    require(ledger->usage().aggregate == 0, "metadata boundary leaked a reservation");
}

void verifyAdmission() {
    using Request = M5RenderCoordinator::Request;
    verifyCategoryBoundary("worker_temp", &Request::workerTempBytes, M5RenderBudget::kWorkerTemp);
    verifyCategoryBoundary("resident_pcm", &Request::residentPcmBytes,
                           M5RenderBudget::kResidentPcm);
    verifyCategoryBoundary("resident_timeline", &Request::residentTimelineBytes,
                           M5RenderBudget::kResidentTimeline);
    verifyCategoryBoundary("disk_cache", &Request::diskCacheBytes, M5RenderBudget::kDiskCache);

    M5Quota quota(2 * M5RenderBudget::kDiskCache + M5RenderBudget::kWorkerTemp);
    Counters exactCounters;
    {
        M5RenderCoordinator coordinator(&quota, 2, 1);
        const auto exact =
            admissionRequest(1, M5RenderBudget::kWorkerTemp, M5RenderBudget::kResidentPcm,
                             M5RenderBudget::kResidentTimeline, M5RenderBudget::kDiskCache);
        require(coordinator.request(exact) == M5RenderCoordinator::RequestResult::Accepted,
                "aggregate-exact request was rejected");
        exactCounters = counters(coordinator);
        require(exactCounters.worker == M5RenderBudget::kWorkerTemp &&
                    exactCounters.pcm == M5RenderBudget::kResidentPcm &&
                    exactCounters.timeline == M5RenderBudget::kResidentTimeline &&
                    exactCounters.worker + exactCounters.pcm + exactCounters.timeline ==
                        M5RenderBudget::kAggregate,
                "aggregate-exact counters are wrong");
        require(coordinator.beginRendering(exact.identity), "aggregate-exact render did not start");
        require(
            coordinator.acceptCompletion(memoryCompletion(exact.identity, 1, M5RenderStream::Pcm)),
            "aggregate-exact completion was rejected");
        require(coordinator.activateAtStoppedBoundary(exact.identity),
                "aggregate-exact bundle was not activated");
        auto second = admissionRequest(2, 1, 0, 0, 0);
        require(coordinator.request(second) == M5RenderCoordinator::RequestResult::ResourceLimited,
                "concurrent over-budget request was admitted");
        requireSame(counters(coordinator), exactCounters);
        require(coordinator.acknowledgeWorkerStopped(exact.identity, 1),
                "aggregate-exact worker stop was not acknowledged");
        std::printf("admission aggregate exact=PASS concurrent_reject=PASS no_partial=PASS "
                    "worker=%llu pcm=%llu timeline=%llu sum=%llu\n",
                    static_cast<unsigned long long>(exactCounters.worker),
                    static_cast<unsigned long long>(exactCounters.pcm),
                    static_cast<unsigned long long>(exactCounters.timeline),
                    static_cast<unsigned long long>(exactCounters.worker + exactCounters.pcm +
                                                    exactCounters.timeline));
    }
    require(quota.used() == 0, "active aggregate request did not release quota on destruction");

    M5Quota tightQuota(M5RenderBudget::kWorkerTemp);
    M5RenderCoordinator::ResourceBudget tight{};
    tight.aggregate = M5RenderBudget::kAggregate - 1;
    M5RenderCoordinator tightCoordinator(&tightQuota, 2, 1, tight);
    require(tightCoordinator.request(admissionRequest(1, M5RenderBudget::kWorkerTemp,
                                                      M5RenderBudget::kResidentPcm,
                                                      M5RenderBudget::kResidentTimeline, 0)) ==
                M5RenderCoordinator::RequestResult::ResourceLimited,
            "aggregate-over request was admitted");
    requireZero(counters(tightCoordinator));
    require(tightQuota.used() == 0, "aggregate-over request reserved quota");
    const auto below =
        admissionRequest(2, M5RenderBudget::kWorkerTemp, M5RenderBudget::kResidentPcm,
                         M5RenderBudget::kResidentTimeline - 1, 0);
    require(tightCoordinator.request(below) == M5RenderCoordinator::RequestResult::Accepted &&
                tightCoordinator.aggregateBytes() == M5RenderBudget::kAggregate - 1,
            "aggregate-below request was rejected");
    std::printf("admission aggregate below=PASS over_reject=PASS no_partial=PASS\n");
}

void verifyLifecycle() {
    M5Quota quota(1 * kMiB);
    M5RenderCoordinator coordinator(&quota, 3, 1);
    const auto first = admissionRequest(1, 100, 50, 25, 10);
    const auto second = admissionRequest(2, 200, 100, 50, 20);
    require(coordinator.request(first) == M5RenderCoordinator::RequestResult::Accepted,
            "lifecycle first request");
    require(coordinator.beginRendering(first.identity), "lifecycle first render");
    require(coordinator.acceptCompletion(memoryCompletion(first.identity, 1, M5RenderStream::Pcm)),
            "lifecycle first completion");
    require(coordinator.acknowledgeWorkerStopped(first.identity, 1), "lifecycle first stop");
    require(coordinator.activateAtStoppedBoundary(first.identity), "lifecycle first activation");
    const auto active = counters(coordinator);

    require(coordinator.request(second) == M5RenderCoordinator::RequestResult::Accepted,
            "lifecycle second request");
    require(coordinator.state() == M5RenderCoordinator::State::Pending,
            "lifecycle second request is not Pending");
    const auto pending = counters(coordinator);
    require(pending.worker == active.worker + second.workerTempBytes &&
                pending.pcm == active.pcm + second.residentPcmBytes &&
                pending.timeline == active.timeline + second.residentTimelineBytes,
            "pending reservation is not additive");

    require(coordinator.beginRendering(second.identity), "lifecycle second render");
    require(coordinator.acceptCompletion(memoryCompletion(second.identity, 2, M5RenderStream::Pcm)),
            "lifecycle second completion");
    require(coordinator.acknowledgeWorkerStopped(second.identity, 2), "lifecycle second stop");
    require(coordinator.activateAtStoppedBoundary(second.identity), "lifecycle second activation");
    const auto retiring = counters(coordinator);
    require(retiring.worker == 0 &&
                retiring.pcm == first.residentPcmBytes + second.residentPcmBytes &&
                retiring.timeline == first.residentTimelineBytes + second.residentTimelineBytes &&
                coordinator.residentBundleCount() == 2,
            "retiring reservation is not held");
    require(!coordinator.reclaimRetired(), "retiring bundle was reclaimed before acknowledgement");
    require(coordinator.acknowledgeActiveRead(first.identity, 1),
            "retiring callback read acknowledgement");
    require(coordinator.reclaimRetired(),
            "retiring bundle was not reclaimed after acknowledgement");
    const auto reclaimed = counters(coordinator);
    require(reclaimed.worker == 0 && reclaimed.pcm == second.residentPcmBytes &&
                reclaimed.timeline == second.residentTimelineBytes && reclaimed.resident == 1,
            "reclaimed counters do not match the active bundle");
    std::printf("lifecycle active_reserved=%llu pending_reserved=%llu retiring_reserved=%llu "
                "reclaimed_reserved=%llu resident_before_reclaim=2 resident_after_reclaim=1 PASS\n",
                static_cast<unsigned long long>(active.reserved),
                static_cast<unsigned long long>(pending.reserved),
                static_cast<unsigned long long>(retiring.reserved),
                static_cast<unsigned long long>(reclaimed.reserved));
}

void verifyCancelledButRunning() {
    struct WorkerGate {
        std::atomic_bool started{false};
        std::atomic_bool released{false};

        void open() noexcept {
            released.store(true, std::memory_order_release);
            released.notify_one();
        }
    } gate;
    M5Quota quota(1 * kMiB);
    M5RenderCoordinator coordinator(&quota, 2, 1);
    struct OpenOnExit {
        WorkerGate &gate;
        ~OpenOnExit() { gate.open(); }
    } openOnExit{gate};
    auto request = admissionRequest(1, 300, 150, 75, 30);
    request.renderFunction = [&gate](const M5RenderWorkRequest &, const std::atomic_bool &,
                                     M5RenderWorker::CompletionSink) {
        gate.started.store(true, std::memory_order_release);
        gate.released.wait(false, std::memory_order_acquire);
    };
    require(coordinator.request(request) == M5RenderCoordinator::RequestResult::Accepted,
            "cancelled-running request");
    require(coordinator.beginRendering(request.identity), "cancelled-running render");
    const auto startDeadline = Clock::now() + std::chrono::seconds(10);
    while (!gate.started.load(std::memory_order_acquire) && Clock::now() < startDeadline)
        std::this_thread::yield();
    require(gate.started.load(std::memory_order_acquire), "cancelled-running render did not start");

    require(coordinator.cancel(request.identity), "cancelled-running cancel");
    const auto cancelled = counters(coordinator);
    require(cancelled.worker == request.workerTempBytes &&
                cancelled.pcm == request.residentPcmBytes &&
                cancelled.timeline == request.residentTimelineBytes && cancelled.resident == 1 &&
                quota.used() == request.workerTempBytes,
            "cancelled-but-running reservation was released before the stop barrier");
    require(coordinator.advance() == 0, "advance crossed an unreleased stop barrier");
    requireSame(counters(coordinator), cancelled);

    gate.open();
    const auto stopDeadline = Clock::now() + std::chrono::seconds(10);
    while ((coordinator.reservedBytes() != 0 || coordinator.residentBundleCount() != 0) &&
           Clock::now() < stopDeadline) {
        static_cast<void>(coordinator.advance());
        std::this_thread::yield();
    }
    requireZero(counters(coordinator));
    require(quota.used() == 0, "cancelled-running quota was not released after stop");
    std::printf("cancelled_running before_release_reserved=%llu before_release_resident=1 "
                "after_release_reserved=0 after_release_resident=0 stop_barrier=PASS PASS\n",
                static_cast<unsigned long long>(cancelled.reserved));
}

using Engine = daw::AudioEngine;
constexpr std::uint32_t kProductionStreams =
    M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;
constexpr std::int64_t kProductionFrames = 16384;

struct CompletionGate {
    static inline CompletionGate *current = nullptr;
    std::atomic_bool armed{false};
    std::binary_semaphore entered{0};
    std::counting_semaphore<> resume{0};

    CompletionGate() {
        current = this;
        daw::test::beforeM5WorkerCompletion = [](const M5StreamCompletion &completion) {
            if (completion.status == M5CompletionStatus::Ready && current->armed.exchange(false)) {
                current->entered.release();
                current->resume.acquire();
            }
        };
    }
    ~CompletionGate() {
        daw::test::beforeM5WorkerCompletion = nullptr;
        current = nullptr;
    }
};

void setUpProductionEngine(Engine &engine) {
    constexpr std::array roles{dsp::TrackRole::Bass, dsp::TrackRole::Vocal, dsp::TrackRole::Keys};
    for (std::size_t track = 0; track < roles.size(); ++track) {
        engine.setTrackRole(track, roles[track]);
        engine.setTrackReverbSend(track, 0.5F);
        auto payload = [&] {
            M5_PREPARATION_MEMORY(SourcePcm);
            std::vector<float> samples(2 * kProductionFrames);
            constexpr std::array periods{436, 73, 109};
            for (std::int64_t frame = 0; frame < kProductionFrames; ++frame) {
                const double phase = 6.283185307179586 * (frame % periods[track]) / periods[track];
                samples[2 * frame] = samples[2 * frame + 1] =
                    static_cast<float>(0.32 * std::sin(phase));
            }
            return std::make_shared<const Engine::ClipPayload>(samples, kRate, 2,
                                                               kProductionFrames);
        }();
        // Two descriptors share one backing allocation. The worker borrows the
        // same project samples across descriptors and across generations.
        require(
            engine.addPreparedClip(track, 2 * track + 1, payload, 0, 0, kProductionFrames / 2) &&
                engine.addPreparedClip(track, 2 * track + 2, payload, kProductionFrames / 2,
                                       kProductionFrames / 2, kProductionFrames / 2),
            "attach production witness source");
    }
    engine.beginM5ResourceUpdate();
    const bool published = engine.publishM5ProjectContext("production-memory-witness", 1);
    engine.finishM5ResourceUpdate(published, published);
    require(published, "publish production witness project");
    const auto context = engine.m5ProjectContext().value();
    const auto ack = engine.updateM5Configuration(
        {.projectId = context.projectId,
         .sessionGeneration = context.sessionGeneration,
         .engineEpoch = context.engineEpoch,
         .sourceRevision = context.sourceRevision,
         .expectedSettingsRevision = context.settingsRevision,
         .wireVersion = Engine::kM5ConfigurationWireVersion,
         .algorithmVersion = Engine::kM5PreparationAlgorithmVersion,
         .cacheVersion = M5PcmStore::kFormatVersion,
         .enabled = true,
         .keysTailEnabled = true,
         .glue = {.enabled = true, .driveDb = 12, .bias = 0.3, .mix = 1}});
    require(ack.result == Engine::M5ConfigurationResult::Accepted,
            "set production witness configuration");
}

void printProductionLifetime(const char *stage, std::uint64_t disk) {
    const auto usage = Engine::m5MemoryUsageForTest();
    AllocationBytes pcm, timeline, metadata, memory, nonPool, source;
    {
        const RegistryLock lock;
        pcm = gPcmResident.bytes;
        timeline = gTimelineResident.bytes;
        metadata = gAccounts[categoryIndex(Category::Metadata)].bytes;
        memory = gPreparation.bytes;
        nonPool = gNonPool.bytes;
        source = gAccounts[categoryIndex(Category::SourcePcm)].bytes;
    }
    std::printf(
        "production_lifetime stage=%s worker_reserved=%llu pcm_reserved=%llu "
        "timeline_reserved=%llu aggregate_reserved=%llu disk_reserved=%llu "
        "tracked_m5_owned=%zu tracked_m5_requested=%zu witness_headers=%zu "
        "witness_alignment_padding=%zu worker_domain_requested=%zu "
        "pcm_requested=%zu pcm_witness_headers=%zu pcm_witness_padding=%zu "
        "timeline_requested=%zu timeline_witness_headers=%zu "
        "timeline_witness_padding=%zu metadata_requested=%zu "
        "borrowed_source_requested=%zu\n",
        stage, static_cast<unsigned long long>(usage.worker),
        static_cast<unsigned long long>(usage.pcm), static_cast<unsigned long long>(usage.timeline),
        static_cast<unsigned long long>(usage.aggregate), static_cast<unsigned long long>(disk),
        memory.owned(), memory.requested, memory.header, memory.padding, nonPool.requested,
        pcm.requested, pcm.header, pcm.padding, timeline.requested, timeline.header,
        timeline.padding, metadata.requested, source.requested);
    std::fflush(stdout);
    // With no worker, the Live pools, metadata and export pins must match
    // their reservations exactly. Running work retains its bounded workspace.
    require(usage.worker ? memory.requested <= usage.aggregate
                         : memory.requested == usage.aggregate,
            stage);
}

bool canLockCacheRoot(const std::filesystem::path &root) {
    const int descriptor = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(descriptor >= 0, "open cache root for independent lease check");
    const int result = ::flock(descriptor, LOCK_EX | LOCK_NB);
    const int lockError = errno;
    ::close(descriptor);
    require(result == 0 || lockError == EWOULDBLOCK, "unexpected cache root flock failure");
    return result == 0;
}

void verifyCacheRootAccounting(const std::filesystem::path &root) {
    const auto firstRoot = std::filesystem::canonical(root) / "accounted-first-cache-root";
    const auto secondRoot = firstRoot.parent_path() / "accounted-second-cache-root";
    std::filesystem::create_directory(firstRoot);
    std::filesystem::create_directory(secondRoot);
    const auto memory = std::make_shared<M5MemoryReservation::Ledger>();
    const M5MetadataAllocator<char> allocator{memory, M5RenderBudget::kAggregate};
    auto disk = std::make_shared<M5DiskReservation::Ledger>(0, allocator);
    const auto baseline = globalSnapshot();
    const auto index = categoryIndex(Category::Metadata);
    const auto metadataBaseline = liveSnapshot()[index];
    const auto metadataOwnedBaseline = ownedLiveSnapshot()[index];
    const auto sample = [&](const char *stage, std::uint64_t diskBytes) {
        const auto usage = memory->usage();
        const auto requested = liveSnapshot()[index] - metadataBaseline;
        const auto owned = ownedLiveSnapshot()[index] - metadataOwnedBaseline;
        const auto all = globalSnapshot();
        std::printf("cache_root_accounting stage=%s category=bundle_metadata requested=%zu "
                    "owned=%zu reserved=%llu disk=%llu first_locked=%d second_locked=%d\n",
                    stage, requested, owned, static_cast<unsigned long long>(usage.aggregate),
                    static_cast<unsigned long long>(diskBytes), !canLockCacheRoot(firstRoot),
                    !canLockCacheRoot(secondRoot));
        std::fflush(stdout);
        require(requested == usage.metadata && requested == usage.aggregate &&
                    all.preparationLive == baseline.preparationLive + requested &&
                    all.preparationOwnedLive == baseline.preparationOwnedLive + owned,
                "root registry bytes did not match metadata-only reservation");
        return requested;
    };
    require(sample("before", disk->load()) == 0, "cache root test started with a charge");
    require(disk->reconcile(firstRoot), "reconcile first cache root");
    const auto first = sample("first", disk->load());
    require(first > firstRoot.native().size() + 1 && !canLockCacheRoot(firstRoot),
            "first root path and registry storage must be charged and locked");
    const auto ownedFirst = globalSnapshot().preparationOwnedLive;
    require(disk->reconcile(firstRoot) && sample("repeat", disk->load()) == first &&
                globalSnapshot().preparationOwnedLive == ownedFirst,
            "repeat reconciliation must share the retained lease without a second charge");
    require(disk->reconcile(secondRoot), "reconcile another cache root");
    const auto second = sample("second", disk->load());
    require(second > first + secondRoot.native().size() + 1 && !canLockCacheRoot(secondRoot),
            "multiple roots must charge registry capacity growth and retain both leases");
    require(disk->load() == 0, "empty roots must not consume disk quota");
    auto diskPin = M5DiskReservation::acquire(disk, 7, M5RenderBudget::kDiskCache);
    require(diskPin && disk->load() == 7, "acquire disk pin for root lease lifetime");
    const std::weak_ptr<M5DiskReservation::Ledger> pinnedLedger = disk;
    disk.reset();
    require(!pinnedLedger.expired() && !canLockCacheRoot(firstRoot) &&
                !canLockCacheRoot(secondRoot) &&
                sample("disk_pin_only", pinnedLedger.lock()->load()) == second,
            "last disk reservation must keep both root leases and their charges");
    diskPin.reset();
    require(pinnedLedger.expired() && canLockCacheRoot(firstRoot) && canLockCacheRoot(secondRoot) &&
                sample("destruction", 0) == 0,
            "last disk owner must release path, capacity and both descriptors");

    // Allow the next path to allocate, but deny the vector's larger capacity.
    const auto pathBytes = secondRoot.native().size() + 1;
    const M5MetadataAllocator<char> constrained{memory, first + pathBytes};
    M5DiskReservation::Ledger limited(0, constrained);
    require(limited.reconcile(firstRoot), "register first root under the constrained budget");
    require(!limited.reconcile(secondRoot) && limited.load() == 0 &&
                sample("rollback", limited.load()) == first && !canLockCacheRoot(firstRoot) &&
                canLockCacheRoot(secondRoot),
            "failed capacity growth must roll back the new path, lease and disk admission");
    require(limited.reconcile(firstRoot) && sample("rollback_repeat", limited.load()) == first,
            "failed growth must preserve the original registry entry");
}

void verifyProductionOwnership(const std::filesystem::path &root) {
    using Result = M5RenderCoordinator::RequestResult;
    using State = M5RenderCoordinator::State;
    CompletionGate gate;
    auto disk = std::make_shared<M5DiskReservation::Ledger>(0, Engine::m5ExportAllocator());
    auto engine = std::make_unique<Engine>(disk);
    std::unique_ptr<Engine> replacement;
    struct ReleaseOnExit {
        CompletionGate &gate;
        ~ReleaseOnExit() { gate.resume.release(); }
    } releaseOnExit{gate};
    setUpProductionEngine(*engine);
    const auto submit = [](Engine &target, const std::filesystem::path &cache) {
        return target.submitCurrentM5Preparation("production-memory-witness", 1, kProductionStreams,
                                                 1, cache);
    };
    const auto stop = [](Engine &target, const Engine::M5PreparationStatus &request) {
        require(request.requestedIdentity && request.preparationGeneration &&
                    target.waitForM5WorkerStoppedForTest(*request.requestedIdentity,
                                                         request.preparationGeneration),
                "production worker stopped barrier");
    };
    const auto base = ownedLiveSnapshot();
    const auto baseline = globalSnapshot();
    require(Engine::m5MemoryUsageForTest().aggregate == 0 && disk->load() == 0,
            "production witness started with outstanding reservations");
    resetPeaks();
    const auto cache = root / "production";
    require(disk->reconcile(cache), "register production root lease");
    const auto initialLeaseBytes = Engine::m5MemoryUsageForTest().aggregate;
    const auto initialLeaseOwned = ownedLiveSnapshot()[categoryIndex(Category::Metadata)];
    require(initialLeaseBytes > 0, "production root lease must be charged once");
    require(submit(*engine, cache) == Result::Accepted, "admit first production generation");
    stop(*engine, engine->m5PreparationStatus());
    require(engine->advanceM5Preparation().state == State::Ready, "publish first generation");
    auto pin = engine->captureM5ExportSnapshot();
    require(pin && pin->bass && pin->keysWet && pin->modulation && pin->harmonic,
            "pin all four production backing stores");
    const auto ready = Engine::m5MemoryUsageForTest();
    require(engine->startTransport() && engine->m5PreparationStatus().active,
            "activate first production generation");
    const auto active = Engine::m5MemoryUsageForTest();
    const auto pinnedDisk = disk->load();
    printProductionLifetime("active", pinnedDisk);
    require(active.worker == 0 && active.pcm && active.timeline && pinnedDisk,
            "first production generation has incorrect Ready/Active charges");

    gate.armed.store(true);
    require(submit(*engine, cache) == Result::Accepted, "admit compatible production refresh");
    require(gate.entered.try_acquire_for(std::chrono::seconds(15)), "refresh did not build stores");
    const auto refresh = engine->m5PreparationStatus();
    const auto overlapping = Engine::m5MemoryUsageForTest();
    const auto overlappingDisk = disk->load();
    printProductionLifetime("active_and_running", overlappingDisk);
    require(refresh.active && refresh.state == State::Rendering,
            "compatible refresh did not preserve the active generation");
    require(overlapping.worker && overlapping.pcm == 2 * active.pcm &&
                overlapping.timeline == 2 * active.timeline && overlappingDisk == 2 * pinnedDisk,
            "active and rendering reservations did not overlap");

    const auto captured = ownedLiveSnapshot()[categoryIndex(Category::Capture)];
    require(submit(*engine, cache) == Result::Backpressured &&
                engine->m5PreparationStatus().state == State::Deferred,
            "third production intent must wait without capturing a third snapshot");
    require(Engine::m5MemoryUsageForTest().aggregate == overlapping.aggregate &&
                disk->load() == overlappingDisk &&
                ownedLiveSnapshot()[categoryIndex(Category::Capture)] == captured,
            "cancelled but running generation lost its charges or deferred intent was charged");
    printProductionLifetime("active_cancelled_running_deferred", disk->load());
    gate.resume.release();
    stop(*engine, refresh);
    const auto next = engine->advanceM5Preparation();
    require(next.state == State::Rendering && next.active && next.requestedIdentity &&
                *next.requestedIdentity != *refresh.requestedIdentity,
            "deferred production intent did not take the available slot");
    stop(*engine, next);
    require(engine->advanceM5Preparation().state == State::Ready,
            "publish deferred production work");
    engine->stopTransport();
    const auto retiring = Engine::m5MemoryUsageForTest();
    const auto retiringDisk = disk->load();
    printProductionLifetime("retiring_and_ready", retiringDisk);
    // Stopping transport releases the active DSP delay buffers, but both bundles'
    // resident pools and disk reservations must survive until explicit reclamation.
    require(retiring.worker == 0 && retiring.pcm == 2 * active.pcm &&
                retiring.timeline == 2 * active.timeline && retiringDisk == overlappingDisk,
            "detached resources dropped their charges before reclamation");
    require(engine->advanceM5Preparation().state == State::Ready,
            "the deferred generation must remain Ready after reclamation");
    const auto reclaimed = Engine::m5MemoryUsageForTest();
    printProductionLifetime("reclaimed_with_export_pin", disk->load());
    // Compare against Ready: the active graph's delay and reverb state has
    // already been released, while the old export's backing is still charged.
    require(reclaimed.pcm == active.pcm && reclaimed.timeline == active.timeline &&
                reclaimed.aggregate > ready.aggregate && reclaimed.aggregate < retiring.aggregate &&
                disk->load() == overlappingDisk,
            "reclamation must release Live but preserve the pinned directory");
    auto secondPin = *pin;
    engine.reset();
    oboe::AudioStreamBuilder::output.reset();
    const auto exportOnly = Engine::m5MemoryUsageForTest();
    const auto exportMemory = globalSnapshot();
    require(exportOnly.worker == 0 && exportOnly.pcm == 0 && exportOnly.timeline == 0 &&
                exportOnly.aggregate > initialLeaseBytes &&
                exportOnly.aggregate == exportMemory.preparationLive && disk->load() == pinnedDisk,
            "after teardown only the export backing and root lease should be reserved");
    pin.reset();
    require(Engine::m5MemoryUsageForTest().aggregate == exportOnly.aggregate &&
                globalSnapshot().preparationOwnedLive == exportMemory.preparationOwnedLive,
            "multiple exports must share one backing charge until final release");
    const auto pinned = ownedLiveSnapshot();
    printProductionLifetime("export_only", disk->load());
    require(pinned[categoryIndex(Category::Metadata)] > initialLeaseOwned,
            "production export backing metadata was not measured");
    for (const auto category : {Category::PcmPool, Category::PcmPrefetch, Category::TimelinePool,
                                Category::TimelinePrefetch})
        require(pinned[categoryIndex(category)] == base[categoryIndex(category)],
                "production export retained a Live pool or prefetch allocation");

    replacement = std::make_unique<Engine>(disk);
    setUpProductionEngine(*replacement);
    const auto replacementCache = root / "replacement";
    require(submit(*replacement, replacementCache) == Result::Accepted &&
                disk->load() == overlappingDisk,
            "replacement coordinator did not count the old export's disk reservation");
    stop(*replacement, replacement->m5PreparationStatus());
    require(replacement->advanceM5Preparation().state == State::Ready, "replacement not Ready");

    // A symlink loop in the parent produces a deterministic filesystem error
    // even as root. Restore the parent so the next real admission can retry.
    const auto moved = root / "production-moved";
    std::filesystem::rename(cache, moved);
    std::filesystem::create_directory_symlink(cache.filename(), cache);
    secondPin = {};
    require(disk->load() == overlappingDisk &&
                Engine::m5MemoryUsageForTest().aggregate > ready.aggregate,
            "failed disk cleanup incorrectly released the disk or cleanup path charge");
    printProductionLifetime("replacement_and_cleanup_pending", disk->load());
    std::filesystem::remove(cache);
    std::filesystem::rename(moved, cache);
    require(!std::filesystem::is_empty(cache), "negative control did not retain disk data");
    require(submit(*replacement, replacementCache) == Result::Accepted &&
                std::filesystem::is_empty(cache),
            "next production admission did not retry failed cleanup");
    stop(*replacement, replacement->m5PreparationStatus());
    require(replacement->advanceM5Preparation().state == State::Ready,
            "retry generation not Ready");
    replacement.reset();
    printProductionLifetime("root_leases_only", disk->load());
    require(disk->load() == 0 && Engine::m5MemoryUsageForTest().aggregate > initialLeaseBytes,
            "registered roots must outlive both engines, after releasing all disk bytes");
    const std::weak_ptr<M5DiskReservation::Ledger> leasedLedger = disk;
    disk.reset();
    require(leasedLedger.expired(), "disk ledger retained after final owner released");
    printProductionLifetime("released", 0);
    const auto after = globalSnapshot();
    const auto captureIndex = categoryIndex(Category::Capture);
    const auto captures =
        subtractAlive(gAccounts[captureIndex].atOwnedPeak.owned(), base[captureIndex]);
    const auto borrowed = base[categoryIndex(Category::SourcePcm)];
    const auto aggregate = subtractAlive(after.preparationOwnedPeak, baseline.preparationOwnedLive);
    const auto released = Engine::m5MemoryUsageForTest();
    require(after.preparationOwnedLive == baseline.preparationOwnedLive && released.aggregate == 0,
            "production witness leaked incremental bytes or reservations");
    require(released.peakAggregate >= overlapping.aggregate &&
                released.peakAggregate <= M5RenderBudget::kAggregate,
            "sampled production reservations did not cover the actual ledger peak");
    require(captures > 0 && captures * 8 < borrowed, "capture appears to copy project PCM");
    require(gNonPool.atOwnedPeak.owned() <= M5RenderBudget::kWorkerTemp &&
                gPcmResident.atOwnedPeak.owned() <= M5RenderBudget::kResidentPcm &&
                gTimelineResident.atOwnedPeak.owned() <= M5RenderBudget::kResidentTimeline &&
                aggregate <= M5RenderBudget::kAggregate &&
                overlapping.aggregate <= M5RenderBudget::kAggregate &&
                overlappingDisk <= M5RenderBudget::kDiskCache,
            "production ownership or reservation exceeds a normative limit");

    std::printf("production_requested_peaks worker_domain_bytes=%zu pcm_bytes=%zu "
                "timeline_bytes=%zu aggregate_bytes=%zu allocator_internal_overhead=unmeasured\n",
                gNonPool.peak, gPcmResident.peak, gTimelineResident.peak, gPreparation.peak);
    std::printf(
        "production_metrics sample_rate=%lld frames=%lld streams=%u "
        "worker_owned_peak_bytes=%zu pcm_owned_peak_bytes=%zu timeline_owned_peak_bytes=%zu "
        "aggregate_owned_peak_bytes=%zu worker_reserved_bytes=%llu pcm_reserved_bytes=%llu "
        "timeline_reserved_bytes=%llu metadata_reserved_bytes=%llu "
        "aggregate_reserved_bytes=%llu disk_peak_bytes=%llu "
        "export_pinned_disk_bytes=%llu export_metadata_owned_bytes=%zu "
        "snapshot_inline_bytes=%zu capture_owned_peak_bytes=%zu borrowed_source_owned_bytes=%zu "
        "retained_after_bytes=0 maxrss_kib=%ld lifecycle_pass=1 cleanup_retry_pass=1\n",
        static_cast<long long>(kRate), static_cast<long long>(kProductionFrames),
        kProductionStreams, gNonPool.atOwnedPeak.owned(), gPcmResident.atOwnedPeak.owned(),
        gTimelineResident.atOwnedPeak.owned(), aggregate,
        static_cast<unsigned long long>(overlapping.worker),
        static_cast<unsigned long long>(overlapping.pcm),
        static_cast<unsigned long long>(overlapping.timeline),
        static_cast<unsigned long long>(overlapping.metadata),
        static_cast<unsigned long long>(overlapping.aggregate),
        static_cast<unsigned long long>(overlappingDisk),
        static_cast<unsigned long long>(pinnedDisk),
        pinned[categoryIndex(Category::Metadata)] - initialLeaseOwned,
        sizeof(dsp::M5ExportSnapshot), captures, borrowed, rssKiB());
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        if (isM5Category(static_cast<Category>(index))) {
            printAllocationBytes("production", kCategoryNames[index], "category_at_owned_peak",
                                 gAccounts[index].atOwnedPeak);
        }
    }
}

void verifyGlobalPeakSemantics() {
    const auto baseline = liveSnapshot();
    const auto globalBaseline = globalSnapshot();
    resetPeaks();
    void *first = nullptr;
    {
        M5_PREPARATION_MEMORY(Analysis);
        first = ::operator new(100, std::align_val_t{256}, std::nothrow);
    }
    require(first != nullptr, "sequential peak first allocation");
    ::operator delete(first, std::align_val_t{256});
    void *second = nullptr;
    {
        M5_PREPARATION_MEMORY(MicroTuner);
        second = ::operator new(200, std::nothrow);
    }
    require(second != nullptr, "sequential peak second allocation");
    ::operator delete(second);
    const auto sequential = globalSnapshot();
    const auto sequentialGlobal =
        subtractAlive(sequential.preparationPeak, globalBaseline.preparationLive);
    const auto sequentialCategorySum =
        categoryPeakDelta(Category::Analysis, baseline[categoryIndex(Category::Analysis)]) +
        categoryPeakDelta(Category::MicroTuner, baseline[categoryIndex(Category::MicroTuner)]);
    require(sequentialGlobal == 200 && sequentialCategorySum == 300 &&
                sequentialGlobal != sequentialCategorySum,
            "global peak was confused with a sum of non-simultaneous category peaks");
    AllocationBytes atOwnedPeak;
    {
        const RegistryLock lock;
        atOwnedPeak = gPreparation.atOwnedPeak;
    }
    if (atOwnedPeak.requested != globalBaseline.preparationLive + 100 ||
        atOwnedPeak.padding != 255 ||
        atOwnedPeak.owned() != globalBaseline.preparationOwnedLive + 355 + sizeof(AllocationHeader))
        registryCorruption("owned-peak breakdown combined different allocation states");

    const auto overlapBaseline = liveSnapshot();
    const auto overlapGlobalBaseline = globalSnapshot();
    resetPeaks();
    {
        M5_PREPARATION_MEMORY(Analysis);
        first = ::operator new(100, std::nothrow);
    }
    require(first != nullptr, "overlap peak first allocation");
    {
        M5_PREPARATION_MEMORY(MicroTuner);
        second = ::operator new(200, std::nothrow);
    }
    require(second != nullptr, "overlap peak second allocation");
    ::operator delete(second);
    ::operator delete(first);
    const auto overlap = globalSnapshot();
    const auto overlapGlobal =
        subtractAlive(overlap.preparationPeak, overlapGlobalBaseline.preparationLive);
    const auto overlapCategorySum =
        categoryPeakDelta(Category::Analysis, overlapBaseline[categoryIndex(Category::Analysis)]) +
        categoryPeakDelta(Category::MicroTuner,
                          overlapBaseline[categoryIndex(Category::MicroTuner)]);
    require(overlapGlobal == 300 && overlapCategorySum == 300,
            "simultaneous allocations were not included in the global peak");
    std::printf("accounting_peak sequential_global=%zu sequential_category_sum=%zu "
                "overlap_global=%zu overlap_category_sum=%zu PASS\n",
                sequentialGlobal, sequentialCategorySum, overlapGlobal, overlapCategorySum);
}

void verifyAllocationInstrumentation() {
    const auto nullBaseline = globalSnapshot();
    ::operator delete(nullptr);
    ::operator delete[](nullptr, std::align_val_t{64});
    const auto nullAfter = globalSnapshot();
    require(nullAfter.allLive == nullBaseline.allLive &&
                nullAfter.allOwnedLive == nullBaseline.allOwnedLive &&
                nullAfter.untrackedDeallocations == nullBaseline.untrackedDeallocations,
            "null deallocation changed accounting");

    auto *zero = ::operator new(0, std::nothrow);
    require(zero != nullptr, "zero-size nothrow allocation");
    const auto zeroInfo = allocationInfo(zero);
    require(zeroInfo.requestedBytes == 0 && zeroInfo.allocatorRequestBytes == 1 &&
                zeroInfo.headerBytes == sizeof(AllocationHeader) &&
                zeroInfo.alignmentPaddingBytes == 0 &&
                zeroInfo.totalOwnedBytes == 1 + sizeof(AllocationHeader) &&
                zeroInfo.identity != 0 && zeroInfo.category == Category::Untracked &&
                reinterpret_cast<std::uintptr_t>(zero) % alignof(std::max_align_t) == 0,
            "zero-size allocation metadata is wrong");
    const auto zeroLive = globalSnapshot();
    require(zeroLive.allLive == nullBaseline.allLive &&
                zeroLive.allOwnedLive == nullBaseline.allOwnedLive + zeroInfo.totalOwnedBytes &&
                zeroLive.untrackedAllocations == nullBaseline.untrackedAllocations + 1,
            "zero-size owned bytes were not measured");
    ::operator delete(zero);
    require(globalSnapshot().allOwnedLive == nullBaseline.allOwnedLive,
            "zero-size deallocation did not subtract owned bytes");

    const auto missingBaseline = globalSnapshot();
    void *missing = nullptr;
    {
        M5_PREPARATION_MEMORY(Analysis);
        missing = ::operator new(73, std::nothrow);
    }
    require(missing != nullptr, "missing-deallocation control allocation");
    const auto missingLive = globalSnapshot();
    require(missingLive.preparationLive == missingBaseline.preparationLive + 73 &&
                missingLive.preparationOwnedLive ==
                    missingBaseline.preparationOwnedLive + allocationInfo(missing).totalOwnedBytes,
            "missing deallocation negative control did not change counters");
    ::operator delete(missing);
    require(globalSnapshot().preparationOwnedLive == missingBaseline.preparationOwnedLive,
            "missing-deallocation control did not return to baseline");

    const auto untrackedBaseline = globalSnapshot();
    auto *untracked = ::operator new(48, std::nothrow);
    require(untracked != nullptr, "untracked control allocation");
    const auto untrackedLive = globalSnapshot();
    require(untrackedLive.untrackedLive == untrackedBaseline.untrackedLive + 48 &&
                untrackedLive.trackedLive == untrackedBaseline.trackedLive &&
                untrackedLive.preparationLive == untrackedBaseline.preparationLive &&
                untrackedLive.allLive == untrackedBaseline.allLive + 48,
            "untracked allocation was silently omitted or charged to M5");
    ::operator delete(untracked);

    const auto nestedBaseline = globalSnapshot();
    void *outer = nullptr;
    void *inner = nullptr;
    void *after = nullptr;
    {
        M5_PREPARATION_MEMORY(Analysis);
        outer = ::operator new(33, std::nothrow);
        {
            M5_PREPARATION_MEMORY(MicroTuner);
            inner = ::operator new(129, std::align_val_t{64}, std::nothrow);
        }
        after = ::operator new[](17, std::nothrow);
    }
    require(outer != nullptr && inner != nullptr && after != nullptr, "nested allocations");
    const auto outerInfo = allocationInfo(outer);
    const auto innerInfo = allocationInfo(inner);
    const auto afterInfo = allocationInfo(after);
    require(
        outerInfo.category == Category::Analysis && innerInfo.category == Category::MicroTuner &&
            afterInfo.category == Category::Analysis && outerInfo.requestedBytes == 33 &&
            innerInfo.requestedBytes == 129 && afterInfo.requestedBytes == 17 &&
            innerInfo.allocatorRequestBytes == 129 + 63 && innerInfo.alignmentPaddingBytes == 63 &&
            innerInfo.totalOwnedBytes == innerInfo.allocatorRequestBytes + innerInfo.headerBytes &&
            reinterpret_cast<std::uintptr_t>(inner) % 64 == 0,
        "nested scope, requested-byte, or alignment accounting is wrong");
    require(outerInfo.identity != innerInfo.identity && innerInfo.identity != afterInfo.identity &&
                outerInfo.identity != afterInfo.identity,
            "live allocation identities are not unique");
    ::operator delete(inner, std::align_val_t{64});
    ::operator delete[](after);
    ::operator delete(outer, 33);
    require(globalSnapshot().preparationOwnedLive == nestedBaseline.preparationOwnedLive,
            "nested allocations did not release owned bytes");

    std::uint64_t previousIdentity = 0;
    for (std::size_t iteration = 0; iteration < 32; ++iteration) {
        auto *value = ::operator new[](iteration % 11, std::nothrow);
        require(value != nullptr, "repeated allocation");
        const auto identity = allocationInfo(value).identity;
        require(identity > previousIdentity, "allocation identity was reused");
        previousIdentity = identity;
        ::operator delete[](value);
    }

    const auto failureBaseline = globalSnapshot();
    auto *failure =
        ::operator new(std::numeric_limits<std::size_t>::max(), std::align_val_t{64}, std::nothrow);
    const auto failureAfter = globalSnapshot();
    require(failure == nullptr &&
                failureAfter.failedAllocations == failureBaseline.failedAllocations + 1 &&
                failureAfter.allLive == failureBaseline.allLive &&
                failureAfter.allOwnedLive == failureBaseline.allOwnedLive,
            "allocation failure was not clean and countable");
    std::printf("allocation_regression zero_null=PASS missing_deallocation_control=PASS "
                "untracked_control=PASS nested_aligned_repeated_failure=PASS "
                "allocation_header_bytes=%zu\n",
                sizeof(AllocationHeader));
}

void verifyConcurrentAllocationInstrumentation() {
    constexpr std::size_t kThreadCount = 4;
    constexpr std::size_t kIterations = 128;
    constexpr std::array<Category, kThreadCount> categories{
        Category::Analysis, Category::MicroTuner, Category::KeysTail, Category::SpectralScratch};
    const auto baseline = globalSnapshot();
    resetPeaks();
    std::barrier start(static_cast<std::ptrdiff_t>(kThreadCount + 1));
    std::barrier overlap(static_cast<std::ptrdiff_t>(kThreadCount));
    std::atomic_bool failed{false};
    std::array<std::thread, kThreadCount> threads;
    for (std::size_t threadIndex = 0; threadIndex < kThreadCount; ++threadIndex) {
        threads[threadIndex] = std::thread([&, threadIndex] {
            start.arrive_and_wait();
            for (std::size_t iteration = 0; iteration < kIterations; ++iteration) {
                void *first = nullptr;
                void *second = nullptr;
                {
                    const preparation_memory::Scope scope(categories[threadIndex]);
                    first = ::operator new(32 + iteration % 17, std::nothrow);
                    {
                        M5_PREPARATION_MEMORY(PcmPrefetch);
                        second =
                            ::operator new(48 + iteration % 7, std::align_val_t{64}, std::nothrow);
                    }
                }
                // The first allocations must be live on all threads at the same time.
                if (iteration == 0)
                    overlap.arrive_and_wait();
                if (first == nullptr || second == nullptr) {
                    ::operator delete(first);
                    ::operator delete(second, std::align_val_t{64});
                    failed.store(true, std::memory_order_release);
                    return;
                }
                std::memset(first, static_cast<int>(threadIndex), 32 + iteration % 17);
                std::memset(second, static_cast<int>(iteration), 48 + iteration % 7);
                ::operator delete(second, 48 + iteration % 7, std::align_val_t{64});
                ::operator delete(first);
            }
        });
    }
    start.arrive_and_wait();
    for (auto &thread : threads)
        thread.join();
    require(!failed.load(std::memory_order_acquire), "concurrent allocation failed");
    const auto after = globalSnapshot();
    constexpr auto expectedOperations = static_cast<std::uint64_t>(kThreadCount * kIterations * 2);
    require(after.trackedAllocations == baseline.trackedAllocations + expectedOperations &&
                after.trackedDeallocations == baseline.trackedDeallocations + expectedOperations &&
                after.trackedLive == baseline.trackedLive &&
                after.trackedOwnedLive == baseline.trackedOwnedLive &&
                after.preparationLive == baseline.preparationLive &&
                after.preparationOwnedLive == baseline.preparationOwnedLive &&
                after.preparationPeak >= baseline.preparationLive + kThreadCount * (32 + 48),
            "concurrent allocation accounting is unbalanced");
    std::printf("allocation_concurrent threads=%zu iterations=%zu operations=%llu "
                "simultaneous_preparation_peak=%zu balanced=PASS\n",
                kThreadCount, kIterations, static_cast<unsigned long long>(expectedOperations),
                subtractAlive(after.preparationPeak, baseline.preparationLive));
}

void corruptAllocationMetadata(void *value, bool changeCategory) noexcept {
    {
        const RegistryLock lock;
        for (auto *header = gRegistryBuckets[registryBucket(value)]; header != nullptr;
             header = header->next) {
            if (header->user == value) {
                if (changeCategory)
                    header->category = Category::MicroTuner;
                else
                    ++header->headerBytes;
                return;
            }
        }
    }
    registryCorruption("negative-control allocation is missing");
}

void doubleFreeChild() {
    auto *value = ::operator new(24, std::nothrow);
    if (value == nullptr)
        ::_Exit(2);
    std::atomic<void *> opaque{value};
    ::operator delete(value);
    ::operator delete(opaque.exchange(nullptr, std::memory_order_relaxed));
}

void invalidPointerChild() {
    int value = 0;
    deallocate(&value);
}

template <bool ChangeCategory> void corruptMetadataChild() {
    auto *value = ::operator new(24, std::nothrow);
    if (value == nullptr)
        ::_Exit(2);
    corruptAllocationMetadata(value, ChangeCategory);
    ::operator delete(value);
}

void expectAbort(void (*child)()) {
    const auto pid = ::fork();
    require(pid >= 0, "fork negative control");
    if (pid == 0) {
        static_cast<void>(::close(STDERR_FILENO));
        child();
        ::_Exit(0);
    }
    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    require(waited == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT,
            "invalid allocation metadata was not detected");
}

void verifyAllocationNegativeControls() {
    expectAbort(doubleFreeChild);
    expectAbort(invalidPointerChild);
    expectAbort(corruptMetadataChild<true>);
    expectAbort(corruptMetadataChild<false>);
    std::printf("allocation_negative_controls double_free=ABORT invalid_pointer=ABORT "
                "wrong_category=ABORT invalid_metadata=ABORT PASS\n");
}

void failLifetimeAccounting() {
    const auto free = [](void *value) { ::operator delete(value); };
    std::unique_ptr<void, decltype(free)> mismatch;
    {
        M5_PREPARATION_MEMORY(Generation);
        mismatch.reset(::operator new(257));
    }
    printProductionLifetime("p16 deliberate lifetime mismatch", 0);
}

void requireNoM5Leaks() {
    const auto requested = liveSnapshot();
    const auto owned = ownedLiveSnapshot();
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        const auto value = static_cast<Category>(index);
        if (value == Category::Untracked)
            continue;
        require(requested[index] == 0 && owned[index] == 0,
                "M5 allocation category leaked after witness completion");
    }
}
} // namespace

void *operator new(std::size_t size) {
    if (auto *value = allocate(size, alignof(std::max_align_t)))
        return value;
    throw std::bad_alloc();
}

void *operator new[](std::size_t size) { return ::operator new(size); }

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    return allocate(size, alignof(std::max_align_t));
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
    return allocate(size, alignof(std::max_align_t));
}

void *operator new(std::size_t size, std::align_val_t alignment) {
    if (auto *value = allocate(size, static_cast<std::size_t>(alignment)))
        return value;
    throw std::bad_alloc();
}

void *operator new[](std::size_t size, std::align_val_t alignment) {
    return ::operator new(size, alignment);
}

void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate(size, static_cast<std::size_t>(alignment));
}

void *operator new[](std::size_t size, std::align_val_t alignment,
                     const std::nothrow_t &) noexcept {
    return allocate(size, static_cast<std::size_t>(alignment));
}

void operator delete(void *value) noexcept { deallocate(value); }

void operator delete[](void *value) noexcept { deallocate(value); }

void operator delete(void *value, std::size_t) noexcept { deallocate(value); }

void operator delete[](void *value, std::size_t) noexcept { deallocate(value); }

void operator delete(void *value, std::align_val_t) noexcept { deallocate(value); }

void operator delete[](void *value, std::align_val_t) noexcept { deallocate(value); }

void operator delete(void *value, std::size_t, std::align_val_t) noexcept { deallocate(value); }

void operator delete[](void *value, std::size_t, std::align_val_t) noexcept { deallocate(value); }

void operator delete(void *value, const std::nothrow_t &) noexcept { deallocate(value); }

void operator delete[](void *value, const std::nothrow_t &) noexcept { deallocate(value); }

void operator delete(void *value, std::align_val_t, const std::nothrow_t &) noexcept {
    deallocate(value);
}

void operator delete[](void *value, std::align_val_t, const std::nothrow_t &) noexcept {
    deallocate(value);
}

int main(int argc, char **argv) {
    const char *lastCompleted = "none";
    const auto started = Clock::now();
    const auto runPhase = [&](const char *name, auto &&run) {
        const auto phaseStart = Clock::now();
        std::printf("preparation_phase START phase=%s last_completed=%s\n", name, lastCompleted);
        std::fflush(stdout);
        run();
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - phaseStart);
        const auto memory = globalSnapshot();
        lastCompleted = name;
        std::printf("preparation_phase END phase=%s elapsed_ms=%lld m5_requested=%zu "
                    "m5_owned=%zu tracked_allocations_total=%llu\n",
                    name, static_cast<long long>(elapsed.count()), memory.preparationLive,
                    memory.preparationOwnedLive,
                    static_cast<unsigned long long>(memory.trackedAllocations));
        std::fflush(stdout);
    };
    try {
        std::filesystem::path root;
        if (argc > 1) {
            root = argv[1];
        } else {
            root = std::filesystem::temp_directory_path() /
                   ("m5-preparation-memory-" + std::to_string(::getpid()));
        }
        std::error_code error;
        std::filesystem::remove_all(root, error);
        error.clear();
        require(std::filesystem::create_directories(root, error) || !error, "create witness root");
        std::printf("witness_root=%s\n", pathText(root));

        if (argc == 3 && std::string_view(argv[2]) == "--failure-control") {
            runPhase("lifetime_failure_control", failLifetimeAccounting);
            return 2; // The control is only successful when the caller sees the expected failure.
        }
        runPhase("contract", verifyContract);
        const bool shortRun = argc == 3 && std::string_view(argv[2]) == "--short";
        if (!shortRun)
            runPhase("length_scaling", [&] { verifyLengthScaling(root); });
        runPhase("full_preparation", [&] { verifyFullPreparation(root); });
        runPhase("dsp_pdc", verifyDspPdcReservation);
        runPhase("cache_root_accounting", [&] { verifyCacheRootAccounting(root); });
        runPhase("production_ownership", [&] { verifyProductionOwnership(root); });
        runPhase("backing_metadata", verifyBackingMetadataAdmission);
        runPhase("admission", verifyAdmission);
        runPhase("lifecycle", verifyLifecycle);
        runPhase("cancelled_but_running", verifyCancelledButRunning);
        runPhase("global_peaks", verifyGlobalPeakSemantics);
        runPhase("allocation", verifyAllocationInstrumentation);
        runPhase("concurrent_allocation", verifyConcurrentAllocationInstrumentation);
        runPhase("allocation_negative_controls", verifyAllocationNegativeControls);
        runPhase("final_leak_check", requireNoM5Leaks);
        const auto rss = rssKiB();
        runPhase("cleanup", [&] { std::filesystem::remove_all(root, error); });
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
        std::printf("preparation_runtime elapsed_ms=%lld\n",
                    static_cast<long long>(elapsed.count()));
        std::printf("preparation_memory_witness=%s maxrss_kib=%ld\n",
                    shortRun ? "SHORT_PASS" : "PASS", rss);
        std::fflush(stdout);
        return 0;
    } catch (const std::exception &exception) {
        std::fflush(stdout);
        std::fprintf(stderr, "preparation_phase FAIL last_completed=%s\n", lastCompleted);
        std::fprintf(stderr, "preparation_memory_witness=FAIL: %s\n", exception.what());
        std::fflush(stderr);
        return 1;
    }
}
