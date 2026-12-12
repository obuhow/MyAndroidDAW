#include "dsp/m5/M5RenderPreparation.h"
#include "TemporaryPath.h"
#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/m5/M5ResidentReader.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <thread>

namespace {
using namespace dsp::m5;
using State = M5RenderCoordinator::State;
using Stream = M5RenderStream;
using Status = M5CompletionStatus;

constexpr int kRate = 48000;
constexpr std::size_t kFrames = 49157;
constexpr std::int64_t kStart = 1536;
constexpr std::int64_t kEnd = kStart + kFrames;
constexpr std::uint64_t kGeneration = 7;
constexpr std::uint64_t kKeysRevision = 16;
constexpr std::uint32_t kStreams =
    M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;

M5RenderCoordinator::Request request() {
    M5RenderIdentity id{};
    id.project = 1;
    id.sourceRevision = 2;
    id.settingsRevision = 3;
    id.request = 4;
    id.sampleRate = kRate;
    id.startSample = kStart;
    id.endSample = kEnd;
    id.sourcePcm = 13;
    id.modulation = 14;
    id.harmonic = 15;
    return {.identity = id,
            .requiredStreams = kStreams,
            .startSample = kStart,
            .endSample = kEnd,
            .workerTempBytes = 8ull << 20,
            .residentPcmBytes = 4ull << 20,
            .residentTimelineBytes = 1ull << 20,
            .diskCacheBytes = 16ull << 20,
            .sourcePcm = {},
            .renderFunction = {}};
}

class StereoTones final : public M5PreparationPcmSource {
  public:
    explicit StereoTones(std::initializer_list<double> frequencies) : frequencies_(frequencies) {}

    bool covers(std::int64_t start, std::int64_t end, std::int32_t rate) const noexcept override {
        return start >= kStart && start <= end && end <= kEnd && rate == kRate;
    }

    bool read(std::int64_t start, std::span<float> out) const override {
        const auto frames = static_cast<std::int64_t>(out.size() / 2);
        if (out.size() % 2 != 0 || frames > 1024 || !covers(start, start + frames, kRate))
            return false;
        for (std::int64_t i = 0; i < frames; ++i) {
            double sample = 0;
            for (const auto hz : frequencies_)
                sample += 0.15 * std::sin(2 * std::numbers::pi * hz * (start - kStart + i) / kRate);
            out[2 * i] = static_cast<float>(sample);
            out[2 * i + 1] = static_cast<float>(0.75 * sample);
        }
        return true;
    }

  private:
    std::vector<double> frequencies_;
};

auto stereoTones(std::initializer_list<double> frequencies) {
    return std::make_shared<const StereoTones>(frequencies);
}

bool finite(std::span<const float> pcm) {
    return std::all_of(pcm.begin(), pcm.end(), [](float sample) { return std::isfinite(sample); });
}

double energy(std::span<const float> pcm) {
    double result = 0;
    for (const double sample : pcm)
        result += sample * sample;
    return result;
}

struct CompletionEvidence {
    M5RenderIdentity identity;
    std::uint64_t generation;
    Stream stream;
    std::uint64_t dependency;
    int rate;
    std::int64_t start;
    std::int64_t end;
    Status status;
    const M5FinalizedResource *resource;
};

struct CompletionProbe {
    std::array<CompletionEvidence, 4> events{};
    std::size_t count = 0;

    void record(const M5StreamCompletion &completion) {
        if (count < events.size())
            events[count] = {completion.identity,      completion.requestGeneration,
                             completion.stream,        completion.dependencyIdentity,
                             completion.sampleRate,    completion.startSample,
                             completion.endSample,     completion.status,
                             completion.resource.get()};
        ++count;
    }

    M5RenderWorker::RenderFunction wrap(M5RenderWorker::RenderFunction prepare) {
        return [this, prepare = std::move(prepare)](const M5RenderWorkRequest &work,
                                                    const std::atomic_bool &cancel,
                                                    M5RenderWorker::CompletionSink sink) {
            prepare(work, cancel, [&](M5StreamCompletion completion) {
                record(completion);
                sink(std::move(completion));
            });
        };
    }
};

std::size_t advanceThroughStop(M5RenderCoordinator &coordinator, std::size_t completions) {
    // The last event is the worker's stop barrier, after all completions.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    std::size_t processed = 0;
    while (processed <= completions && std::chrono::steady_clock::now() < deadline) {
        processed += coordinator.advance();
        std::this_thread::yield();
    }
    return processed;
}

void expectCompletion(const CompletionEvidence &event, const M5RenderIdentity &id, Status status) {
    EXPECT_EQ(event.identity, id);
    EXPECT_EQ(event.generation, kGeneration);
    EXPECT_EQ(event.rate, kRate);
    EXPECT_EQ(event.start, kStart);
    EXPECT_EQ(event.end, kEnd);
    EXPECT_EQ(event.status, status);
}

struct ResidentPcm {
    M5ResidentPcmReader reader;
    M5RenderIdentity identity;

    static M5PcmStatus read(void *context, std::int64_t sample, std::span<float> out) noexcept {
        const auto &pcm = *static_cast<ResidentPcm *>(context);
        return pcm.reader.read(sample, out, pcm.identity) == M5CacheStatus::Ready
                   ? M5PcmStatus::Ready
                   : M5PcmStatus::Unavailable;
    }
};

TEST(M5RenderPreparationTest, WorkerPublishesOwningBundleAndProcessesEveryFrame) {
    constexpr std::size_t kBlock = 1024;
    constexpr std::uint32_t kPageFrames = 509;
    dsp::test::UniqueTempDirectory cache("m5-render-preparation");
    auto work = request();
    work.vocalPcm = stereoTones({226.0, 452.0});
    work.keysPcm = stereoTones({261.626, 329.628, 391.995});
    work.sourcePcm = stereoTones({65.406, 130.812});

    CompletionProbe probe;
    work.renderFunction =
        probe.wrap(M5RenderPreparation::callback({.cacheRoot = cache.path(),
                                                  .pcmPageFrames = kPageFrames,
                                                  .timelinePageFrames = 1,
                                                  .partition = kBlock,
                                                  .keysRevision = kKeysRevision}));
    M5Quota quota(M5RenderBudget::kDiskCache);
    M5RenderCoordinator coordinator(&quota, 2, kGeneration);
    const auto &id = work.identity;
    ASSERT_EQ(coordinator.request(work), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(id));
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(id));
    ASSERT_EQ(advanceThroughStop(coordinator, 4), 5u);
    ASSERT_EQ(coordinator.state(), State::Ready);
    EXPECT_EQ(coordinator.activeResources(), nullptr);
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(id));
    const auto *bundle = coordinator.activeResources();
    ASSERT_NE(bundle, nullptr);
    EXPECT_EQ(bundle->identity(), id);
    EXPECT_EQ(bundle->readiness(), M5RenderBundle::Readiness::Ready);
    EXPECT_EQ(bundle->completedMask(), kStreams);
    EXPECT_EQ(coordinator.activeBundle()->generation, kGeneration);

    ASSERT_EQ(probe.count, 4u);
    const std::array dependencies{id.sourcePcm, id.modulation, id.harmonic, kKeysRevision};
    for (const auto &event : probe.events) {
        SCOPED_TRACE(static_cast<int>(event.stream));
        expectCompletion(event, id, Status::Ready);
        ASSERT_LT(static_cast<std::size_t>(event.stream), dependencies.size());
        EXPECT_EQ(event.dependency, dependencies[static_cast<std::size_t>(event.stream)]);
        ASSERT_NE(event.resource, nullptr);
        ASSERT_EQ(event.resource, bundle->resource(event.stream));
        EXPECT_TRUE(event.resource->finalized());
    }

    const auto *pcm = bundle->pcmResource();
    const auto *modulation = bundle->timelineResource(Stream::Modulation);
    const auto *harmonic = bundle->timelineResource(Stream::Harmonic);
    const auto *wet = bundle->wetResource();
    ASSERT_NE(pcm, nullptr);
    ASSERT_NE(modulation, nullptr);
    ASSERT_NE(harmonic, nullptr);
    ASSERT_NE(wet, nullptr);
    EXPECT_EQ(pcm->residentGeneration(), kGeneration);
    EXPECT_EQ(wet->residentGeneration(), kGeneration);
    EXPECT_EQ(modulation->residentGeneration(), pcm->residentGeneration());
    EXPECT_EQ(harmonic->residentGeneration(), pcm->residentGeneration());
    ASSERT_EQ(pcm->store().frameCount(), kFrames);
    ASSERT_EQ(wet->store().frameCount(), kFrames);
    ASSERT_EQ(modulation->store().frameCount(), 1 + (kFrames - 2048) / 512);
    ASSERT_EQ(harmonic->store().frameCount(), 1 + (kFrames - 8192 - 1) / 512);

    const auto *mod = modulation->modulationProvider();
    const auto *harm = harmonic->harmonicProvider();
    ASSERT_NE(mod, nullptr);
    ASSERT_NE(harm, nullptr);
    EXPECT_EQ(mod->sourceRange(), kEnd);
    EXPECT_EQ(harm->sourceRange(), kEnd);
    EXPECT_EQ(mod->windowSize(), 2048);
    EXPECT_EQ(harm->windowSize(), 8192);
    EXPECT_EQ(mod->firstFrameSample(), kStart + 2048);
    EXPECT_EQ(harm->firstFrameSample(), kStart + 8192);
    const auto pcmSlots = M5RenderPreparation::kPcmSlots;
    const auto timelineSlots = M5RenderPreparation::kTimelineSlots;
    ASSERT_LT(pcmSlots * kPageFrames, kFrames);
    for (const auto *resource : {pcm, static_cast<const M5PcmResource *>(wet)}) {
        EXPECT_EQ(resource->pagePool()->size(), pcmSlots);
        EXPECT_TRUE(resource->pagePool()->isResidentPage(0, kGeneration));
        EXPECT_FALSE(resource->pagePool()->isResidentPage(3, kGeneration));
    }
    for (const auto *resource : {modulation, harmonic}) {
        EXPECT_LT(timelineSlots, resource->store().frameCount());
        EXPECT_EQ(resource->pagePool()->size(), timelineSlots);
        EXPECT_TRUE(resource->pagePool()->isResidentPage(0, kGeneration));
        EXPECT_FALSE(resource->pagePool()->isResidentPage(1, kGeneration));
    }
    EXPECT_EQ(bundle->servicePlaybackWindow(kStart, kFrames), M5PrefetchStatus::QueueFull);
    EXPECT_EQ(bundle->servicePlaybackWindow(kEnd, 1), M5PrefetchStatus::Missing);

    const auto reader = [&](const M5PcmResource &resource) {
        const auto &config = resource.store().config();
        return ResidentPcm{{resource.pagePool(), id, config.channels, config.pageFrames, kStart,
                            kEnd, resource.residentGeneration()},
                           id};
    };
    auto dry = reader(*pcm);
    auto tail = reader(*wet);
    EXPECT_EQ(wet->identity().startSample, kStart);
    EXPECT_EQ(wet->identity().endSample, kEnd);
    EXPECT_EQ(wet->identity().keysRevision, kKeysRevision);
    std::array<float, 2> absent{};
    EXPECT_EQ(dry.reader.read(kEnd - 1, absent, id), M5CacheStatus::Missing);
    EXPECT_EQ(tail.reader.read(kEnd - 1, absent, id), M5CacheStatus::Missing);
    M5SignalPathConfig config{};
    config.enabled = true;
    config.keysTailEnabled = true;
    config.sampleRate = kRate;
    config.projectSample = kStart;
    config.modulation = mod;
    config.modulationRevision = id.modulation;
    config.harmonic = harm;
    config.harmonicRevision = id.harmonic;
    config.tunedBass = {&dry, ResidentPcm::read, id.sourcePcm, id.sourcePcm, kRate, kStart, kEnd,
                        true};
    config.keysTail = {&tail, ResidentPcm::read, kKeysRevision, kKeysRevision, kRate, kStart, kEnd,
                       true};
    ASSERT_TRUE(coordinator.activateConfiguration(id, config));
    auto path = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(path->prepare(*coordinator.activeConfiguration()));
    ASSERT_EQ(path->status(), M5PathStatus::Ready);
    ASSERT_TRUE(path->keysTailEnabled());
    ASSERT_EQ(path->latencySamples(), 0);

    std::array<float, 2 * kBlock> tuned{}, disk{}, renderedWet{}, bass{}, riff{}, keys{}, wetOut{},
        vocal{}, master{};
    double dryEnergy = 0, wetEnergy = 0, pitchDifference = 0, mixDifference = 0;
    std::uint64_t modIndex = 0, harmIndex = 0;
    bool detunedVocal = false;
    for (std::size_t first = 0; first < kFrames; first += kBlock) {
        const auto frames = std::min(kBlock, kFrames - first);
        const auto sample = kStart + static_cast<std::int64_t>(first);
        const auto samples = 2 * frames;
        const auto blockEnd = sample + static_cast<std::int64_t>(frames);
        ASSERT_EQ(bundle->servicePlaybackWindow(sample, frames), M5PrefetchStatus::Ready);
        while (modIndex < mod->frameCount() &&
               mod->firstFrameSample() + static_cast<std::int64_t>(modIndex) * mod->hopSize() <
                   blockEnd) {
            ModulationFrame onDisk{}, resident{};
            ASSERT_EQ(modulation->store().read(modIndex, id.modulation, &onDisk),
                      M5ReadStatus::Ready);
            ASSERT_EQ(mod->readFrameByIndex(modIndex++, resident), M5ControlStatus::Valid);
            EXPECT_EQ(resident.frameIndex, onDisk.frameIndex);
            EXPECT_EQ(resident.freqHz, onDisk.freqHz);
            if ((resident.validFlags & ModulationFrame::ValidPitch) && resident.freqHz > 220 &&
                resident.freqHz < 232 && std::abs(resident.centsDeviation) > 5)
                detunedVocal = true;
        }
        while (harmIndex < harm->frameCount() &&
               harm->firstFrameSample() + static_cast<std::int64_t>(harmIndex) * harm->hopSize() <
                   blockEnd) {
            HarmonicContextFrame onDisk{}, resident{};
            ASSERT_EQ(harmonic->store().read(harmIndex, id.harmonic, &onDisk), M5ReadStatus::Ready);
            ASSERT_EQ(harm->readFrameByIndex(harmIndex++, resident), M5ControlStatus::Valid);
            EXPECT_EQ(resident.frameIndex, onDisk.frameIndex);
            EXPECT_EQ(resident.bassMidiNote, onDisk.bassMidiNote);
        }
        const auto tunedBlock = std::span(tuned).first(samples);
        const auto wetBlock = std::span(renderedWet).first(samples);
        ASSERT_EQ(dry.reader.read(sample, tunedBlock, id), M5CacheStatus::Ready);
        ASSERT_EQ(pcm->store().read(sample, std::span(disk).first(samples), id),
                  M5CacheStatus::Ready);
        ASSERT_TRUE(std::equal(tunedBlock.begin(), tunedBlock.end(), disk.begin()));
        ASSERT_EQ(tail.reader.read(sample, wetBlock, id), M5CacheStatus::Ready);
        ASSERT_EQ(wet->store().read(sample, std::span(disk).first(samples), id),
                  M5CacheStatus::Ready);
        ASSERT_TRUE(std::equal(wetBlock.begin(), wetBlock.end(), disk.begin()));
        ASSERT_TRUE(finite(tunedBlock));
        ASSERT_TRUE(finite(wetBlock));
        dryEnergy += energy(tunedBlock);
        wetEnergy += energy(wetBlock);

        ASSERT_TRUE(work.sourcePcm->read(sample, std::span(bass).first(samples)));
        ASSERT_TRUE(work.keysPcm->read(sample, std::span(keys).first(samples)));
        ASSERT_TRUE(work.vocalPcm->read(sample, std::span(vocal).first(samples)));
        ASSERT_EQ(path->processInterleaved(bass.data(), riff.data(), vocal.data(), vocal.data(),
                                           keys.data(), wetOut.data(), master.data(), frames),
                  M5PathStatus::Ready);
        ASSERT_TRUE(finite(std::span(master).first(samples)));
        ASSERT_TRUE(std::equal(wetBlock.begin(), wetBlock.end(), wetOut.begin()));
        for (std::size_t i = 0; i < samples; ++i) {
            // The only transform in the dry worker path is the MicroTuner.
            pitchDifference += std::abs(tuned[i] - bass[i]);
            const float unprocessed = bass[i] + keys[i] + vocal[i];
            const float processed = tuned[i] + keys[i] + vocal[i] + renderedWet[i];
            EXPECT_NEAR(master[i], processed, 1e-6f);
            mixDifference += std::abs(master[i] - unprocessed);
        }
    }
    EXPECT_EQ(modIndex, mod->frameCount());
    EXPECT_EQ(harmIndex, harm->frameCount());
    EXPECT_TRUE(detunedVocal);
    EXPECT_EQ(dry.reader.read(kStart, absent, id), M5CacheStatus::Missing);
    ASSERT_EQ(bundle->servicePlaybackWindow(kStart, kBlock), M5PrefetchStatus::Ready);
    EXPECT_EQ(dry.reader.read(kStart, absent, id), M5CacheStatus::Ready);
    EXPECT_EQ(tail.reader.read(kStart, absent, id), M5CacheStatus::Ready);
    EXPECT_GT(dryEnergy, 1.0);
    EXPECT_GT(wetEnergy, 1e-4);
    EXPECT_GT(pitchDifference, 1.0);
    EXPECT_GT(mixDifference, 1.0);
    EXPECT_EQ(path->status(), M5PathStatus::Ready);
}

TEST(M5RenderPreparationTest, PreCancelledRequestEmitsExactlyOneTerminalCompletion) {
    dsp::test::UniqueTempDirectory cache("m5-render-cancelled");
    const auto value = request();
    const M5RenderWorkRequest work{.identity = value.identity,
                                   .requestGeneration = kGeneration,
                                   .requiredStreams = kStreams,
                                   .startSample = kStart,
                                   .endSample = kEnd,
                                   .sampleRate = kRate,
                                   .sourcePcm = stereoTones({65.406})};
    CompletionProbe probe;
    M5RenderPreparation({.cacheRoot = cache.path()})
        .prepare(work, std::atomic_bool{true},
                 [&](M5StreamCompletion completion) { probe.record(completion); });
    ASSERT_EQ(probe.count, 1u);
    expectCompletion(probe.events.front(), work.identity, Status::Cancelled);
    EXPECT_EQ(probe.events.front().resource, nullptr);
    EXPECT_TRUE(std::filesystem::is_empty(cache.path()));
}

TEST(M5RenderPreparationTest, WorkerResourceLimitEmitsOneTerminalAndReleasesReservations) {
    dsp::test::UniqueTempDirectory cache("m5-render-resource-limit");
    auto work = request();
    work.sourcePcm = stereoTones({65.406});
    work.residentPcmBytes = 1;
    CompletionProbe probe;
    work.renderFunction = probe.wrap(M5RenderPreparation::callback({.cacheRoot = cache.path()}));
    M5Quota quota(M5RenderBudget::kDiskCache);
    M5RenderCoordinator coordinator(&quota, 2, kGeneration);
    ASSERT_EQ(coordinator.request(work), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(work.identity));
    ASSERT_EQ(advanceThroughStop(coordinator, 1), 2u);
    ASSERT_EQ(probe.count, 1u);
    expectCompletion(probe.events.front(), work.identity, Status::ResourceLimited);
    EXPECT_EQ(probe.events.front().resource, nullptr);
    EXPECT_EQ(coordinator.state(), State::ResourceLimited);
    EXPECT_EQ(coordinator.activeResources(), nullptr);
    EXPECT_EQ(coordinator.residentBundleCount(), 0u);
    EXPECT_EQ(coordinator.workerTempBytes(), 0u);
    EXPECT_EQ(coordinator.residentPcmBytes(), 0u);
    EXPECT_EQ(coordinator.residentTimelineBytes(), 0u);
    EXPECT_EQ(coordinator.diskCacheBytes(), 0u);
    EXPECT_EQ(quota.used(), 0u);
    EXPECT_TRUE(std::filesystem::is_empty(cache.path()));
}

TEST(M5RenderPreparationTest, RejectsInvalidCompletionsWithoutAdvancingReadiness) {
    auto work = request();
    work.requiredStreams = M5PcmStream | M5ModulationStream;
    const auto completion = [&](Stream stream, std::uint64_t dependency) {
        return M5StreamCompletion{work.identity,
                                  kGeneration,
                                  stream,
                                  dependency,
                                  kRate,
                                  kStart,
                                  kEnd,
                                  Status::Ready,
                                  std::make_unique<M5MemoryResource>(M5FinalizedResource::Metadata{
                                      stream, dependency, kRate, kStart, kEnd, 1})};
    };
    M5RenderCoordinator coordinator(nullptr, 2, kGeneration);
    ASSERT_EQ(coordinator.request(work), M5RenderCoordinator::RequestResult::Accepted);
    const auto &id = work.identity;
    // Out of order relative to the request lifecycle: delivery before Rendering.
    EXPECT_FALSE(coordinator.acceptCompletion(completion(Stream::Pcm, id.sourcePcm)));
    ASSERT_TRUE(coordinator.beginRendering(id));
    ASSERT_TRUE(coordinator.acceptCompletion(completion(Stream::Pcm, id.sourcePcm)));
    EXPECT_FALSE(coordinator.acceptCompletion(completion(Stream::Pcm, id.sourcePcm)));
    EXPECT_FALSE(coordinator.acceptCompletion(completion(Stream::KeysWet, kKeysRevision)));

    auto stale = completion(Stream::Modulation, id.modulation);
    --stale.requestGeneration;
    EXPECT_FALSE(coordinator.acceptCompletion(std::move(stale)));
    auto wrongRange = completion(Stream::Modulation, id.modulation);
    --wrongRange.endSample;
    EXPECT_FALSE(coordinator.acceptCompletion(std::move(wrongRange)));
    auto wrongRate = completion(Stream::Modulation, id.modulation);
    wrongRate.sampleRate = 44100;
    EXPECT_FALSE(coordinator.acceptCompletion(std::move(wrongRate)));
    auto wrongDependency = completion(Stream::Modulation, id.modulation);
    ++wrongDependency.dependencyIdentity;
    EXPECT_FALSE(coordinator.acceptCompletion(std::move(wrongDependency)));
    auto wrongType = completion(Stream::Harmonic, id.modulation);
    wrongType.stream = Stream::Modulation;
    EXPECT_FALSE(coordinator.acceptCompletion(std::move(wrongType)));
    auto missingHandle = completion(Stream::Modulation, id.modulation);
    missingHandle.resource.reset();
    EXPECT_FALSE(coordinator.acceptCompletion(std::move(missingHandle)));

    EXPECT_EQ(coordinator.state(), State::Rendering);
    EXPECT_FALSE(coordinator.activateAtStoppedBoundary(id));
    ASSERT_TRUE(coordinator.acceptCompletion(completion(Stream::Modulation, id.modulation)));
    EXPECT_EQ(coordinator.state(), State::Ready);
    EXPECT_FALSE(coordinator.acceptCompletion(completion(Stream::Modulation, id.modulation)));
}
} // namespace
