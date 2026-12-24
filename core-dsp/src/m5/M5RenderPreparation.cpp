#include "dsp/m5/M5RenderPreparation.h"
#include "M5PreparationMemoryScope.h"
#include "dsp/TempoGrid.h"
#include "dsp/m5/HarmonicContextAnalyzer.h"
#include "dsp/m5/M5FeatureExtractor.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <new>
#include <type_traits>
#include <unistd.h>

namespace dsp::m5 {
namespace {

using Status = M5CompletionStatus;
using Stream = M5RenderStream;
constexpr std::uint32_t kAllStreams =
    M5PcmStream | M5ModulationStream | M5HarmonicStream | M5KeysWetStream;
constexpr std::uint64_t kStereoBytes = 2 * sizeof(float);
constexpr auto kFixedWorkspace = M5RenderPreparation::kWorkerWorkspaceBytes;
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
    std::uint64_t voiceDecisionBytes = 0;
};

std::uint64_t poolBytes(std::size_t slots, std::uint32_t pageFrames,
                        std::uint64_t frameBytes) noexcept {
    return sizeof(M5PagePool) + M5Prefetch::allocationBytes(1) +
           slots * (pageFrames * frameBytes + sizeof(M5PagePool::Slot) + sizeof(void *));
}

bool describeStreams(const M5RenderWorkRequest &work, Layout &layout) noexcept {
    const auto &id = work.identity;
    const auto streams = work.requiredStreams;
    const auto frames = static_cast<std::uint64_t>(id.endSample - id.startSample);
    const bool pcm = (streams & M5PcmStream) != 0;
    const bool wet = (streams & M5KeysWetStream) != 0;
    const bool modulation =
        (streams & M5ModulationStream) != 0 || (id.modulation != 0 && (pcm || wet));
    const bool harmonic = (streams & M5HarmonicStream) != 0 || (id.harmonic != 0 && wet);
    if ((modulation && (id.modulation == 0 || frames < kModulationWindow)) ||
        (harmonic && (id.harmonic == 0 || frames <= kHarmonicWindow)) ||
        (wet && id.settingsRevision == 0))
        return false;
    layout = {pcm,
              modulation,
              harmonic,
              wet,
              frames,
              modulation ? 1 + (frames - kModulationWindow) / kHop : 0,
              harmonic ? 1 + (frames - kHarmonicWindow - 1) / kHop : 0};
    return true;
}

template <class Frame> std::uint64_t timelineDiskBytes(std::uint64_t frames) noexcept {
    return frames * sizeof(Frame) + 64;
}

bool validateRequest(const M5RenderWorkRequest &work, std::uint64_t residentGeneration,
                     Layout &layout) noexcept {
    const auto &id = work.identity;
    const auto streams = work.requiredStreams;
    if (!id.valid() || work.requestGeneration == 0 || id.startSample != work.startSample ||
        id.endSample != work.endSample || id.sampleRate != work.sampleRate ||
        id.endSample <= id.startSample || id.endSample > KeysTailControl::kMaxProjectSample ||
        work.sampleRate != M5RenderPreparation::kSampleRate || !work.sourcePcm || streams == 0 ||
        (streams & ~kAllStreams) != 0)
        return false;

    const auto validSource = [&](const auto &pcm) {
        return !pcm || (pcm->covers(id.startSample, id.endSample, id.sampleRate) &&
                        pcm->matchesRequest(work, residentGeneration));
    };
    if (const auto &policy = work.voicePolicy;
        policy &&
        ((streams & M5ModulationStream) == 0 || !policy->enabled || id.settingsRevision == 0 ||
         policy->revision != id.settingsRevision || policy->sampleRate != id.sampleRate ||
         policy->sectionCount > policy->sections.size()))
        return false;
    return describeStreams(work, layout) && (!work.tuneKeys || work.keysPcm) &&
           validSource(work.sourcePcm) && validSource(work.vocalPcm) && validSource(work.keysPcm) &&
           validSource(work.keysSendPcm);
}

M5RenderBudget storage(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                       Layout &layout) noexcept {
    // Memory is bounded by the fixed renderer workspaces and page capacities.
    // The optional decision trace also grows with the covered range.
    const auto pcmPoolBytes =
        poolBytes(M5RenderPreparation::kPcmSlots, config.pcmPageFrames, kStereoBytes);
    if (layout.pcm)
        layout.pcmBytes = pcmPoolBytes;
    if (layout.wet)
        layout.wetBytes = pcmPoolBytes;
    if ((work.requiredStreams & M5ModulationStream) != 0)
        layout.modulationBytes = poolBytes(M5RenderPreparation::kTimelineSlots,
                                           config.timelinePageFrames, sizeof(ModulationFrame)) +
                                 sizeof(M5ResidentModulationProvider);
    if ((work.requiredStreams & M5HarmonicStream) != 0)
        layout.harmonicBytes = poolBytes(M5RenderPreparation::kTimelineSlots,
                                         config.timelinePageFrames, sizeof(HarmonicContextFrame)) +
                               sizeof(M5ResidentHarmonicProvider);
    if (work.voicePolicy) {
        // One initial span plus each causal frame and each section edge.
        // Every span can include at most one additional dwell transition.
        const auto spans = 1 + layout.modulationFrames + 2 * work.voicePolicy->sectionCount;
        layout.voiceDecisionBytes = 2 * spans * sizeof(VoiceProfileObservation);
        layout.modulationBytes += layout.voiceDecisionBytes;
    }
    const auto sourceBytes = layout.frames * kStereoBytes;
    const auto residentPcm = layout.pcmBytes + layout.wetBytes;
    const auto residentTimeline = layout.modulationBytes + layout.harmonicBytes;
    // Include a conservative header allowance for each backing store.
    const auto disk =
        ((layout.pcm && !work.backings.bass) + (layout.wet && !work.backings.keysWet)) *
            (sourceBytes + 192) +
        (layout.modulation && !work.backings.modulation
             ? timelineDiskBytes<ModulationFrame>(layout.modulationFrames)
             : 0) +
        (layout.harmonic && !work.backings.harmonic
             ? timelineDiskBytes<HarmonicContextFrame>(layout.harmonicFrames)
             : 0);
    return {kFixedWorkspace, residentPcm, residentTimeline,
            kFixedWorkspace + residentPcm + residentTimeline, disk};
}

bool validLayout(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                 Layout &layout) noexcept {
    return config.pcmPageFrames != 0 &&
           config.pcmPageFrames <= M5RenderPreparation::kMaxPcmPageFrames &&
           config.timelinePageFrames != 0 &&
           config.timelinePageFrames <= M5TimelineStore::kPageFrames && config.partition != 0 &&
           config.partition <= M5RenderSession::kMaxPartition && config.prefetchWindowFrames != 0 &&
           validateRequest(work, config.residentGeneration, layout);
}

Status preflight(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                 Layout &layout) noexcept {
    if (config.cacheRoot.empty() || !validLayout(config, work, layout))
        return Status::Failed;
    const auto bytes = storage(config, work, layout);
    const auto &limit = config.budget;
    const auto &reserved = work.budget;
    if (work.voicePolicy &&
        (!work.voiceDecisionReservation || !work.memoryReservation ||
         work.voiceDecisionReservation == work.memoryReservation ||
         work.voiceDecisionReservation->reservedTimelineBytes() < layout.voiceDecisionBytes ||
         work.memoryReservation->reservedTimelineBytes() <
             bytes.residentTimeline - layout.voiceDecisionBytes))
        return Status::ResourceLimited;
    if (bytes.workerTemp >
            std::min({limit.workerTemp, reserved.workerTemp, M5RenderBudget::kWorkerTemp}) ||
        bytes.residentPcm >
            std::min({limit.residentPcm, reserved.residentPcm, M5RenderBudget::kResidentPcm}) ||
        bytes.residentTimeline > std::min({limit.residentTimeline, reserved.residentTimeline,
                                           M5RenderBudget::kResidentTimeline}) ||
        bytes.aggregate >
            std::min({limit.aggregate, reserved.aggregate, M5RenderBudget::kAggregate}) ||
        bytes.diskCache >
            std::min({limit.diskCache, reserved.diskCache, M5RenderBudget::kDiskCache}))
        return Status::ResourceLimited;
    return Status::Ready;
}

std::shared_ptr<M5CacheDirectory> makeDirectory(const std::filesystem::path &root,
                                                const M5RenderWorkRequest &work) {
    const auto &id = work.identity;
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error)
        return {};
    static std::atomic_uint64_t serial{0};
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto name = std::to_string(id.project) + "." + std::to_string(id.request) + ".prep." +
                      std::to_string(::getpid()) + "." + std::to_string(nonce) + "." +
                      std::to_string(serial.fetch_add(1, std::memory_order_relaxed));
    const auto allocator = work.memoryReservation ? work.memoryReservation->metadataAllocator()
                                                  : M5MetadataAllocator<char>{};
    const auto path = root / name;
    auto directory =
        std::allocate_shared<M5CacheDirectory>(allocator, path, work.diskReservation, allocator);
    return directory->create() ? std::move(directory) : nullptr;
}

struct TimelineSink {
    M5TimelineStore &store;
    double tempoBpm = 0.0;
    std::int32_t sampleRate = 0;
    bool resourceLimited = false;

    bool hasTempo() const noexcept {
        return std::isfinite(tempoBpm) && tempoBpm >= kMinBpm && tempoBpm <= kMaxBpm;
    }

    template <typename Frame> static bool append(void *context, const Frame &frame) noexcept {
        auto &sink = *static_cast<TimelineSink *>(context);
        try {
            if constexpr (std::is_same_v<Frame, ModulationFrame>) {
                auto committed = frame;
                committed.bpm = sink.hasTempo() ? static_cast<float>(sink.tempoBpm)
                                                : static_cast<float>(kDefaultBpm);
                committed.beatPhase =
                    sink.hasTempo()
                        ? static_cast<float>(std::fmod(static_cast<double>(committed.frameIndex) *
                                                           sink.tempoBpm / (60.0 * sink.sampleRate),
                                                       1.0))
                        : 0.0F;
                if (sink.hasTempo())
                    committed.validFlags |= ModulationFrame::ValidTempo;
                else
                    committed.validFlags &= ~ModulationFrame::ValidTempo;
                return sink.store.append(committed);
            }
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
    M5_PREPARATION_MEMORY(Analysis);
    if (!modulationStore && !harmonicStore)
        return Status::Ready;
    std::optional<M5FeatureExtractor::IncrementalSession> modulation;
    std::optional<HarmonicContextAnalyzer::IncrementalSession> harmonic;
    std::optional<TimelineSink> modulationSink, harmonicSink;
    const auto &id = work.identity;
    if (modulationStore) {
        modulationSink.emplace(*modulationStore, work.tempoBpm, work.sampleRate);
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
    std::array<float, 2 * M5RenderSession::kMaxPartition> interleaved{};
    for (std::uint64_t first = 0; first < layout.frames;) {
        if (stop.requested())
            return Status::Cancelled;
        const auto count = std::min<std::uint64_t>(partition, layout.frames - first);
        const auto sample = id.startSample + static_cast<std::int64_t>(first);
        const auto mix = [&](const M5PreparationPcmSource &source, std::span<float> mono) {
            const auto stereo = std::span(interleaved).first(2 * count);
            if (!source.read(sample, stereo) ||
                !std::all_of(stereo.begin(), stereo.end(),
                             [](float x) { return std::isfinite(x); }))
                return false;
            for (std::size_t i = 0; i < mono.size(); ++i)
                mono[i] = 0.5f * stereo[2 * i] + 0.5f * stereo[2 * i + 1];
            return true;
        };
        const auto bassBlock = std::span(bass).first(count);
        const auto vocalBlock = std::span(vocal).first(count);
        const auto keysBlock = std::span(keys).first(count);
        if (!mix(*work.sourcePcm, bassBlock) ||
            (work.vocalPcm && !mix(*work.vocalPcm, vocalBlock)) ||
            (work.keysPcm && !mix(*work.keysPcm, keysBlock)))
            return Status::Failed;
        const auto lead =
            work.vocalPcm ? std::span<const float>(vocalBlock) : std::span<const float>{};
        if (modulation && !modulation->consume(sample, lead, vocalBlock, &*modulationSink,
                                               TimelineSink::append<ModulationFrame>))
            return modulationSink->resourceLimited ? Status::ResourceLimited : Status::Failed;
        const auto harmonicKeys =
            work.keysPcm ? std::span<const float>(keysBlock) : std::span<const float>(bassBlock);
        if (harmonic && !harmonic->consume(sample, harmonicKeys, bassBlock, &*harmonicSink,
                                           TimelineSink::append<HarmonicContextFrame>))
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

struct RenderInput {
    const M5PreparationPcmSource &source;
    std::unique_ptr<M5PreparationPcmReader> reader;

    bool read(std::int64_t sample, std::span<float> output) {
        return reader ? reader->read(sample, output) : source.read(sample, output);
    }
};

Status renderDry(const M5RenderPreparation::Config &config, const M5RenderWorkRequest &work,
                 M5PcmStore &store, const ModulationControlProvider *modulation,
                 const HarmonicControlProvider *harmonic, PitchRenderCancellation stop) {
    M5_PREPARATION_MEMORY(MicroTuner);
    const auto frames = work.endSample - work.startSample;
    std::array<float, 2 * M5RenderSession::kMaxPartition> interleaved{};
    const auto &target = work.tuneKeys ? work.keysPcm : work.sourcePcm;
    if (!target)
        return Status::Failed;
    RenderInput targetInput{*target, target->openRenderReader()};
    if (modulation) {
        struct Input {
            RenderInput &pcm;
            std::int64_t start;
            std::span<float> scratch;
        } input{targetInput, work.startSample, interleaved};
        RenderStereoSource source{&input, [](void *context, std::int64_t first,
                                             std::span<float> left, std::span<float> right) {
                                      auto &input = *static_cast<Input *>(context);
                                      const auto block = input.scratch.first(2 * left.size());
                                      if (!input.pcm.read(input.start + first, block))
                                          return false;
                                      for (std::size_t i = 0; i < left.size(); ++i) {
                                          left[i] = block[2 * i];
                                          right[i] = block[2 * i + 1];
                                      }
                                      return true;
                                  }};
        DrySink sink{store};
        auto tuner = config.tuner;
        tuner.sampleRate = work.sampleRate;
        if (VoiceMasterMicroTuner(tuner, harmonic, work.identity.harmonic)
                .renderContinuous(source, {&sink, DrySink::write}, frames, *modulation,
                                  work.identity.modulation, work.startSample, config.partition,
                                  stop) != PitchRenderStatus::Complete)
            return stop.requested() ? Status::Cancelled : Status::Failed;
    } else {
        for (std::int64_t first = 0; first < frames;) {
            if (stop.requested())
                return Status::Cancelled;
            const auto count = std::min<std::int64_t>(config.partition, frames - first);
            const auto block = std::span(interleaved).first(2 * count);
            if (!targetInput.read(work.startSample + first, block) ||
                !std::all_of(block.begin(), block.end(),
                             [](float x) { return std::isfinite(x); }) ||
                !store.append(block))
                return Status::Failed;
            first += count;
        }
    }
    return store.frameCount() == static_cast<std::uint64_t>(frames) && store.finalize()
               ? Status::Ready
               : Status::Failed;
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
    std::shared_ptr<M5CacheDirectory> directory;
    std::filesystem::path path;
    if (storage(config, work, layout).diskCache != 0) {
        directory = makeDirectory(config.cacheRoot, work);
        if (!directory)
            return Status::Failed;
        path = directory->path();
    }
    const auto allocator = work.memoryReservation ? work.memoryReservation->metadataAllocator()
                                                  : M5MetadataAllocator<char>{};
    auto backings = work.backings;
    const auto generation =
        config.residentGeneration != 0 ? config.residentGeneration : work.requestGeneration;
    const auto pcmPageFrames = config.pcmPageFrames;
    const auto timelinePageFrames = config.timelinePageFrames;
    auto window = std::min<std::uint64_t>(layout.frames, config.prefetchWindowFrames);
    if (layout.pcm || layout.wet)
        window = std::min<std::uint64_t>(window, M5RenderPreparation::kPcmSlots * pcmPageFrames);
    const auto timelineSpan = M5RenderPreparation::kTimelineSlots * timelinePageFrames * kHop;
    // Frame zero is effective at the first analysis window; the leading neutral
    // interval consumes no additional timeline pages.
    if (layout.modulationBytes != 0)
        window = std::min<std::uint64_t>(window, kModulationWindow + timelineSpan);
    if (layout.harmonicBytes != 0)
        window = std::min<std::uint64_t>(window, kHarmonicWindow + timelineSpan);
    const auto initialFrames = static_cast<std::uint32_t>(window);
    std::optional<M5TimelineStore> modulation, harmonic;
    if (layout.modulation && !backings.modulation)
        modulation.emplace(M5TimelineStore::create(
            path / "modulation.timeline",
            {id.modulation, work.sampleRate, kModulationWindow, kHop,
             static_cast<std::int64_t>(layout.frames), 1, timelinePageFrames},
            nullptr, allocator));
    if (layout.harmonic && !backings.harmonic)
        harmonic.emplace(M5TimelineStore::create(path / "harmonic.timeline",
                                                 {id.harmonic, work.sampleRate, kHarmonicWindow,
                                                  kHop, static_cast<std::int64_t>(layout.frames), 1,
                                                  timelinePageFrames},
                                                 nullptr, allocator));
    if ((modulation && !modulation->valid()) || (harmonic && !harmonic->valid()))
        return Status::Failed;
    if (const auto status =
            analyze(work, layout, config.partition, modulation ? &*modulation : nullptr,
                    harmonic ? &*harmonic : nullptr, stop);
        status != Status::Ready)
        return status;
    if (modulation)
        backings.modulation =
            M5BackingStore<M5TimelineStore>::pin(std::move(*modulation), directory);
    if (harmonic)
        backings.harmonic = M5BackingStore<M5TimelineStore>::pin(std::move(*harmonic), directory);

    const auto keysRevision = config.keysRevision != 0 ? config.keysRevision : id.sourceRevision;
    // These disk-backed providers are used only by the offline renderers.
    std::optional<PagedModulationProvider> pagedModulation;
    std::optional<PagedHarmonicProvider> pagedHarmonic;
    if (backings.modulation)
        pagedModulation.emplace(*backings.modulation, id.startSample);
    if (backings.harmonic)
        pagedHarmonic.emplace(*backings.harmonic, id.startSample);
    std::shared_ptr<const VoiceProfileDecisionTimeline> voiceDecisions;
    if (work.voicePolicy) {
        M5_PREPARATION_MEMORY(TimelinePool);
        auto trace = VoiceProfileDecisionTimeline::build(*work.voicePolicy, *pagedModulation, id,
                                                         layout.voiceDecisionBytes, stop.flag);
        if (!trace)
            return stop.requested() ? Status::Cancelled : Status::Failed;
        // The trace is needed by both renderers; its owner carries only its own
        // charge. The Live modulation wrapper owns the page pool and prefetch.
        struct PinnedTrace {
            std::shared_ptr<const M5MemoryReservation> reservation;
            VoiceProfileDecisionTimeline decisions;
        };
        auto pin = std::allocate_shared<PinnedTrace>(
            allocator, PinnedTrace{work.voiceDecisionReservation, std::move(*trace)});
        voiceDecisions = {pin, &pin->decisions};
    }
    if (layout.pcm && !backings.bass) {
        // The filename is a legacy cache detail. In role-enabled configurations
        // this one dry backing contains tuned Riff PCM, not Bass PCM.
        auto pcm = M5PcmStore::create(path / "bass.pcm",
                                      {id, 7, 2, pcmPageFrames, id.startSample, id.endSample},
                                      nullptr, allocator);
        if (!pcm.valid())
            return Status::Failed;
        if (const auto status =
                renderDry(config, work, pcm, pagedModulation ? &*pagedModulation : nullptr,
                          pagedHarmonic ? &*pagedHarmonic : nullptr, stop);
            status != Status::Ready)
            return status;
        backings.bass = M5BackingStore<M5PcmStore>::pin(std::move(pcm), directory);
    }
    const auto makePcmPool = [pcmPageFrames] {
        M5_PREPARATION_MEMORY(PcmPool);
        return std::make_unique<M5PagePool>(M5RenderPreparation::kPcmSlots,
                                            pcmPageFrames * kStereoBytes);
    };
    const auto makePrefetch = [](bool pcm) {
        M5_PREPARATION_MEMORY_BY_ROLE(pcm, PcmPrefetch, TimelinePrefetch);
        return std::make_unique<M5Prefetch>(1);
    };
    const bool useDuckKey =
        work.vocalPcm &&
        effectiveReverbMode(config.wet.reverb, config.wet.styleBypass) == ReverbMode::Smart &&
        config.wet.reverb.duckingEnabled;
    const RenderedWetIdentity wetIdentity{
        .keysRevision = keysRevision,
        .duckKeyRevision =
            useDuckKey ? (id.modulation != 0 ? id.modulation : id.sourceRevision) : 0,
        .modulationRevision = id.modulation,
        .harmonicRevision = id.harmonic,
        .settingsRevision = id.settingsRevision,
        .startSample = id.startSample,
        .endSample = id.endSample,
        .sampleRate = work.sampleRate};
    if (layout.wet && !backings.keysWet) {
        auto wet = M5PcmStore::create(path / "keys-wet.pcm",
                                      {id, 7, 2, pcmPageFrames, id.startSample, id.endSample},
                                      nullptr, allocator);
        if (!wet.beginAccumulation())
            return Status::Failed;
        const auto &keys = *(work.keysSendPcm ? work.keysSendPcm
                             : work.keysPcm   ? work.keysPcm
                                              : work.sourcePcm);
        struct WetIo {
            RenderInput keys;
            const M5PreparationPcmSource *vocal;
            M5PcmStore &output;
            std::array<float, 2 * M5RenderSession::kMaxPartition> scratch;
        } io{{keys, work.keysSendPcm ? keys.openRenderReader() : nullptr},
             work.vocalPcm.get(),
             wet,
             {}};
        const auto readDuckKey = +[](void *context, std::int64_t sample, std::span<float> output) {
            return static_cast<WetIo *>(context)->vocal->read(sample, output);
        };
        const auto result = [&] {
            M5_PREPARATION_MEMORY(KeysTail);
            return KeysTailRenderer::renderContinuous(
                {.identity = wetIdentity,
                 .initial = config.wet,
                 .changes = {},
                 .context = &io,
                 .readSend =
                     [](void *context, std::int64_t sample, std::span<float> output) {
                         auto &io = *static_cast<WetIo *>(context);
                         return io.keys.read(sample, output);
                     },
                 .readDuckKey = useDuckKey ? readDuckKey : nullptr,
                 .accumulate =
                     [](void *context, std::int64_t sample, std::span<const float> pcm) {
                         auto &io = *static_cast<WetIo *>(context);
                         return io.output.accumulate(sample, pcm, io.scratch);
                     },
                 .modulationProvider = pagedModulation ? &*pagedModulation : nullptr,
                 .harmonicProvider = pagedHarmonic ? &*pagedHarmonic : nullptr},
                config.partition, stop);
        }();
        if (result != RenderedWetStatus::Ready || !wet.finalize())
            return result == RenderedWetStatus::Cancelled ? Status::Cancelled : Status::Failed;
        backings.keysWet = M5BackingStore<M5PcmStore>::pin(std::move(wet), directory);
    }
    if (layout.wet)
        resources[3] = std::make_unique<M5WetResource>(
            metadata(work, Stream::KeysWet, keysRevision, layout.wetBytes), wetIdentity,
            backings.keysWet, makePcmPool(), makePrefetch(true), generation, initialFrames);
    if (layout.pcm) {
        resources[0] = std::make_unique<M5PcmResource>(
            metadata(work, Stream::Pcm, id.sourcePcm != 0 ? id.sourcePcm : id.sourceRevision,
                     layout.pcmBytes),
            backings.bass, makePcmPool(), makePrefetch(true), generation, initialFrames);
    }
    const auto ownTimeline = [&](const std::shared_ptr<const M5TimelineStore> &backing,
                                 Stream stream, std::uint64_t bytes) {
        const auto &store = *backing;
        const bool isModulation = stream == Stream::Modulation;
        const auto count = store.frameCount();
        const auto revision = store.revision();
        auto pool = [&] {
            M5_PREPARATION_MEMORY(TimelinePool);
            return std::make_unique<M5PagePool>(
                M5RenderPreparation::kTimelineSlots,
                timelinePageFrames *
                    (isModulation ? sizeof(ModulationFrame) : sizeof(HarmonicContextFrame)));
        }();
        M5ResidentTimelineReader reader(pool.get(), store.config(), count, isModulation, generation,
                                        id.startSample);
        std::unique_ptr<ModulationControlProvider> modulationProvider;
        std::unique_ptr<HarmonicControlProvider> harmonicProvider;
        {
            M5_PREPARATION_MEMORY(TimelinePool);
            if (isModulation)
                modulationProvider =
                    std::make_unique<M5ResidentModulationProvider>(reader, revision);
            else
                harmonicProvider = std::make_unique<M5ResidentHarmonicProvider>(reader, revision);
        }
        resources[static_cast<std::size_t>(stream)] = std::make_unique<M5TimelineResource>(
            metadata(work, stream, revision, bytes), backing, std::move(pool), makePrefetch(false),
            std::move(modulationProvider), std::move(harmonicProvider), generation, initialFrames,
            isModulation ? std::move(voiceDecisions) : nullptr);
    };
    if (layout.modulationBytes)
        ownTimeline(backings.modulation, Stream::Modulation, layout.modulationBytes);
    if (layout.harmonicBytes)
        ownTimeline(backings.harmonic, Stream::Harmonic, layout.harmonicBytes);
    if (layout.modulation && !layout.modulationBytes &&
        !directory->removePreparationFile(
            "modulation.timeline", timelineDiskBytes<ModulationFrame>(layout.modulationFrames)))
        return Status::Failed;
    if (layout.harmonic && !layout.harmonicBytes &&
        !directory->removePreparationFile(
            "harmonic.timeline", timelineDiskBytes<HarmonicContextFrame>(layout.harmonicFrames)))
        return Status::Failed;
    for (const auto &resource : resources) {
        if (stop.requested())
            return Status::Cancelled;
        const auto *pcmResource = dynamic_cast<const M5PcmResource *>(resource.get());
        const auto *timeline = dynamic_cast<const M5TimelineResource *>(resource.get());
        M5_PREPARATION_MEMORY_BY_ROLE(pcmResource, PcmPrefetch, TimelinePrefetch);
        if ((pcmResource && pcmResource->servicePlaybackWindow(id.startSample, initialFrames) !=
                                M5PrefetchStatus::Ready) ||
            (timeline && timeline->servicePlaybackWindow(id.startSample, initialFrames) !=
                             M5PrefetchStatus::Ready))
            return Status::Failed;
    }
    return Status::Ready;
}

} // namespace

bool M5RenderPreparation::validPcmRequest(const M5RenderWorkRequest &work,
                                          std::uint64_t residentGeneration) noexcept {
    Layout layout{};
    return validateRequest(work, residentGeneration, layout);
}

void M5RenderPreparation::prepare(const M5RenderWorkRequest &work, const std::atomic_bool &cancel,
                                  M5RenderWorker::CompletionSink sink) const noexcept {
    if (!sink)
        return;
    M5_PREPARATION_MEMORY(Metadata);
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

M5RenderBudget M5RenderPreparation::reservation(const Config &config,
                                                const M5RenderWorkRequest &work,
                                                std::uint64_t *voiceDecisionBytes) noexcept {
    Layout layout{};
    if (voiceDecisionBytes)
        *voiceDecisionBytes = 0;
    if (!validLayout(config, work, layout))
        return {};
    const auto budget = storage(config, work, layout);
    if (voiceDecisionBytes)
        *voiceDecisionBytes = layout.voiceDecisionBytes;
    return budget;
}

M5RenderWorker::RenderFunction M5RenderPreparation::callback(Config config) {
    return [preparation = M5RenderPreparation(std::move(config))](
               const M5RenderWorkRequest &work, const std::atomic_bool &cancel,
               M5RenderWorker::CompletionSink sink) {
        preparation.prepare(work, cancel, std::move(sink));
    };
}

} // namespace dsp::m5
