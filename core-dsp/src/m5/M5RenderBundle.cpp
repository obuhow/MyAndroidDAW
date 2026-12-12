#include "dsp/m5/M5RenderBundle.h"

namespace dsp::m5 {

std::uint32_t M5RenderBundle::bit(M5RenderStream stream) noexcept {
    switch (stream) {
    case M5RenderStream::Pcm:
        return M5PcmStream;
    case M5RenderStream::Modulation:
        return M5ModulationStream;
    case M5RenderStream::Harmonic:
        return M5HarmonicStream;
    case M5RenderStream::KeysWet:
        return 1u << 3;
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
    resources_.push_back(std::move(completion.resource));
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
        std::vector<std::byte> bytes(1);
        M5StreamCompletion completion{};
        completion.identity = identity_;
        completion.stream = stream;
        completion.sampleRate = identity_.sampleRate;
        completion.startSample = start_;
        completion.endSample = end_;
        completion.status = M5CompletionStatus::Ready;
        completion.resource = std::make_unique<M5MemoryResource>(metadata, std::move(bytes));
        return accept(std::move(completion));
    }
    return false;
}

const M5FinalizedResource *M5RenderBundle::resource(M5RenderStream stream) const noexcept {
    for (const auto &resource : resources_) {
        if (resource != nullptr && resource->metadata().stream == stream)
            return resource.get();
    }
    return nullptr;
}

} // namespace dsp::m5
