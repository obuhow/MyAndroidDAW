#include "dsp/m5/M5RenderPreparation.h"
#include "TemporaryPath.h"
#include "dsp/TempoGrid.h"
#include "dsp/m5/M5RenderCoordinator.h"
#include "dsp/m5/M5ResidentReader.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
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

TEST(M5RenderPreparationTest, RestartReconcilesStaleDirectoriesBeforeDiskAdmission) {
    dsp::test::UniqueTempDirectory directory("m5-stale-quota");
    const auto stale = directory.path() / "1.2.prep.3.4.5";
    ASSERT_TRUE(std::filesystem::create_directory(stale));
    constexpr std::uint64_t staleBytes = 193;
    {
        std::ofstream file(stale / "bass.pcm", std::ios::binary);
        file.seekp(staleBytes - 1).put('\0');
        ASSERT_TRUE(file);
    }
    const auto memory = std::make_shared<M5MemoryReservation::Ledger>();
    const M5MetadataAllocator<char> allocator{memory, M5RenderBudget::kAggregate};
    auto ledger = std::make_shared<M5DiskReservation::Ledger>(0, allocator);
    ASSERT_TRUE(ledger->reconcile(directory.path()));
    EXPECT_EQ(ledger->load(), staleBytes);
    ASSERT_TRUE(ledger->reconcile(directory.path()));
    EXPECT_EQ(ledger->load(), staleBytes);
    M5DiskReservation::Ledger concurrent(0, allocator);
    EXPECT_FALSE(concurrent.reconcile(directory.path()));

    using std::filesystem::perms;
    std::filesystem::permissions(directory.path(), perms::owner_read | perms::owner_exec);
    std::filesystem::permissions(stale, perms::owner_read | perms::owner_exec);
    auto exact = M5DiskReservation::acquire(ledger, 7, staleBytes + 7);
    auto extra = M5DiskReservation::acquire(ledger, 1, staleBytes + 7);
    std::filesystem::permissions(stale, perms::owner_all);
    std::filesystem::permissions(directory.path(), perms::owner_all);
    ASSERT_TRUE(exact);
    EXPECT_FALSE(extra);
    EXPECT_EQ(ledger->load(), staleBytes + 7);
    auto retry = M5DiskReservation::acquire(ledger, 1, staleBytes + 7);
    ASSERT_TRUE(retry);
    EXPECT_EQ(ledger->load(), 8u);
    EXPECT_FALSE(std::filesystem::exists(stale));
}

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
    explicit StereoTones(std::initializer_list<double> frequencies, std::int64_t end = kEnd,
                         std::int32_t rate = kRate)
        : frequencies_(frequencies), end_(end), rate_(rate) {}

    bool covers(std::int64_t start, std::int64_t end, std::int32_t rate) const noexcept override {
        return start >= kStart && start <= end && end <= end_ && rate == rate_;
    }

    bool read(std::int64_t start, std::span<float> out) const override {
        const auto frames = static_cast<std::int64_t>(out.size() / 2);
        if (out.size() % 2 != 0 ||
            frames > static_cast<std::int64_t>(M5RenderSession::kMaxPartition) ||
            !covers(start, start + frames, rate_))
            return false;
        for (std::int64_t i = 0; i < frames; ++i) {
            double sample = 0;
            for (const auto hz : frequencies_)
                sample += 0.15 * std::sin(2 * std::numbers::pi * hz * (start - kStart + i) / rate_);
            out[2 * i] = static_cast<float>(sample);
            out[2 * i + 1] = static_cast<float>(0.75 * sample);
        }
        return true;
    }

  private:
    std::vector<double> frequencies_;
    std::int64_t end_;
    std::int32_t rate_;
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

void expectPreparedVocal(std::shared_ptr<const M5PreparationPcmSource> vocal,
                         std::shared_ptr<const M5PreparationPcmSource> keys, bool audible,
                         double tempoBpm = 0.0) {
    dsp::test::UniqueTempDirectory cache("m5-prepared-vocal");
    auto id = request().identity;
    id.endSample = kStart + 16384;
    const M5RenderWorkRequest work{.identity = id,
                                   .requestGeneration = kGeneration,
                                   .requiredStreams =
                                       M5PcmStream | M5ModulationStream | M5HarmonicStream,
                                   .startSample = kStart,
                                   .endSample = id.endSample,
                                   .sampleRate = kRate,
                                   .tempoBpm = tempoBpm,
                                   .sourcePcm = stereoTones({65.406, 130.812}),
                                   .vocalPcm = std::move(vocal),
                                   .keysPcm = std::move(keys)};
    M5RenderBundle bundle(id, work.requiredStreams, work.startSample, work.endSample);
    M5RenderPreparation({.cacheRoot = cache.path()})
        .prepare(work, std::atomic_bool{false}, [&](M5StreamCompletion completion) {
            EXPECT_EQ(completion.status, Status::Ready);
            EXPECT_TRUE(bundle.accept(std::move(completion)));
        });
    ASSERT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Ready);
    ASSERT_EQ(bundle.servicePlaybackWindow(work.startSample, work.endSample - work.startSample),
              M5PrefetchStatus::Ready);
    const auto *mod = bundle.timelineResource(Stream::Modulation)->modulationProvider();
    const auto *harm = bundle.timelineResource(Stream::Harmonic)->harmonicProvider();
    ASSERT_NE(mod, nullptr);
    ASSERT_NE(harm, nullptr);
    bool bassContext = false;
    bool keysContext = false;
    bool vocalPitch = false;
    for (std::uint64_t i = 0; i < mod->frameCount(); ++i) {
        ModulationFrame frame{};
        ASSERT_EQ(mod->readFrameByIndex(i, frame), M5ControlStatus::Valid);
        const bool validTempo =
            std::isfinite(tempoBpm) && tempoBpm >= dsp::kMinBpm && tempoBpm <= dsp::kMaxBpm;
        if (validTempo) {
            EXPECT_TRUE((frame.validFlags & ModulationFrame::ValidTempo) != 0);
            EXPECT_FLOAT_EQ(frame.bpm, static_cast<float>(tempoBpm));
            const auto expectedBeatPhase =
                std::fmod(static_cast<double>(frame.frameIndex) * tempoBpm / (60.0 * kRate), 1.0);
            EXPECT_NEAR(frame.beatPhase, expectedBeatPhase, 1e-6);
        } else {
            EXPECT_EQ(frame.validFlags & ModulationFrame::ValidTempo, 0u);
            EXPECT_FLOAT_EQ(frame.bpm, static_cast<float>(dsp::kDefaultBpm));
            EXPECT_FLOAT_EQ(frame.beatPhase, 0.0F);
        }
        if (audible) {
            EXPECT_GT(frame.vocalEnvelope, 0.0f);
            vocalPitch |= (frame.validFlags & ModulationFrame::ValidPitch) &&
                          frame.freqHz > 220.0f && frame.freqHz < 232.0f;
        } else {
            EXPECT_EQ(frame.validFlags, ModulationFrame::ValidEnvelope);
            EXPECT_EQ(frame.freqHz, 0.0f);
            EXPECT_EQ(frame.centsDeviation, 0.0f);
            EXPECT_EQ(frame.vocalEnvelope, 0.0f);
        }
    }
    for (std::uint64_t i = 0; i < harm->frameCount(); ++i) {
        HarmonicContextFrame frame{};
        ASSERT_EQ(harm->readFrameByIndex(i, frame), M5ControlStatus::Valid);
        bassContext |= (frame.validFlags & HarmonicContextFrame::ValidBass) != 0;
        for (std::size_t note = 0; note < frame.activeNoteCount; ++note)
            keysContext |= frame.activeNotes[note].midiNote >= 60;
    }
    EXPECT_TRUE(bassContext);
    EXPECT_EQ(keysContext, work.keysPcm != nullptr);
    EXPECT_EQ(vocalPitch, audible);
    const auto *pcm = bundle.pcmResource();
    ASSERT_NE(pcm, nullptr);
    std::array<float, 2048> prepared{}, original{};
    double difference = 0;
    for (auto sample = work.startSample; sample < work.endSample; sample += 1024) {
        ASSERT_EQ(pcm->store().read(sample, prepared, id), M5CacheStatus::Ready);
        ASSERT_TRUE(work.sourcePcm->read(sample, original));
        ASSERT_TRUE(finite(prepared));
        if (!audible) {
            EXPECT_EQ(prepared, original);
        }
        for (std::size_t i = 0; i < prepared.size(); ++i)
            difference += std::abs(prepared[i] - original[i]);
    }
    if (audible) {
        EXPECT_GT(difference, 1.0);
    }
}

TEST(M5RenderPreparationTest, AbsentVocalKeepsKeysAndBassContextButNoVocalControls) {
    expectPreparedVocal({}, stereoTones({261.626, 329.628, 391.995}), false);
}

TEST(M5RenderPreparationTest, SilentVocalKeepsBreathAndPitchNeutral) {
    expectPreparedVocal(stereoTones({}), stereoTones({261.626, 329.628, 391.995}), false);
}

TEST(M5RenderPreparationTest, AudibleVocalDrivesEnvelopeAndBassPitchCorrection) {
    expectPreparedVocal(stereoTones({226.0, 452.0}), stereoTones({261.626, 329.628, 391.995}),
                        true);
}

TEST(M5RenderPreparationTest, CommittedTempoProjectsToAbsoluteModulationFrames) {
    expectPreparedVocal(stereoTones({226.0, 452.0}), stereoTones({261.626, 329.628, 391.995}), true,
                        90.0);
}

TEST(M5RenderPreparationTest, InvalidCommittedTempoUsesDeterministicFallback) {
    const auto vocal = stereoTones({226.0, 452.0});
    const auto keys = stereoTones({261.626, 329.628, 391.995});
    expectPreparedVocal(vocal, keys, true, std::numeric_limits<double>::quiet_NaN());
    expectPreparedVocal(vocal, keys, true, dsp::kMaxBpm + 1.0);
}

TEST(M5RenderPreparationTest, BassOnlyDoesNotBecomeGhostLead) {
    expectPreparedVocal({}, {}, false);
}

TEST(M5RenderPreparationTest, Rejects44100PcmWithoutAnalysisOrCacheFiles) {
    dsp::test::UniqueTempDirectory cache("m5-prepare-rate");
    auto id = request().identity;
    const auto source =
        std::make_shared<const StereoTones>(std::initializer_list<double>{65.406}, kEnd, 44100);
    for (const int rate : {kRate, 44100}) {
        SCOPED_TRACE(rate);
        id.sampleRate = rate;
        const M5RenderWorkRequest work{.identity = id,
                                       .requestGeneration = kGeneration,
                                       .requiredStreams = kStreams,
                                       .startSample = kStart,
                                       .endSample = kEnd,
                                       .sampleRate = rate,
                                       .sourcePcm = source};
        int completions = 0;
        M5RenderPreparation({.cacheRoot = cache.path()})
            .prepare(work, std::atomic_bool{false}, [&](M5StreamCompletion completion) {
                ++completions;
                EXPECT_EQ(completion.status, Status::Failed);
                EXPECT_EQ(completion.resource, nullptr);
            });
        EXPECT_EQ(completions, 1);
        EXPECT_TRUE(std::filesystem::is_empty(cache.path()));
    }
}

TEST(M5RenderPreparationTest, DefaultPrefetchWindowIsIndependentOfPartition) {
    dsp::test::UniqueTempDirectory cache("m5-prepare-window");
    auto id = request().identity;
    constexpr std::uint32_t frames = 100003;
    constexpr std::uint32_t pageFrames = M5RenderPreparation::kMaxPcmPageFrames;
    constexpr std::uint32_t window = 96000;
    id.endSample = kStart + frames;
    const M5RenderWorkRequest work{.identity = id,
                                   .requestGeneration = kGeneration,
                                   .requiredStreams = M5PcmStream,
                                   .startSample = kStart,
                                   .endSample = id.endSample,
                                   .sampleRate = kRate,
                                   .sourcePcm = std::make_shared<const StereoTones>(
                                       std::initializer_list<double>{65.406}, id.endSample)};
    id.modulation = 0;
    auto pcmOnly = work;
    pcmOnly.identity = id;
    for (const std::size_t partition : {128, 256, 512, 4096}) {
        SCOPED_TRACE(partition);
        M5RenderBundle bundle(id, pcmOnly.requiredStreams, kStart, id.endSample);
        M5RenderPreparation({.cacheRoot = cache.path(), .partition = partition})
            .prepare(pcmOnly, std::atomic_bool{false}, [&](M5StreamCompletion completion) {
                EXPECT_TRUE(bundle.accept(std::move(completion)));
            });
        ASSERT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Ready);
        const auto *pcm = bundle.pcmResource();
        ASSERT_NE(pcm, nullptr);
        EXPECT_EQ(pcm->initialWindowFrames(), window);
        EXPECT_TRUE(pcm->initialWindowResident());
        for (std::uint32_t page = 0; page <= (frames - 1) / pageFrames; ++page)
            EXPECT_EQ(pcm->pagePool()->isResidentPage(page, kGeneration),
                      page <= (window - 1) / pageFrames);
    }
}

TEST(M5RenderPreparationTest, PrefetchClampsAndReadyRequiresEveryInitialPage) {
    dsp::test::UniqueTempDirectory cache("m5-prepare-clamped-window");
    auto id = request().identity;
    id.modulation = 0;
    constexpr std::uint32_t pageFrames = 8;
    constexpr auto slots = M5RenderPreparation::kPcmSlots;
    constexpr auto capacity = slots * pageFrames;
    for (const std::uint32_t frames : {23, 601}) {
        SCOPED_TRACE(frames);
        id.endSample = kStart + frames;
        const M5RenderWorkRequest work{.identity = id,
                                       .requestGeneration = kGeneration,
                                       .requiredStreams = M5PcmStream,
                                       .startSample = kStart,
                                       .endSample = id.endSample,
                                       .sampleRate = kRate,
                                       .sourcePcm = stereoTones({65.406})};
        const auto initialFrames = std::min<std::uint32_t>(frames, capacity);
        M5RenderBundle bundle(id, work.requiredStreams, kStart, id.endSample);
        M5RenderPreparation(
            {.cacheRoot = cache.path(), .pcmPageFrames = pageFrames, .prefetchWindowFrames = 550})
            .prepare(work, std::atomic_bool{false}, [&](M5StreamCompletion completion) {
                ASSERT_EQ(completion.status, Status::Ready);
                auto *pcm = dynamic_cast<M5PcmResource *>(completion.resource.get());
                ASSERT_NE(pcm, nullptr);
                EXPECT_EQ(pcm->initialWindowFrames(), initialFrames);
                ASSERT_TRUE(pcm->initialWindowResident());
                auto *pool = pcm->pagePool();
                if (frames < capacity) {
                    ASSERT_TRUE(pool->retirePublishedPage(2, kGeneration));
                    EXPECT_FALSE(pcm->initialWindowResident());
                    EXPECT_FALSE(bundle.accept(std::move(completion)));
                    EXPECT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Pending);
                    return;
                }
                auto *pinned = pool->acquirePublishedPage(0, kGeneration);
                ASSERT_NE(pinned, nullptr);
                // A same-sized, unaligned range touches an extra page.
                EXPECT_EQ(pcm->servicePlaybackWindow(kStart + 1, capacity),
                          M5PrefetchStatus::QueueFull);
                EXPECT_TRUE(pcm->initialWindowResident());
                EXPECT_EQ(pcm->servicePlaybackWindow(kStart + pageFrames, capacity),
                          M5PrefetchStatus::QueueFull);
                EXPECT_FALSE(pool->isResidentPage(slots, kGeneration));
                ASSERT_TRUE(pool->releaseRead(*pinned));
                EXPECT_EQ(pcm->servicePlaybackWindow(kStart + pageFrames, capacity),
                          M5PrefetchStatus::Ready);
                EXPECT_TRUE(pool->isResidentPage(1, kGeneration));
                EXPECT_TRUE(pool->isResidentPage(slots, kGeneration));
                EXPECT_FALSE(pcm->initialWindowResident());
                ASSERT_EQ(pcm->servicePlaybackWindow(kStart, capacity), M5PrefetchStatus::Ready);
                EXPECT_TRUE(bundle.accept(std::move(completion)));
                EXPECT_EQ(bundle.readiness(), M5RenderBundle::Readiness::Ready);
            });
    }
}

TEST(M5RenderPreparationTest, WorkerPublishesOwningBundleAndProcessesEveryFrame) {
    constexpr std::size_t kBlock = 1024;
    constexpr std::uint32_t kPageFrames = 509;
    dsp::test::UniqueTempDirectory cache("m5-render-preparation");
    auto work = request();
    work.vocalPcm = stereoTones({226.0, 452.0});
    work.keysPcm = stereoTones({261.626, 329.628, 391.995});
    work.sourcePcm = stereoTones({65.406, 130.812});
    work.tempoBpm = 90.0;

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
    const auto *modulationProvider =
        bundle->timelineResource(Stream::Modulation)->modulationProvider();
    ASSERT_NE(modulationProvider, nullptr);
    ModulationFrame firstFrame{};
    ASSERT_EQ(modulationProvider->readFrameByIndex(0, firstFrame), M5ControlStatus::Valid);
    EXPECT_TRUE((firstFrame.validFlags & ModulationFrame::ValidTempo) != 0);
    EXPECT_FLOAT_EQ(firstFrame.bpm, 90.0F);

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
        EXPECT_EQ(resource->initialWindowFrames(), 10240u);
        for (std::size_t page = 0; page * kPageFrames < kFrames; ++page)
            EXPECT_EQ(resource->pagePool()->isResidentPage(page, kGeneration), page < 21);
    }
    for (const auto *resource : {modulation, harmonic}) {
        EXPECT_LT(timelineSlots, resource->store().frameCount());
        EXPECT_EQ(resource->pagePool()->size(), timelineSlots);
        EXPECT_EQ(resource->initialWindowFrames(), 10240u);
        const auto resident = resource == modulation ? 16u : 4u;
        for (std::uint64_t page = 0; page < resource->store().frameCount(); ++page)
            EXPECT_EQ(resource->pagePool()->isResidentPage(page, kGeneration), page < resident);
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

TEST(M5RenderPreparationTest, VoiceDecisionsUseReservedBundleMemoryAndPublishAtomically) {
    dsp::test::UniqueTempDirectory cache("m5-prepared-voice-decisions");
    const M5RenderPreparation::Config config{.cacheRoot = cache.path(), .timelinePageFrames = 2};
    auto requestValue = request();
    requestValue.requiredStreams = M5ModulationStream;
    requestValue.sourcePcm = stereoTones({65.406});
    auto policy = std::make_shared<VoiceProfileProjectionConfig>();
    policy->enabled = true;
    policy->revision = requestValue.identity.settingsRevision;
    policy->mode = RegisterEstimator::Mode::ManualUnspecified;
    policy->hasFalsetto = true;
    policy->falsetto.present = true;
    policy->falsetto.identity = VoiceProfileIdentity::Falsetto;
    policy->sectionCount = 1;
    policy->sections[0] = {kEnd - 203, kEnd - 101, VoiceProfileIdentity::Falsetto};
    M5RenderWorkRequest work{.identity = requestValue.identity,
                             .requestGeneration = kGeneration,
                             .requiredStreams = requestValue.requiredStreams,
                             .startSample = kStart,
                             .endSample = kEnd,
                             .sampleRate = kRate,
                             .sourcePcm = requestValue.sourcePcm};
    const auto withoutDecisions = M5RenderPreparation::reservation(config, work);
    work.voicePolicy = policy;
    std::uint64_t voiceDecisionBytes = 0;
    const auto limits = M5RenderPreparation::reservation(config, work, &voiceDecisionBytes);
    EXPECT_GT(limits.residentTimeline, withoutDecisions.residentTimeline);
    EXPECT_EQ(limits.residentTimeline - withoutDecisions.residentTimeline, voiceDecisionBytes);
    EXPECT_EQ(limits.diskCache, withoutDecisions.diskCache);
    EXPECT_EQ(limits.aggregate - withoutDecisions.aggregate,
              limits.residentTimeline - withoutDecisions.residentTimeline);
    work.budget = limits;
    --work.budget.residentTimeline;
    CompletionProbe probe;
    M5RenderPreparation(config).prepare(work, std::atomic_bool{false},
                                        [&](auto completion) { probe.record(completion); });
    ASSERT_EQ(probe.count, 1u);
    expectCompletion(probe.events.front(), work.identity, Status::ResourceLimited);
    EXPECT_EQ(probe.events.front().resource, nullptr);
    EXPECT_TRUE(std::filesystem::is_empty(cache.path()));

    requestValue.voicePolicy = policy;
    requestValue.workerTempBytes = limits.workerTemp;
    requestValue.residentTimelineBytes = limits.residentTimeline;
    requestValue.residentPcmBytes = limits.residentPcm;
    requestValue.diskCacheBytes = limits.diskCache;
    requestValue.renderFunction = M5RenderPreparation::callback(config);
    {
        M5RenderCoordinator coordinator(nullptr, 1, kGeneration);
        EXPECT_EQ(coordinator.request(requestValue), M5RenderCoordinator::RequestResult::Invalid);
        requestValue.voiceDecisionBytes = voiceDecisionBytes - 1;
        ASSERT_EQ(coordinator.request(requestValue), M5RenderCoordinator::RequestResult::Accepted);
        ASSERT_TRUE(coordinator.beginRendering(work.identity));
        ASSERT_EQ(advanceThroughStop(coordinator, 1), 2u);
        EXPECT_EQ(coordinator.state(), State::ResourceLimited);
        EXPECT_EQ(coordinator.residentTimelineBytes(), 0u);
    }
    EXPECT_TRUE(std::filesystem::is_empty(cache.path()));

    requestValue.voiceDecisionBytes = voiceDecisionBytes;
    M5RenderCoordinator coordinator(nullptr, 2, kGeneration);
    ASSERT_EQ(coordinator.request(requestValue), M5RenderCoordinator::RequestResult::Accepted);
    ASSERT_TRUE(coordinator.beginRendering(work.identity));
    ASSERT_EQ(advanceThroughStop(coordinator, 1), 2u);
    ASSERT_EQ(coordinator.state(), State::Ready);
    EXPECT_EQ(coordinator.workerTempBytes(), 0u);
    EXPECT_EQ(coordinator.residentTimelineBytes(), limits.residentTimeline);
    ASSERT_TRUE(coordinator.activateAtStoppedBoundary(work.identity));
    const auto *modulation = coordinator.activeResources()->timelineResource(Stream::Modulation);
    ASSERT_NE(modulation, nullptr);
    const auto *decisions = modulation->voiceDecisions();
    ASSERT_NE(decisions, nullptr);
    EXPECT_LE(decisions->storageBytes(),
              limits.residentTimeline - withoutDecisions.residentTimeline);
    EXPECT_TRUE(decisions->at(kEnd - 203).profileApplied);
    EXPECT_EQ(decisions->at(kEnd - 203).effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_FALSE(decisions->at(kEnd - 204).profileApplied);
    EXPECT_FALSE(decisions->at(kEnd - 101).profileApplied);

    auto pin = coordinator.activeResources()->sharedVoiceDecisions();
    ASSERT_EQ(pin.get(), decisions);
    ASSERT_TRUE(coordinator.deactivateAtStoppedBoundary());
    EXPECT_EQ(coordinator.residentBundleCount(), 0u);
    EXPECT_EQ(coordinator.residentPcmBytes(), 0u);
    EXPECT_EQ(coordinator.residentTimelineBytes(), voiceDecisionBytes);
    EXPECT_TRUE(pin->at(kEnd - 203).profileApplied);
    pin.reset();
    EXPECT_EQ(coordinator.residentTimelineBytes(), 0u);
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
