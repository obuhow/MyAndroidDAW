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

std::shared_ptr<const std::vector<float>> stereoTones(std::initializer_list<double> frequencies) {
    auto pcm = std::make_shared<std::vector<float>>(2 * kFrames);
    for (std::size_t i = 0; i < kFrames; ++i) {
        double sample = 0;
        for (const auto hz : frequencies)
            sample += 0.15 * std::sin(2 * std::numbers::pi * hz * i / kRate);
        (*pcm)[2 * i] = static_cast<float>(sample);
        (*pcm)[2 * i + 1] = static_cast<float>(0.75 * sample);
    }
    return pcm;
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

struct DryPcm {
    M5ResidentPcmReader reader;
    M5RenderIdentity identity;

    static M5PcmStatus read(void *context, std::int64_t sample, std::span<float> out) noexcept {
        const auto &dry = *static_cast<DryPcm *>(context);
        return dry.reader.read(sample, out, dry.identity) == M5CacheStatus::Ready
                   ? M5PcmStatus::Ready
                   : M5PcmStatus::Unavailable;
    }
};

struct WetPcm {
    RenderedWetReader reader;
    RenderedWetIdentity identity;

    static M5PcmStatus read(void *context, std::int64_t sample, std::span<float> out) noexcept {
        const auto &wet = *static_cast<WetPcm *>(context);
        return wet.reader.read(wet.identity, sample, out) == RenderedWetStatus::Ready
                   ? M5PcmStatus::Ready
                   : M5PcmStatus::Unavailable;
    }
};

TEST(M5RenderPreparationTest, WorkerPublishesOwningBundleAndProcessesEveryFrame) {
    dsp::test::UniqueTempDirectory cache("m5-render-preparation");
    auto work = request();
    work.vocalPcm = stereoTones({226.0, 452.0});
    work.keysPcm = stereoTones({261.626, 329.628, 391.995});
    work.sourcePcm = stereoTones({65.406, 130.812});
    for (const auto &role : {work.vocalPcm, work.keysPcm, work.sourcePcm}) {
        ASSERT_EQ(role->size(), 2 * kFrames);
        ASSERT_TRUE(finite(*role));
    }

    CompletionProbe probe;
    work.renderFunction =
        probe.wrap(M5RenderPreparation::callback({.cacheRoot = cache.path(),
                                                  .pcmPageFrames = 997,
                                                  .timelinePageFrames = 16,
                                                  .partition = 1024,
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
    ASSERT_NE(wet->timeline(), nullptr);
    EXPECT_EQ(pcm->residentGeneration(), kGeneration);
    EXPECT_EQ(modulation->residentGeneration(), pcm->residentGeneration());
    EXPECT_EQ(harmonic->residentGeneration(), pcm->residentGeneration());
    ASSERT_EQ(pcm->store().frameCount(), kFrames);
    ASSERT_EQ(modulation->store().frameCount(), 1 + (kFrames - 2048) / 512);
    ASSERT_EQ(harmonic->store().frameCount(), 1 + (kFrames - 8192 - 1) / 512);

    const auto *mod = modulation->modulationProvider();
    const auto *harm = harmonic->harmonicProvider();
    ASSERT_NE(mod, nullptr);
    ASSERT_NE(harm, nullptr);
    EXPECT_EQ(mod->sourceRange(), kEnd);
    EXPECT_EQ(harm->sourceRange(), kEnd);
    bool detunedVocal = false;
    for (std::uint64_t i = 0; i < modulation->store().frameCount(); ++i) {
        ModulationFrame disk{}, resident{};
        ASSERT_EQ(modulation->store().read(i, id.modulation, &disk), M5ReadStatus::Ready);
        ASSERT_EQ(mod->readFrameByIndex(i, resident), M5ControlStatus::Valid);
        EXPECT_EQ(resident.frameIndex, disk.frameIndex);
        EXPECT_EQ(resident.freqHz, disk.freqHz);
        if ((resident.validFlags & ModulationFrame::ValidPitch) && resident.freqHz > 220 &&
            resident.freqHz < 232 && std::abs(resident.centsDeviation) > 5)
            detunedVocal = true;
    }
    EXPECT_TRUE(detunedVocal);
    for (std::uint64_t i = 0; i < harmonic->store().frameCount(); ++i) {
        HarmonicContextFrame disk{}, resident{};
        ASSERT_EQ(harmonic->store().read(i, id.harmonic, &disk), M5ReadStatus::Ready);
        ASSERT_EQ(harm->readFrameByIndex(i, resident), M5ControlStatus::Valid);
        EXPECT_EQ(resident.frameIndex, disk.frameIndex);
        EXPECT_EQ(resident.bassMidiNote, disk.bassMidiNote);
    }

    const auto &pcmConfig = pcm->store().config();
    DryPcm dry{{pcm->pagePool(), id, pcmConfig.channels, pcmConfig.pageFrames, kStart, kEnd,
                pcm->residentGeneration()},
               id};
    WetPcm tail{RenderedWetReader(wet->timeline()), wet->timeline()->identity()};
    EXPECT_EQ(tail.identity.startSample, kStart);
    EXPECT_EQ(tail.identity.endSample, kEnd);
    EXPECT_EQ(tail.identity.keysRevision, kKeysRevision);
    M5SignalPathConfig config{};
    config.enabled = true;
    config.keysTailEnabled = true;
    config.sampleRate = kRate;
    config.projectSample = kStart;
    config.modulation = mod;
    config.modulationRevision = id.modulation;
    config.harmonic = harm;
    config.harmonicRevision = id.harmonic;
    config.tunedBass = {&dry, DryPcm::read, id.sourcePcm, id.sourcePcm, kRate, kStart, kEnd, true};
    config.keysTail = {&tail, WetPcm::read, kKeysRevision, kKeysRevision,
                       kRate, kStart,       kEnd,          true};
    ASSERT_TRUE(coordinator.activateConfiguration(id, config));
    auto path = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(path->prepare(*coordinator.activeConfiguration()));
    ASSERT_EQ(path->status(), M5PathStatus::Ready);
    ASSERT_TRUE(path->keysTailEnabled());
    ASSERT_EQ(path->latencySamples(), 0);

    constexpr std::size_t kBlock = 1024;
    std::array<float, 2 * kBlock> tuned{}, disk{}, renderedWet{}, bass{}, riff{}, keys{}, wetOut{},
        master{};
    double dryEnergy = 0, wetEnergy = 0, pitchDifference = 0, mixDifference = 0;
    for (std::size_t first = 0; first < kFrames; first += kBlock) {
        const auto frames = std::min(kBlock, kFrames - first);
        const auto sample = kStart + static_cast<std::int64_t>(first);
        const auto samples = 2 * frames;
        const auto tunedBlock = std::span(tuned).first(samples);
        const auto wetBlock = std::span(renderedWet).first(samples);
        ASSERT_EQ(dry.reader.read(sample, tunedBlock, id), M5CacheStatus::Ready);
        ASSERT_EQ(pcm->store().read(sample, std::span(disk).first(samples), id),
                  M5CacheStatus::Ready);
        ASSERT_TRUE(std::equal(tunedBlock.begin(), tunedBlock.end(), disk.begin()));
        ASSERT_EQ(tail.reader.read(tail.identity, sample, wetBlock), RenderedWetStatus::Ready);
        ASSERT_TRUE(finite(tunedBlock));
        ASSERT_TRUE(finite(wetBlock));
        dryEnergy += energy(tunedBlock);
        wetEnergy += energy(wetBlock);

        const auto *bassInput = work.sourcePcm->data() + 2 * first;
        const auto *keysInput = work.keysPcm->data() + 2 * first;
        const auto *vocal = work.vocalPcm->data() + 2 * first;
        std::copy_n(bassInput, samples, bass.begin());
        std::copy_n(keysInput, samples, keys.begin());
        ASSERT_EQ(path->processInterleaved(bass.data(), riff.data(), vocal, vocal, keys.data(),
                                           wetOut.data(), master.data(), frames),
                  M5PathStatus::Ready);
        ASSERT_TRUE(finite(std::span(master).first(samples)));
        ASSERT_TRUE(std::equal(wetBlock.begin(), wetBlock.end(), wetOut.begin()));
        for (std::size_t i = 0; i < samples; ++i) {
            // The only transform in the dry worker path is the MicroTuner.
            pitchDifference += std::abs(tuned[i] - bassInput[i]);
            const float unprocessed = bassInput[i] + keysInput[i] + vocal[i];
            const float processed = tuned[i] + keysInput[i] + vocal[i] + renderedWet[i];
            EXPECT_NEAR(master[i], processed, 1e-6f);
            mixDifference += std::abs(master[i] - unprocessed);
        }
    }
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
