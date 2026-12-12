#include "dsp/m5/M5RenderBundle.h"

#include <filesystem>

namespace dsp::m5 {

M5CacheDirectory::~M5CacheDirectory() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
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
    completedMask_ |= streamBit;
    ++completedCount_;
    resources_[resourceIndex(completion.stream)] = std::move(completion.resource);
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

} // namespace dsp::m5
