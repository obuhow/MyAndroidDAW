// Standalone evidence harness; does not register or replace repository tests.
// Usage: m5_preparation_memory_witness [fresh-output-dir]
//
// This executable interposes the global allocation functions so that the
// annotated preparation translation units can be measured by category.  The
// annotated translation units are compiled into this executable with
// M5_PREPARATION_MEMORY_WITNESS defined; the ordinary core_dsp archive is linked
// afterwards and is never asked to provide those already-defined symbols.
#include "M5PreparationMemoryScope.h"

#include "dsp/m5/M5RenderBundle.h"
#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/m5/M5RenderPreparation.h"
#include "dsp/m5/M5SignalPath.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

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

constexpr std::array<std::string_view, kCategoryCount> kCategoryNames{
    "untracked",       "source_pcm",         "incremental_analysis",
    "micro_tuner",     "keys_tail",          "fft_resampler_scratch",
    "pcm_page_pool",   "timeline_page_pool", "prefetch",
    "bundle_metadata", "dsp_pdc_reservation"};

struct Account {
    std::atomic<std::size_t> live{0};
    std::atomic<std::size_t> peak{0};
};

std::array<Account, kCategoryCount> gAccounts{};

std::size_t categoryIndex(Category value) noexcept { return static_cast<std::size_t>(value); }

std::string_view categoryName(Category value) noexcept {
    const auto index = categoryIndex(value);
    return index < kCategoryNames.size() ? kCategoryNames[index] : std::string_view{"invalid"};
}

void accountAllocate(Category value, std::size_t bytes) noexcept {
    auto &account = gAccounts[categoryIndex(value)];
    const auto live = account.live.fetch_add(bytes, std::memory_order_relaxed) + bytes;
    auto peak = account.peak.load(std::memory_order_relaxed);
    while (live > peak &&
           !account.peak.compare_exchange_weak(peak, live, std::memory_order_relaxed)) {
    }
}

void accountFree(Category value, std::size_t bytes) noexcept {
    gAccounts[categoryIndex(value)].live.fetch_sub(bytes, std::memory_order_relaxed);
}

struct alignas(std::max_align_t) AllocationHeader {
    void *raw = nullptr;
    std::size_t size = 0;
    Category category = Category::Untracked;
};

static_assert(sizeof(AllocationHeader) % alignof(std::max_align_t) == 0);

void *allocate(std::size_t size, std::size_t alignment) noexcept {
    if (size == 0)
        size = 1;
    if (alignment < alignof(std::max_align_t))
        alignment = alignof(std::max_align_t);
    const auto overhead = sizeof(AllocationHeader) + alignment;
    if (size > std::numeric_limits<std::size_t>::max() - overhead)
        return nullptr;
    auto *raw = static_cast<std::byte *>(std::malloc(size + overhead));
    if (raw == nullptr)
        return nullptr;
    auto *candidate = raw + sizeof(AllocationHeader);
    const auto address = reinterpret_cast<std::uintptr_t>(candidate);
    const auto aligned = (address + alignment - 1) & ~(alignment - 1);
    auto *result = reinterpret_cast<void *>(aligned);
    auto *header = static_cast<AllocationHeader *>(result) - 1;
    header->raw = raw;
    header->size = size;
    header->category = preparation_memory::category;
    accountAllocate(header->category, size);
    return result;
}

void deallocate(void *value) noexcept {
    if (value == nullptr)
        return;
    AllocationHeader header{};
    const auto *bytes = static_cast<const std::byte *>(value);
    std::memcpy(&header, bytes - sizeof(AllocationHeader), sizeof(header));
    accountFree(header.category, header.size);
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

void resetPeaks() noexcept {
    for (auto &account : gAccounts)
        account.peak.store(account.live.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

std::array<std::size_t, kCategoryCount> liveSnapshot() noexcept {
    std::array<std::size_t, kCategoryCount> result{};
    for (std::size_t index = 0; index < result.size(); ++index)
        result[index] = gAccounts[index].live.load(std::memory_order_relaxed);
    return result;
}

bool isM5Category(Category value) noexcept {
    return value != Category::Untracked && value != Category::SourcePcm;
}

bool isPoolCategory(Category value) noexcept {
    return value == Category::PcmPool || value == Category::TimelinePool;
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

    std::size_t peakDelta() const noexcept { return peak > baseline ? peak - baseline : 0; }
    std::size_t afterDelta() const noexcept { return after > baseline ? after - baseline : 0; }
};

struct RunMetrics {
    std::string label;
    std::int64_t frames = 0;
    std::uint32_t streams = 0;
    bool ready = false;
    std::size_t sourceBytes = 0;
    std::size_t residentBytes = 0;
    std::size_t reservedBytes = 0;
    std::size_t m5Peak = 0;
    std::size_t m5After = 0;
    std::size_t nonPoolPeak = 0;
    long rss = 0;
    std::array<CategorySample, kCategoryCount> categories{};

    std::size_t peak(Category value) const noexcept {
        return categories[categoryIndex(value)].peakDelta();
    }
};

RunMetrics runPreparation(const std::filesystem::path &root, std::int64_t frames,
                          std::uint32_t streams, std::string_view label,
                          bool includeRoleSources = false) {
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
    resetPeaks();

    RunMetrics metrics;
    metrics.label = std::string(label);
    metrics.frames = frames;
    metrics.streams = streams;
    std::size_t residentBytes = 0;
    {
        const auto identity = renderIdentity(frames, streams);
        M5RenderBundle bundle(identity, streams, 0, frames);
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
        const std::atomic_bool cancel{false};
        M5RenderPreparation::Config config;
        config.cacheRoot = runRoot;
        config.partition = 512;
        config.keysRevision = 16;
        M5RenderPreparation preparation(std::move(config));
        preparation.prepare(work, cancel, [&bundle](M5StreamCompletion completion) {
            static_cast<void>(bundle.accept(std::move(completion)));
        });
        metrics.ready = bundle.readiness() == M5RenderBundle::Readiness::Ready;
        for (const auto stream : {M5RenderStream::Pcm, M5RenderStream::Modulation,
                                  M5RenderStream::Harmonic, M5RenderStream::KeysWet}) {
            if (const auto *resource = bundle.resource(stream))
                residentBytes += resource->metadata().residentBytes;
        }
        for (std::size_t index = 0; index < kCategoryCount; ++index) {
            metrics.categories[index].baseline = baseline[index];
            metrics.categories[index].peak = gAccounts[index].peak.load(std::memory_order_relaxed);
        }
    }

    const auto after = liveSnapshot();
    for (std::size_t index = 0; index < kCategoryCount; ++index)
        metrics.categories[index].after = after[index];

    metrics.sourceBytes = baseline[categoryIndex(Category::SourcePcm)];
    metrics.residentBytes = residentBytes;
    metrics.reservedBytes = M5RenderPreparation::kWorkerWorkspaceBytes + residentBytes;
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        const auto value = static_cast<Category>(index);
        const auto &sample = metrics.categories[index];
        if (isM5Category(value)) {
            metrics.m5Peak += sample.peakDelta();
            metrics.m5After += sample.afterDelta();
            if (!isPoolCategory(value))
                metrics.nonPoolPeak += sample.peakDelta();
        }
    }
    metrics.rss = rssKiB();

    require(metrics.ready, "preparation did not reach Ready");
    require(metrics.m5After == 0, "preparation leaked M5-owned bytes");
    require(metrics.m5Peak <= M5RenderBudget::kAggregate, "measured M5 peak exceeds aggregate");
    require(metrics.reservedBytes <= M5RenderBudget::kAggregate,
            "reserved M5 bytes exceed aggregate");

    std::printf("run label=%.*s frames=%lld streams=%u ready=%d source_pcm_bytes=%zu "
                "m5_peak_bytes=%zu m5_after_bytes=%zu resident_bytes=%zu reserved_bytes=%zu "
                "maxrss_kib=%ld\n",
                static_cast<int>(metrics.label.size()), metrics.label.data(),
                static_cast<long long>(frames), static_cast<unsigned>(streams),
                metrics.ready ? 1 : 0, metrics.sourceBytes, metrics.m5Peak, metrics.m5After,
                metrics.residentBytes, metrics.reservedBytes, metrics.rss);
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        const auto &sample = metrics.categories[index];
        const auto name = categoryName(static_cast<Category>(index));
        std::printf("category run=%.*s name=%.*s baseline=%zu peak=%zu after=%zu peak_delta=%zu "
                    "after_delta=%zu\n",
                    static_cast<int>(metrics.label.size()), metrics.label.data(),
                    static_cast<int>(name.size()), name.data(), sample.baseline, sample.peak,
                    sample.after, sample.peakDelta(), sample.afterDelta());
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
    for (const auto category : {Category::PcmPool, Category::TimelinePool, Category::Prefetch}) {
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
    const auto full = runPreparation(root / "full-2s", 2 * kRate, streams, "full-2s", true);
    require(full.peak(Category::Analysis) != 0, "incremental analysis category was not measured");
    require(full.peak(Category::MicroTuner) != 0, "MicroTuner category was not measured");
    require(full.peak(Category::KeysTail) != 0, "KeysTail category was not measured");
    require(full.peak(Category::SpectralScratch) != 0,
            "FFT/resampler scratch category was not measured");
    require(full.peak(Category::PcmPool) != 0, "PCM page pool category was not measured");
    require(full.peak(Category::TimelinePool) != 0, "timeline page pool category was not measured");
    require(full.peak(Category::Prefetch) != 0, "prefetch category was not measured");
    require(full.peak(Category::Metadata) != 0, "bundle metadata category was not measured");
    require(full.nonPoolPeak <= M5RenderBudget::kWorkerTemp,
            "measured non-pool preparation peak exceeds worker/temp budget");
    std::printf("worker_workspace declared_bytes=%llu measured_non_pool_peak_bytes=%zu "
                "within_declared=%d reserved_bytes=%zu measured_peak_bytes=%zu "
                "reserved_vs_measured=%.3f\n",
                static_cast<unsigned long long>(M5RenderPreparation::kWorkerWorkspaceBytes),
                full.nonPoolPeak,
                full.nonPoolPeak <= M5RenderPreparation::kWorkerWorkspaceBytes ? 1 : 0,
                full.reservedBytes, full.m5Peak,
                full.m5Peak == 0
                    ? 0.0
                    : static_cast<double>(full.reservedBytes) / static_cast<double>(full.m5Peak));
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
    const auto peak = gAccounts[categoryIndex(Category::DspPdc)].peak.load() >
                              baseline[categoryIndex(Category::DspPdc)]
                          ? gAccounts[categoryIndex(Category::DspPdc)].peak.load() -
                                baseline[categoryIndex(Category::DspPdc)]
                          : 0;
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

void admissionPair(std::string_view name, const M5RenderCoordinator::Request &exactValue,
                   const M5RenderCoordinator::Request &overValue) {
    M5Quota quota(2 * M5RenderBudget::kDiskCache + M5RenderBudget::kWorkerTemp);
    M5RenderCoordinator coordinator(&quota, 2, 1);
    auto over = overValue;
    over.identity.request = 1;
    require(coordinator.request(over) == M5RenderCoordinator::RequestResult::ResourceLimited,
            "over-budget request was admitted");
    requireZero(counters(coordinator));
    require(quota.used() == 0, "rejected request reserved quota");

    auto exact = exactValue;
    exact.identity.request = 2;
    require(coordinator.request(exact) == M5RenderCoordinator::RequestResult::Accepted,
            "exact-budget request was rejected");
    const auto admitted = counters(coordinator);
    require(admitted.reserved == exact.workerTempBytes &&
                admitted.worker == exact.workerTempBytes &&
                admitted.pcm == exact.residentPcmBytes &&
                admitted.timeline == exact.residentTimelineBytes &&
                admitted.disk == exact.diskCacheBytes && admitted.resident == 1,
            "admitted counters do not match the request");
    require(quota.used() == exact.workerTempBytes, "admitted quota does not match worker/temp");
    const auto generation = coordinator.generation() - 1;
    require(coordinator.cancel(exact.identity), "exact-budget request could not be cancelled");
    require(coordinator.acknowledgeWorkerStopped(exact.identity, generation),
            "cancelled exact-budget worker stop was not acknowledged");
    requireZero(counters(coordinator));
    require(quota.used() == 0, "cancelled request did not release quota");
    std::printf(
        "admission name=%.*s exact=PASS over_reject=PASS no_partial=PASS "
        "admitted_worker=%llu admitted_pcm=%llu admitted_timeline=%llu admitted_disk=%llu\n",
        static_cast<int>(name.size()), name.data(),
        static_cast<unsigned long long>(admitted.worker),
        static_cast<unsigned long long>(admitted.pcm),
        static_cast<unsigned long long>(admitted.timeline),
        static_cast<unsigned long long>(admitted.disk));
}

void verifyAdmission() {
    admissionPair("worker_temp", admissionRequest(0, M5RenderBudget::kWorkerTemp, 0, 0, 0),
                  admissionRequest(0, M5RenderBudget::kWorkerTemp + 1, 0, 0, 0));
    admissionPair("resident_pcm", admissionRequest(0, 0, M5RenderBudget::kResidentPcm, 0, 0),
                  admissionRequest(0, 0, M5RenderBudget::kResidentPcm + 1, 0, 0));
    admissionPair("resident_timeline",
                  admissionRequest(0, 0, 0, M5RenderBudget::kResidentTimeline, 0),
                  admissionRequest(0, 0, 0, M5RenderBudget::kResidentTimeline + 1, 0));
    admissionPair("disk_cache", admissionRequest(0, 0, 0, 0, M5RenderBudget::kDiskCache),
                  admissionRequest(0, 0, 0, 0, M5RenderBudget::kDiskCache + 1));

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
        require(coordinator.acknowledgeWorkerStopped(exact.identity, 1),
                "aggregate-exact worker stop was not acknowledged");
        require(coordinator.activateAtStoppedBoundary(exact.identity),
                "aggregate-exact bundle was not activated");
        auto second = admissionRequest(2, 1, 0, 0, 0);
        require(coordinator.request(second) == M5RenderCoordinator::RequestResult::ResourceLimited,
                "concurrent over-budget request was admitted");
        requireSame(counters(coordinator), exactCounters);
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
    std::printf("admission aggregate_over reject=PASS no_partial=PASS\n");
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
    require(retiring.worker == first.workerTempBytes + second.workerTempBytes &&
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
    require(reclaimed.worker == second.workerTempBytes &&
                reclaimed.pcm == second.residentPcmBytes &&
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
    M5Quota quota(1 * kMiB);
    M5RenderCoordinator coordinator(&quota, 2, 1);
    std::atomic_bool started{false};
    std::atomic_bool release{false};
    auto request = admissionRequest(1, 300, 150, 75, 30);
    request.renderFunction = [&started, &release](const M5RenderWorkRequest &,
                                                  const std::atomic_bool &,
                                                  M5RenderWorker::CompletionSink) {
        started.store(true, std::memory_order_release);
        while (!release.load(std::memory_order_acquire))
            std::this_thread::yield();
    };
    require(coordinator.request(request) == M5RenderCoordinator::RequestResult::Accepted,
            "cancelled-running request");
    require(coordinator.beginRendering(request.identity), "cancelled-running render");
    const auto startDeadline = Clock::now() + std::chrono::seconds(10);
    while (!started.load(std::memory_order_acquire) && Clock::now() < startDeadline)
        std::this_thread::yield();
    require(started.load(std::memory_order_acquire), "cancelled-running render did not start");

    require(coordinator.cancel(request.identity), "cancelled-running cancel");
    const auto cancelled = counters(coordinator);
    require(cancelled.worker == request.workerTempBytes &&
                cancelled.pcm == request.residentPcmBytes &&
                cancelled.timeline == request.residentTimelineBytes && cancelled.resident == 1 &&
                quota.used() == request.workerTempBytes,
            "cancelled-but-running reservation was released before the stop barrier");
    require(coordinator.advance() == 0, "advance crossed an unreleased stop barrier");
    requireSame(counters(coordinator), cancelled);

    release.store(true, std::memory_order_release);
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

void requireNoM5Leaks() {
    for (std::size_t index = 0; index < kCategoryCount; ++index) {
        const auto value = static_cast<Category>(index);
        if (value == Category::Untracked)
            continue;
        require(gAccounts[index].live.load(std::memory_order_relaxed) == 0,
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

        verifyContract();
        verifyLengthScaling(root);
        verifyFullPreparation(root);
        verifyDspPdcReservation();
        verifyAdmission();
        verifyLifecycle();
        verifyCancelledButRunning();
        requireNoM5Leaks();
        std::printf("preparation_memory_witness=PASS maxrss_kib=%ld\n", rssKiB());

        std::filesystem::remove_all(root, error);
        return 0;
    } catch (const std::exception &exception) {
        std::fprintf(stderr, "preparation_memory_witness=FAIL: %s\n", exception.what());
        return 1;
    }
}
