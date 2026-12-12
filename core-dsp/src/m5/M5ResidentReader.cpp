#include "dsp/m5/M5ResidentReader.h"

#include <array>
#include <cstring>
#include <limits>

namespace dsp::m5 {
namespace {
template <typename Frame>
M5ReadStatus readTimelinePage(M5PagePool *pool, std::uint64_t index, std::uint64_t expectedRevision,
                              std::uint64_t revision, std::uint64_t frameCount,
                              std::uint32_t pageFrames, std::uint64_t generation, bool expectedKind,
                              Frame *out) noexcept {
    if (out == nullptr || pool == nullptr)
        return M5ReadStatus::Missing;
    if (expectedRevision == 0 || expectedRevision != revision)
        return M5ReadStatus::Stale;
    if (!expectedKind || index >= frameCount)
        return M5ReadStatus::Missing;
    const auto page = index / pageFrames;
    const auto offset = index % pageFrames;
    auto *slot = pool->acquirePublishedPage(page, generation);
    if (slot == nullptr)
        return M5ReadStatus::Missing;
    const auto byteOffset = offset * sizeof(Frame);
    if (byteOffset + sizeof(Frame) > slot->payload.size()) {
        pool->releaseRead(*slot);
        return M5ReadStatus::Invalid;
    }
    std::memcpy(out, slot->payload.data() + byteOffset, sizeof(Frame));
    const bool revisionOk = out->revision == expectedRevision;
    pool->releaseRead(*slot);
    return revisionOk ? M5ReadStatus::Ready : M5ReadStatus::Stale;
}
std::uint64_t frameForSample(std::int64_t sample, const M5TimelineStoreConfig &config,
                             std::uint64_t frameCount) noexcept {
    if (sample < config.windowSize || sample >= config.sourceLength)
        return std::numeric_limits<std::uint64_t>::max();
    const auto relative = sample - config.windowSize;
    const auto index = static_cast<std::uint64_t>(relative / config.hopSize);
    return index < frameCount ? index : std::numeric_limits<std::uint64_t>::max();
}
} // namespace

M5CacheStatus M5ResidentPcmReader::read(std::int64_t start, std::span<float> output,
                                        const M5RenderIdentity &expected) const noexcept {
    if (pool_ == nullptr || !identity_.valid() || expected != identity_ || channels_ == 0 ||
        pageFrames_ == 0 || output.empty() || output.size() % channels_ != 0)
        return expected != identity_ ? M5CacheStatus::Stale : M5CacheStatus::Invalid;
    const auto frames = output.size() / channels_;
    if (start < startSample_ || start >= endSample_ ||
        frames > static_cast<std::uint64_t>(endSample_ - start))
        return M5CacheStatus::Missing;
    const auto firstPage = static_cast<std::uint64_t>(start - startSample_) / pageFrames_;
    const auto lastPage =
        static_cast<std::uint64_t>(start - startSample_ + frames - 1) / pageFrames_;
    for (auto page = firstPage; page <= lastPage; ++page) {
        if (!pool_->isPublishedPage(page, generation_))
            return M5CacheStatus::Missing;
    }
    constexpr std::size_t kMaxPagesPerRead = 64;
    const auto pageCount = lastPage - firstPage + 1;
    if (pageCount > kMaxPagesPerRead)
        return M5CacheStatus::Invalid;
    std::array<M5PagePool::Slot *, kMaxPagesPerRead> acquired{};
    std::size_t acquiredCount = 0;
    for (auto page = firstPage; page <= lastPage; ++page) {
        auto *slot = pool_->acquirePublishedPage(page, generation_);
        if (slot == nullptr) {
            for (std::size_t i = 0; i < acquiredCount; ++i)
                pool_->releaseRead(*acquired[i]);
            return M5CacheStatus::Missing;
        }
        acquired[acquiredCount++] = slot;
    }
    // Validate the complete destination range before copying. Even an invalid
    // later payload must leave the caller's output untouched.
    std::size_t frame = 0;
    for (std::size_t pageOffset = 0; pageOffset < acquiredCount; ++pageOffset) {
        const auto absolute = static_cast<std::uint64_t>(start - startSample_) + frame;
        const auto offset = absolute % pageFrames_;
        const auto available = std::min<std::size_t>(pageFrames_ - offset, frames - frame);
        const auto bytes = static_cast<std::size_t>(offset) * channels_ * sizeof(float);
        const auto count = available * channels_ * sizeof(float);
        if (bytes > acquired[pageOffset]->payload.size() ||
            count > acquired[pageOffset]->payload.size() - bytes) {
            for (std::size_t i = 0; i < acquiredCount; ++i)
                pool_->releaseRead(*acquired[i]);
            return M5CacheStatus::Invalid;
        }
        frame += available;
    }
    frame = 0;
    for (std::size_t pageOffset = 0; pageOffset < acquiredCount; ++pageOffset) {
        const auto absolute = static_cast<std::uint64_t>(start - startSample_) + frame;
        const auto offset = absolute % pageFrames_;
        const auto available = std::min<std::size_t>(pageFrames_ - offset, frames - frame);
        const auto bytes = static_cast<std::size_t>(offset) * channels_ * sizeof(float);
        const auto count = available * channels_ * sizeof(float);
        std::memcpy(output.data() + frame * channels_, acquired[pageOffset]->payload.data() + bytes,
                    count);
        frame += available;
    }
    for (std::size_t i = 0; i < acquiredCount; ++i)
        pool_->releaseRead(*acquired[i]);
    return M5CacheStatus::Ready;
}

M5ReadStatus M5ResidentTimelineReader::read(std::uint64_t index, std::uint64_t revision,
                                            ModulationFrame *out) const noexcept {
    return readTimelinePage(pool_, index, revision, config_.revision, frameCount_,
                            config_.pageFrames, generation_, modulation_, out);
}
M5ReadStatus M5ResidentTimelineReader::read(std::uint64_t index, std::uint64_t revision,
                                            HarmonicContextFrame *out) const noexcept {
    return readTimelinePage(pool_, index, revision, config_.revision, frameCount_,
                            config_.pageFrames, generation_, !modulation_, out);
}
M5ReadStatus M5ResidentTimelineReader::readAtSample(std::int64_t sample, std::uint64_t revision,
                                                    ModulationFrame *out) const noexcept {
    if (sample < sourceStart_)
        return M5ReadStatus::Neutral;
    const auto index = frameForSample(sample - sourceStart_, config_, frameCount_);
    return index == std::numeric_limits<std::uint64_t>::max() ? M5ReadStatus::Neutral
                                                              : read(index, revision, out);
}
M5ReadStatus M5ResidentTimelineReader::readAtSample(std::int64_t sample, std::uint64_t revision,
                                                    HarmonicContextFrame *out) const noexcept {
    if (sample < sourceStart_)
        return M5ReadStatus::Neutral;
    const auto index = frameForSample(sample - sourceStart_, config_, frameCount_);
    return index == std::numeric_limits<std::uint64_t>::max() ? M5ReadStatus::Neutral
                                                              : read(index, revision, out);
}
} // namespace dsp::m5
