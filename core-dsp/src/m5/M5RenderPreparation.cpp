#include "dsp/m5/M5RenderPreparation.h"
#include "dsp/m5/HarmonicContextAnalyzer.h"
#include "dsp/m5/M5FeatureExtractor.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <new>
#include <unistd.h>

namespace dsp::m5 {
namespace {

using Status = M5CompletionStatus;
using Stream = M5RenderStream;
constexpr std::uint32_t kAllStreams =
    M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;
constexpr std::uint64_t kStereoBytes = 2 * sizeof(float);
constexpr std::uint64_t kFixedWorkspace = 4ull * 1024 * 1024;
constexpr int kModulationWindow = 2048;
constexpr int kHop = 512;
constexpr int kHarmonicWindow = HarmonicContextTimeline::kWindow;

struct Layout {
    bool pcm;
    bool modulation;
    bool harmonic;
    bool wet;
    std::uint64_t frames;
    std::uint64_t modulationFrames;
    std::uint64_t harmonicFrames;
    std::uint64_t pcmBytes = 0;
    std::uint64_t modulationBytes = 0;
    std::uint64_t harmonicBytes = 0;
    std::uint64_t wetBytes = 0;
};

std::uint64_t pages(std::uint64_t frames, std::uint32_t pageFrames) noexcept {
    return frames / pageFrames + (frames % pageFrames != 0);
}

std::uint64_t poolBytes(std::uint64_t frames, std::uint32_t pageFrames,
                        std::uint64_t frameBytes) noexcept {
    return pages(frames, pageFrames) *
           (pageFrames * frameBytes + sizeof(M5PagePool::Slot) + sizeof(void *));
}

Status preflight(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                 Layout &layout) noexcept {
    const auto &id = work.identity;
    const auto streams = work.requiredStreams;
    if (!id.valid() || work.requestGeneration == 0 || id.startSample != work.startSample ||
        id.endSample != work.endSample || id.sampleRate != work.sampleRate ||
        id.endSample <= id.startSample || id.endSample > KeysTailControl::kMaxProjectSample ||
        work.sampleRate != 48000 || !work.sourcePcm || streams == 0 ||
        (streams & ~kAllStreams) != 0 || config.cacheRoot.empty() || config.pcmPageFrames == 0 ||
        config.timelinePageFrames == 0 ||
        config.timelinePageFrames > M5TimelineStore::kPageFrames || config.partition == 0 ||
        config.partition > M5RenderSession::kMaxPartition)
        return Status::Failed;

    const auto frames = static_cast<std::uint64_t>(id.endSample - id.startSample);
    const auto hasStereoRange = [frames](const auto &pcm) { return pcm->size() == 2 * frames; };
    if (!hasStereoRange(work.sourcePcm) || (work.vocalPcm && !hasStereoRange(work.vocalPcm)) ||
        (work.keysPcm && !hasStereoRange(work.keysPcm)))
        return Status::Failed;

    const bool pcm = (streams & M5PcmStream) != 0;
    const bool wet = (streams & M5KeysWetStream) != 0;
    const bool modulation =
        (streams & M5ModulationStream) != 0 || (id.modulation != 0 && (pcm || wet));
    const bool harmonic = (streams & M5HarmonicStream) != 0 || (id.harmonic != 0 && wet);
    if ((modulation && (id.modulation == 0 || frames < kModulationWindow)) ||
        (harmonic && (id.harmonic == 0 || frames <= kHarmonicWindow)) ||
        (wet && id.settingsRevision == 0))
        return Status::Failed;
    layout = {pcm,
              modulation,
              harmonic,
              wet,
              frames,
              modulation ? 1 + (frames - kModulationWindow) / kHop : 0,
              harmonic ? 1 + (frames - kHarmonicWindow - 1) / kHop : 0};

    // The range is bounded above by INT32_MAX, pageFrames by UINT32_MAX,
    // and frame sizes are fixed. All products and sums below fit uint64_t.
    if (pcm)
        layout.pcmBytes = poolBytes(frames, config.pcmPageFrames, kStereoBytes);
    if ((streams & M5ModulationStream) != 0)
        layout.modulationBytes =
            poolBytes(layout.modulationFrames, config.timelinePageFrames, sizeof(ModulationFrame));
    if ((streams & M5HarmonicStream) != 0)
        layout.harmonicBytes = poolBytes(layout.harmonicFrames, config.timelinePageFrames,
                                         sizeof(HarmonicContextFrame));
    const auto sourceBytes = frames * kStereoBytes;
    layout.wetBytes = wet ? sourceBytes : 0;
    const bool wetMayShift = wet && modulation && config.wet.tailEnabled &&
                             !config.wet.styleBypass && config.wet.tail.followAmount01 != 0 &&
                             config.wet.tail.maxShiftCents != 0;
    const auto wetScratch = wetMayShift ? 4 * frames * sizeof(float) : 0;
    const auto sourceCount =
        1 + (work.vocalPcm && work.vocalPcm != work.sourcePcm) +
        (work.keysPcm && work.keysPcm != work.sourcePcm && work.keysPcm != work.vocalPcm);
    const auto worker = sourceCount * sourceBytes + kFixedWorkspace + wetScratch;
    const auto residentPcm = layout.pcmBytes + layout.wetBytes;
    const auto residentTimeline = layout.modulationBytes + layout.harmonicBytes;
    // Include a conservative header allowance for each backing store.
    const auto disk = (pcm ? sourceBytes + 192 : 0) +
                      (modulation ? layout.modulationFrames * sizeof(ModulationFrame) + 64 : 0) +
                      (harmonic ? layout.harmonicFrames * sizeof(HarmonicContextFrame) + 64 : 0);
    const auto &limit = config.budget;
    const auto &reserved = work.budget;
    if (worker > std::min({limit.workerTemp, reserved.workerTemp, M5RenderBudget::kWorkerTemp}) ||
        residentPcm >
            std::min({limit.residentPcm, reserved.residentPcm, M5RenderBudget::kResidentPcm}) ||
        residentTimeline > std::min({limit.residentTimeline, reserved.residentTimeline,
                                     M5RenderBudget::kResidentTimeline}) ||
        worker + residentPcm + residentTimeline >
            std::min({limit.aggregate, reserved.aggregate, M5RenderBudget::kAggregate}) ||
        disk > std::min({limit.diskCache, reserved.diskCache, M5RenderBudget::kDiskCache}) ||
        layout.wetBytes > RenderedWetTimeline::kMaxPcmBytes ||
        (wet &&
         kFixedWorkspace + wetScratch + layout.wetBytes > KeysTailRenderer::kMaxWorkingBytes))
        return Status::ResourceLimited;
    return Status::Ready;
}

std::shared_ptr<M5CacheDirectory> makeDirectory(const std::filesystem::path &root,
                                                const M5RenderIdentity &id) {
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error)
        return {};
    static std::atomic_uint64_t serial{0};
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto name = std::to_string(id.project) + "." + std::to_string(id.request) + ".prep." +
                      std::to_string(::getpid()) + "." + std::to_string(nonce) + "." +
                      std::to_string(serial.fetch_add(1, std::memory_order_relaxed));
    const auto path = root / name;
    if (!std::filesystem::create_directory(path, error))
        return {};
    try {
        return std::make_shared<M5CacheDirectory>(path);
    } catch (...) {
        std::filesystem::remove_all(path, error);
        throw;
    }
}

struct TimelineSink {
    M5TimelineStore &store;
    bool resourceLimited = false;

    template <typename Frame> static bool append(void *context, const Frame &frame) noexcept {
        auto &sink = *static_cast<TimelineSink *>(context);
        try {
            return sink.store.append(frame);
        } catch (const std::bad_alloc &) {
            sink.resourceLimited = true;
        } catch (...) {
        }
        return false;
    }
};

Status analyze(const M5RenderWorkRequest &work, const Layout &layout, std::size_t partition,
               M5TimelineStore *modulationStore, M5TimelineStore *harmonicStore,
               PitchRenderCancellation stop) {
    std::optional<M5FeatureExtractor::IncrementalSession> modulation;
    std::optional<HarmonicContextAnalyzer::IncrementalSession> harmonic;
    std::optional<TimelineSink> modulationSink, harmonicSink;
    const auto &id = work.identity;
    if (modulationStore) {
        modulationSink.emplace(*modulationStore);
        modulation.emplace(M5FeatureExtractor{});
        if (!modulation->prepare(id.modulation, id.startSample, layout.frames))
            return Status::Failed;
    }
    if (harmonicStore) {
        harmonicSink.emplace(*harmonicStore);
        harmonic.emplace(HarmonicContextAnalyzer::Config{.sourceStart = id.startSample,
                                                         .revision = id.harmonic});
        if (!harmonic->prepare(layout.frames))
            return Status::Failed;
    }

    std::array<float, M5RenderSession::kMaxPartition> bass{}, vocal{}, keys{};
    const auto mix = [](std::span<const float> stereo, std::span<float> mono) {
        if (!std::all_of(stereo.begin(), stereo.end(), [](float x) { return std::isfinite(x); }))
            return false;
        for (std::size_t i = 0; i < mono.size(); ++i)
            mono[i] = 0.5f * stereo[2 * i] + 0.5f * stereo[2 * i + 1];
        return true;
    };
    for (std::uint64_t first = 0; first < layout.frames;) {
        if (stop.requested())
            return Status::Cancelled;
        const auto count = std::min<std::uint64_t>(partition, layout.frames - first);
        const auto sample = id.startSample + static_cast<std::int64_t>(first);
        const auto block = [first, count](const auto &pcm) {
            return std::span(*pcm).subspan(2 * first, 2 * count);
        };
        const auto bassBlock = std::span(bass).first(count);
        const auto vocalBlock = std::span(vocal).first(count);
        const auto keysBlock = std::span(keys).first(count);
        if (!mix(block(work.sourcePcm), bassBlock) ||
            (work.vocalPcm && !mix(block(work.vocalPcm), vocalBlock)) ||
            (work.keysPcm && !mix(block(work.keysPcm), keysBlock)))
            return Status::Failed;
        const auto lead = work.vocalPcm ? vocalBlock : bassBlock;
        if (modulation && !modulation->consume(sample, lead, lead, &*modulationSink,
                                               TimelineSink::append<ModulationFrame>))
            return modulationSink->resourceLimited ? Status::ResourceLimited : Status::Failed;
        if (harmonic &&
            !harmonic->consume(sample, work.keysPcm ? keysBlock : bassBlock, bassBlock,
                               &*harmonicSink, TimelineSink::append<HarmonicContextFrame>))
            return harmonicSink->resourceLimited ? Status::ResourceLimited : Status::Failed;
        first += count;
    }
    if (modulation &&
        (!modulation->finish(&*modulationSink, TimelineSink::append<ModulationFrame>) ||
         modulationStore->frameCount() != layout.modulationFrames || !modulationStore->finalize()))
        return modulationSink->resourceLimited ? Status::ResourceLimited : Status::Failed;
    if (harmonic &&
        (!harmonic->finish(&*harmonicSink, TimelineSink::append<HarmonicContextFrame>) ||
         harmonicStore->frameCount() != layout.harmonicFrames || !harmonicStore->finalize()))
        return harmonicSink->resourceLimited ? Status::ResourceLimited : Status::Failed;
    return Status::Ready;
}

struct DrySink {
    M5PcmStore &store;
    std::array<float, 2 * M5RenderSession::kMaxPartition> interleaved{};

    static bool write(void *context, std::int64_t, std::span<const float> left,
                      std::span<const float> right) {
        auto &sink = *static_cast<DrySink *>(context);
        for (std::size_t i = 0; i < left.size(); ++i) {
            sink.interleaved[2 * i] = left[i];
            sink.interleaved[2 * i + 1] = right[i];
        }
        return sink.store.append(std::span(sink.interleaved).first(2 * left.size()));
    }
};

Status renderDry(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                 M5PcmStore &store, const ModulationControlProvider *modulation,
                 PitchRenderCancellation stop) {
    const auto frames = work.endSample - work.startSample;
    if (modulation) {
        auto pcm = std::span(*work.sourcePcm);
        RenderStereoSource source{
            &pcm,
            [](void *context, std::int64_t first, std::span<float> left, std::span<float> right) {
                const auto samples = *static_cast<std::span<const float> *>(context);
                const auto block = samples.subspan(2 * first, 2 * left.size());
                for (std::size_t i = 0; i < left.size(); ++i) {
                    left[i] = block[2 * i];
                    right[i] = block[2 * i + 1];
                }
                return true;
            }};
        DrySink sink{store};
        auto tuner = config.tuner;
        tuner.sampleRate = work.sampleRate;
        if (VoiceMasterMicroTuner(tuner).renderContinuous(
                source, {&sink, DrySink::write}, frames, *modulation, work.identity.modulation,
                work.startSample, config.partition, stop) != PitchRenderStatus::Complete)
            return stop.requested() ? Status::Cancelled : Status::Failed;
    } else {
        const auto pcm = std::span(*work.sourcePcm);
        for (std::size_t first = 0; first < pcm.size();) {
            if (stop.requested())
                return Status::Cancelled;
            const auto count = std::min(2 * config.partition, pcm.size() - first);
            if (!store.append(pcm.subspan(first, count)))
                return Status::Failed;
            first += count;
        }
    }
    return store.frameCount() == static_cast<std::uint64_t>(frames) && store.finalize()
               ? Status::Ready
               : Status::Failed;
}

template <typename Service>
bool publish(M5Prefetch &prefetch, std::uint64_t frames, std::uint32_t pageFrames,
             std::int64_t start, PitchRenderCancellation stop, Service service) {
    for (std::uint64_t page = 0, first = 0; first < frames; ++page, first += pageFrames) {
        const auto count = std::min<std::uint64_t>(pageFrames, frames - first);
        if (stop.requested() ||
            !prefetch.requestPage(page, start + static_cast<std::int64_t>(first), count) ||
            service() != M5PrefetchStatus::Ready)
            return false;
    }
    return true;
}

using Resources = std::array<std::unique_ptr<M5FinalizedResource>, 4>;

M5FinalizedResource::Metadata metadata(const M5RenderWorkRequest &work, Stream stream,
                                       std::uint64_t dependency, std::uint64_t bytes) noexcept {
    return {stream, dependency, work.sampleRate, work.startSample, work.endSample, bytes};
}

Status buildResources(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                      PitchRenderCancellation stop, Resources &resources) {
    Layout layout{};
    if (const auto status = preflight(config, work, layout); status != Status::Ready)
        return status;
    const auto &id = work.identity;
    const auto directory = makeDirectory(config.cacheRoot, id);
    if (!directory)
        return Status::Failed;
    const auto generation =
        config.residentGeneration != 0 ? config.residentGeneration : work.requestGeneration;
    std::optional<M5TimelineStore> modulation, harmonic;
    const auto timelinePageFrames = config.timelinePageFrames;
    if (layout.modulation)
        modulation.emplace(M5TimelineStore::create(
            directory->path() / "modulation.timeline",
            {id.modulation, work.sampleRate, kModulationWindow, kHop,
             static_cast<std::int64_t>(layout.frames), 1, timelinePageFrames}));
    if (layout.harmonic)
        harmonic.emplace(M5TimelineStore::create(directory->path() / "harmonic.timeline",
                                                 {id.harmonic, work.sampleRate, kHarmonicWindow,
                                                  kHop, static_cast<std::int64_t>(layout.frames), 1,
                                                  timelinePageFrames}));
    if ((modulation && !modulation->valid()) || (harmonic && !harmonic->valid()))
        return Status::Failed;
    if (const auto status =
            analyze(work, layout, config.partition, modulation ? &*modulation : nullptr,
                    harmonic ? &*harmonic : nullptr, stop);
        status != Status::Ready)
        return status;

    std::optional<M5PcmStore> pcm;
    const auto pcmPageFrames = config.pcmPageFrames;
    const auto keysRevision = config.keysRevision != 0 ? config.keysRevision : id.sourceRevision;
    // These disk-backed providers are used only by the offline renderers.
    std::optional<PagedModulationProvider> pagedModulation;
    std::optional<PagedHarmonicProvider> pagedHarmonic;
    if (modulation)
        pagedModulation.emplace(*modulation, id.startSample);
    if (harmonic)
        pagedHarmonic.emplace(*harmonic, id.startSample);
    if (layout.pcm) {
        pcm.emplace(M5PcmStore::create(directory->path() / "bass.pcm",
                                       {id, 7, 2, pcmPageFrames, id.startSample, id.endSample}));
        if (!pcm->valid())
            return Status::Failed;
        if (const auto status =
                renderDry(config, work, *pcm, pagedModulation ? &*pagedModulation : nullptr, stop);
            status != Status::Ready)
            return status;
    }
    if (layout.wet) {
        auto wet = KeysTailRenderer::render(
            {.identity = {.keysRevision = keysRevision,
                          .modulationRevision = id.modulation,
                          .harmonicRevision = id.harmonic,
                          .settingsRevision = id.settingsRevision,
                          .startSample = id.startSample,
                          .endSample = id.endSample,
                          .sampleRate = work.sampleRate},
             .keysSend = *(work.keysPcm ? work.keysPcm : work.sourcePcm),
             .duckKey = {},
             .initial = config.wet,
             .changes = {},
             .modulationProvider = pagedModulation ? &*pagedModulation : nullptr,
             .harmonicProvider = pagedHarmonic ? &*pagedHarmonic : nullptr},
            stop);
        if (wet.status != RenderedWetStatus::Ready || !wet.timeline)
            return wet.status == RenderedWetStatus::Cancelled ? Status::Cancelled : Status::Failed;
        resources[3] = std::make_unique<M5WetResource>(
            metadata(work, Stream::KeysWet, keysRevision, layout.wetBytes), std::move(wet.timeline),
            directory);
    }
    if (pcm) {
        auto pool = std::make_unique<M5PagePool>(pages(layout.frames, pcmPageFrames),
                                                 pcmPageFrames * kStereoBytes);
        auto prefetch = std::make_unique<M5Prefetch>(1);
        if (!publish(*prefetch, layout.frames, pcmPageFrames, id.startSample, stop,
                     [&] { return prefetch->service(*pcm, *pool, id, generation); }))
            return Status::Failed;
        resources[0] = std::make_unique<M5PcmResource>(
            metadata(work, Stream::Pcm, id.sourcePcm != 0 ? id.sourcePcm : id.sourceRevision,
                     layout.pcmBytes),
            std::move(*pcm), std::move(pool), std::move(prefetch), directory, generation);
    }
    const auto publishTimeline = [&](M5TimelineStore &store, Stream stream, std::uint64_t bytes) {
        const bool isModulation = stream == Stream::Modulation;
        const auto count = store.frameCount();
        const auto revision = store.revision();
        auto pool = std::make_unique<M5PagePool>(
            pages(count, timelinePageFrames),
            timelinePageFrames *
                (isModulation ? sizeof(ModulationFrame) : sizeof(HarmonicContextFrame)));
        auto prefetch = std::make_unique<M5Prefetch>(1);
        if (!publish(*prefetch, count, timelinePageFrames, 0, stop, [&] {
                return prefetch->service(store, *pool, revision, isModulation, generation);
            }))
            return false;
        M5ResidentTimelineReader reader(pool.get(), store.config(), count, isModulation, generation,
                                        id.startSample);
        std::unique_ptr<ModulationControlProvider> modulationProvider;
        std::unique_ptr<HarmonicControlProvider> harmonicProvider;
        if (isModulation)
            modulationProvider = std::make_unique<M5ResidentModulationProvider>(reader, revision);
        else
            harmonicProvider = std::make_unique<M5ResidentHarmonicProvider>(reader, revision);
        resources[static_cast<std::size_t>(stream)] = std::make_unique<M5TimelineResource>(
            metadata(work, stream, revision, bytes), std::move(store), std::move(pool),
            std::move(prefetch), directory, std::move(modulationProvider),
            std::move(harmonicProvider), generation);
        return true;
    };
    if ((layout.modulationBytes &&
         !publishTimeline(*modulation, Stream::Modulation, layout.modulationBytes)) ||
        (layout.harmonicBytes &&
         !publishTimeline(*harmonic, Stream::Harmonic, layout.harmonicBytes)))
        return Status::Failed;
    return Status::Ready;
}

} // namespace

void M5RenderPreparation::prepare(const M5RenderWorkRequest &work, const std::atomic_bool &cancel,
                                  M5RenderWorker::CompletionSink sink) const noexcept {
    if (!sink)
        return;
    const PitchRenderCancellation stop{&cancel};
    Resources resources{};
    auto status = Status::Cancelled;
    if (!stop.requested()) {
        try {
            status = buildResources(config_, work, stop, resources);
        } catch (const std::bad_alloc &) {
            status = Status::ResourceLimited;
        } catch (...) {
            status = Status::Failed;
        }
    }
    if (stop.requested())
        status = Status::Cancelled;
    try {
        if (status != Status::Ready) {
            resources = {};
            sink({work.identity, work.requestGeneration, Stream::Pcm, 0, work.sampleRate,
                  work.startSample, work.endSample, status, nullptr});
            return;
        }
        for (auto &resource : resources) {
            if (!resource)
                continue;
            const auto info = resource->metadata();
            sink({work.identity, work.requestGeneration, info.stream, info.dependencyIdentity,
                  info.sampleRate, info.startSample, info.endSample, Status::Ready,
                  std::move(resource)});
        }
    } catch (...) {
        // An external sink may throw. Do not publish a second terminal result.
    }
}

M5RenderWorker::RenderFunction M5RenderPreparation::callback(Config config) {
    return [preparation = M5RenderPreparation(std::move(config))](
               const M5RenderWorkRequest &work, const std::atomic_bool &cancel,
               M5RenderWorker::CompletionSink sink) {
        preparation.prepare(work, cancel, std::move(sink));
    };
}

} // namespace dsp::m5
