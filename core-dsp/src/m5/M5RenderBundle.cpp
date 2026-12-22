#include "dsp/m5/M5RenderBundle.h"

#include <algorithm>
#include <filesystem>

namespace dsp::m5 {

namespace {
bool coversWindow(std::int64_t start, std::int64_t end, std::int64_t sample,
                  std::uint32_t frames) noexcept {
    return sample >= start && sample < end && frames != 0 && frames <= end - sample;
}

bool initialPagesResident(const M5PagePool &pool, std::uint64_t generation,
                          std::uint64_t lastPage) noexcept {
    if (generation == 0 || lastPage >= pool.size())
        return false;
    for (std::uint64_t page = 0; page <= lastPage; ++page) {
        if (!pool.isResidentPage(page, generation))
            return false;
    }
    return true;
}
} // namespace

bool M5CacheDirectory::create() {
    std::error_code error;
    if (!created_)
        created_ = std::filesystem::create_directory(path_.c_str(), error);
    return created_;
}

bool M5CacheDirectory::removePreparationFile(const std::filesystem::path &name,
                                             std::uint64_t reservedBytes) {
    std::error_code error;
    if (!std::filesystem::remove(path() / name, error))
        return false;
    if (diskReservation_)
        diskReservation_->releaseRemovedBytes(reservedBytes);
    return true;
}

M5CacheDirectory::~M5CacheDirectory() {
    if (!created_)
        return;
    std::error_code error;
    try {
        std::filesystem::remove_all(path_.c_str(), error);
        if (!error)
            return;
    } catch (...) {
        // Preserve the allocated cleanup path even if path conversion fails.
    }
    if (diskReservation_)
        diskReservation_->deferCleanup(std::move(path_));
}

bool M5PcmResource::initialWindowResident() const noexcept {
    const auto &config = store().config();
    return pool_ && finalized() && config.pageFrames != 0 &&
           coversWindow(config.startSample, config.endSample, config.startSample,
                        initialWindowFrames_) &&
           initialPagesResident(*pool_, generation_,
                                (initialWindowFrames_ - 1) / config.pageFrames);
}

M5PrefetchStatus M5PcmResource::servicePlaybackWindow(std::int64_t startSample,
                                                      std::uint32_t frames) const noexcept {
    if (!pool_ || !prefetch_)
        return M5PrefetchStatus::Missing;
    return prefetch_->serviceWindow(store(), *pool_, generation_, startSample, frames);
}

std::uint64_t M5TimelineResource::frameAt(std::int64_t sample) const noexcept {
    const auto &config = store().config();
    const auto localSample = sample - metadata().startSample;
    const auto index = std::max<std::int64_t>(0, localSample - config.windowSize) / config.hopSize;
    return std::min<std::uint64_t>(index, store().frameCount() - 1);
}

bool M5TimelineResource::initialWindowResident() const noexcept {
    const auto start = metadata().startSample;
    const auto pageFrames = store().config().pageFrames;
    return pool_ && finalized() && store().frameCount() != 0 && pageFrames != 0 &&
           coversWindow(start, metadata().endSample, start, initialWindowFrames_) &&
           initialPagesResident(*pool_, generation_,
                                frameAt(start + initialWindowFrames_ - 1) / pageFrames);
}

M5PrefetchStatus M5TimelineResource::servicePlaybackWindow(std::int64_t startSample,
                                                           std::uint32_t frames) const noexcept {
    if (!pool_ || !prefetch_ || !finalized() || store().frameCount() == 0 ||
        !coversWindow(metadata().startSample, metadata().endSample, startSample, frames))
        return M5PrefetchStatus::Missing;
    return prefetch_->serviceWindow(store(), *pool_, generation_, frameAt(startSample),
                                    frameAt(startSample + frames - 1));
}

std::uint32_t M5RenderBundle::bit(M5RenderStream stream) noexcept {
    switch (stream) {
    case M5RenderStream::Pcm:
        return M5PcmStream;
    case M5RenderStream::Modulation:
        return M5ModulationStream;
    case M5RenderStream::Harmonic:
        return M5HarmonicStream;
    case M5RenderStream::KeysWet:
        return M5KeysWetStream;
    }
    return 0;
}

bool M5RenderBundle::accept(M5StreamCompletion completion) noexcept {
    return acceptRetainingRejected(completion);
}

bool M5RenderBundle::acceptRetainingRejected(M5StreamCompletion &completion) noexcept {
    if (readiness_ != Readiness::Pending || completion.identity != identity_ ||
        completion.startSample != start_ || completion.endSample != end_ ||
        completion.sampleRate != identity_.sampleRate || completion.resource == nullptr)
        return false;
    const auto streamBit = bit(completion.stream);
    if (streamBit == 0 || (requiredStreams_ & streamBit) == 0 || (completedMask_ & streamBit) != 0)
        return false;
    if (completion.status != M5CompletionStatus::Ready || !completion.resource->finalized())
        return false;
    const auto &metadata = completion.resource->metadata();
    if (metadata.stream != completion.stream ||
        metadata.dependencyIdentity != completion.dependencyIdentity ||
        metadata.sampleRate != completion.sampleRate || metadata.startSample != start_ ||
        metadata.endSample != end_)
        return false;
    switch (completion.stream) {
    case M5RenderStream::Pcm:
        if (identity_.sourcePcm != 0 && metadata.dependencyIdentity != identity_.sourcePcm)
            return false;
        break;
    case M5RenderStream::Modulation:
        if (metadata.dependencyIdentity != identity_.modulation)
            return false;
        break;
    case M5RenderStream::Harmonic:
        if (metadata.dependencyIdentity != identity_.harmonic)
            return false;
        break;
    case M5RenderStream::KeysWet:
        if (const auto *wet = dynamic_cast<const M5WetResource *>(completion.resource.get())) {
            const auto &id = wet->identity();
            if (id.keysRevision != metadata.dependencyIdentity ||
                id.modulationRevision != identity_.modulation ||
                id.harmonicRevision != identity_.harmonic ||
                id.settingsRevision != identity_.settingsRevision || id.startSample != start_ ||
                id.endSample != end_ || id.sampleRate != identity_.sampleRate)
                return false;
        }
        break;
    }
    if (const auto *pcm = dynamic_cast<const M5PcmResource *>(completion.resource.get())) {
        const auto &config = pcm->store().config();
        if (!pcm->initialWindowResident() ||
            !matchesM5PcmBacking(config.identity, identity_,
                                 completion.stream == M5RenderStream::KeysWet) ||
            config.startSample != start_ || config.endSample != end_ || config.channels != 2 ||
            (completion.stream == M5RenderStream::KeysWet) !=
                (dynamic_cast<const M5WetResource *>(pcm) != nullptr) ||
            (completion.stream != M5RenderStream::Pcm &&
             completion.stream != M5RenderStream::KeysWet))
            return false;
    }
    if (const auto *timeline =
            dynamic_cast<const M5TimelineResource *>(completion.resource.get())) {
        const auto &config = timeline->store().config();
        const auto stream = timeline->store().isModulation() ? M5RenderStream::Modulation
                                                             : M5RenderStream::Harmonic;
        if (!timeline->initialWindowResident() || completion.stream != stream ||
            (stream == M5RenderStream::Modulation && !timeline->modulationProvider()) ||
            (stream == M5RenderStream::Harmonic && !timeline->harmonicProvider()) ||
            config.revision != metadata.dependencyIdentity ||
            config.sampleRate != identity_.sampleRate || config.sourceLength != end_ - start_)
            return false;
        if (const auto *decisions = timeline->voiceDecisions();
            decisions && (stream != M5RenderStream::Modulation || !decisions->matches(identity_)))
            return false;
    }
    const auto *resource = completion.resource.get();
    try {
        const auto allocator = resource->memoryReservation_
                                   ? resource->memoryReservation_->metadataAllocator()
                                   : M5MetadataAllocator<char>{};
        // Keep a rejected resource in the completion when allocation fails.
        auto owner = std::allocate_shared<decltype(completion.resource)>(
            allocator, std::move(completion.resource));
        resources_[resourceIndex(completion.stream)] = {std::move(owner), resource};
    } catch (const std::bad_alloc &) {
        return false;
    }
    completedMask_ |= streamBit;
    ++completedCount_;
    if ((completedMask_ & requiredStreams_) == requiredStreams_)
        readiness_ = Readiness::Ready;
    return true;
}

bool M5RenderBundle::markStreamComplete() noexcept {
    if (readiness_ != Readiness::Pending)
        return false;
    constexpr M5RenderStream streams[] = {M5RenderStream::Pcm, M5RenderStream::Modulation,
                                          M5RenderStream::Harmonic, M5RenderStream::KeysWet};
    for (const auto stream : streams) {
        const auto streamBit = bit(stream);
        if ((requiredStreams_ & streamBit) == 0 || (completedMask_ & streamBit) != 0)
            continue;
        M5FinalizedResource::Metadata metadata{};
        metadata.stream = stream;
        metadata.sampleRate = identity_.sampleRate;
        metadata.startSample = start_;
        metadata.endSample = end_;
        metadata.dependencyIdentity = 0;
        metadata.residentBytes = 1;
        const auto index = resourceIndex(stream);
        compatibilityResources_[index].emplace(metadata);
        completedMask_ |= streamBit;
        ++completedCount_;
        resources_[index].reset();
        if ((completedMask_ & requiredStreams_) == requiredStreams_)
            readiness_ = Readiness::Ready;
        return true;
    }
    return false;
}

const M5FinalizedResource *M5RenderBundle::resource(M5RenderStream stream) const noexcept {
    const auto index = resourceIndex(stream);
    if (index >= resources_.size())
        return nullptr;
    if (resources_[index] != nullptr)
        return resources_[index].get();
    return compatibilityResources_[index].has_value() ? &*compatibilityResources_[index] : nullptr;
}

std::shared_ptr<const M5FinalizedResource>
M5RenderBundle::sharedResource(M5RenderStream stream) const noexcept {
    const auto index = resourceIndex(stream);
    return index < resources_.size() ? resources_[index] : nullptr;
}

std::shared_ptr<const VoiceProfileDecisionTimeline>
M5RenderBundle::sharedVoiceDecisions() const noexcept {
    const auto owner = sharedResource(M5RenderStream::Modulation);
    const auto *timeline = dynamic_cast<const M5TimelineResource *>(owner.get());
    const auto *decisions = timeline != nullptr ? timeline->voiceDecisions() : nullptr;
    return decisions == nullptr
               ? std::shared_ptr<const VoiceProfileDecisionTimeline>{}
               : std::shared_ptr<const VoiceProfileDecisionTimeline>(owner, decisions);
}

const M5PcmResource *M5RenderBundle::pcmResource() const noexcept {
    return resource(M5RenderStream::Pcm) == nullptr
               ? nullptr
               : dynamic_cast<const M5PcmResource *>(resource(M5RenderStream::Pcm));
}

const M5TimelineResource *M5RenderBundle::timelineResource() const noexcept {
    const auto *modulation = timelineResource(M5RenderStream::Modulation);
    return modulation != nullptr ? modulation : timelineResource(M5RenderStream::Harmonic);
}

const M5TimelineResource *M5RenderBundle::timelineResource(M5RenderStream stream) const noexcept {
    if (stream != M5RenderStream::Modulation && stream != M5RenderStream::Harmonic)
        return nullptr;
    return dynamic_cast<const M5TimelineResource *>(resource(stream));
}

const M5WetResource *M5RenderBundle::wetResource() const noexcept {
    return resource(M5RenderStream::KeysWet) == nullptr
               ? nullptr
               : dynamic_cast<const M5WetResource *>(resource(M5RenderStream::KeysWet));
}

M5PrefetchStatus M5RenderBundle::servicePlaybackWindow(std::int64_t startSample,
                                                       std::uint32_t frames) const noexcept {
    if (readiness_ != Readiness::Ready || !coversWindow(start_, end_, startSample, frames))
        return M5PrefetchStatus::Missing;
    for (const auto &resource : resources_) {
        if (!resource)
            continue;
        auto status = M5PrefetchStatus::Missing;
        if (const auto *pcm = dynamic_cast<const M5PcmResource *>(resource.get()))
            status = pcm->servicePlaybackWindow(startSample, frames);
        else if (const auto *timeline = dynamic_cast<const M5TimelineResource *>(resource.get()))
            status = timeline->servicePlaybackWindow(startSample, frames);
        if (status != M5PrefetchStatus::Ready)
            return status;
    }
    return M5PrefetchStatus::Ready;
}

} // namespace dsp::m5
