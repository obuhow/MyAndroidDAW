#include "dsp/m5/M5Prefetch.h"

#include <cstring>
#include <limits>
#include <span>

namespace dsp::m5 {
namespace {
template <typename Service>
M5PrefetchStatus
serviceWindowPages(M5Prefetch &prefetch, M5PagePool &pool, std::uint64_t generation,
                   std::uint64_t first, std::uint64_t last, std::uint64_t total,
                   std::uint32_t pageFrames, std::int64_t origin, Service service) noexcept {
    if (prefetch.cancelled())
        return M5PrefetchStatus::Cancelled;
    if (generation == 0)
        return M5PrefetchStatus::Stale;
    if (pageFrames == 0 || first > last || last >= total)
        return M5PrefetchStatus::Missing;
    const auto firstPage = first / pageFrames;
    const auto lastPage = last / pageFrames;
    if (lastPage - firstPage >= pool.size() || prefetch.pending())
        return M5PrefetchStatus::QueueFull;
    pool.retireOutside(firstPage, lastPage, generation);
    for (auto page = firstPage; page <= lastPage; ++page) {
        if (pool.isResidentPage(page, generation))
            continue;
        const auto offset = page * pageFrames;
        const auto count = std::min<std::uint64_t>(pageFrames, total - offset);
        if (!prefetch.requestPage(page, origin + static_cast<std::int64_t>(offset), count))
            return M5PrefetchStatus::QueueFull;
        const auto status = service();
        if (status != M5PrefetchStatus::Ready) {
            prefetch.replace();
            return status;
        }
    }
    return M5PrefetchStatus::Ready;
}
} // namespace

M5Prefetch::M5Prefetch(std::size_t capacity) : capacity_(capacity), requests_(capacity) {}
bool M5Prefetch::request(std::int64_t start, std::uint32_t frames) noexcept {
    return requestPage(0, start, frames);
}
bool M5Prefetch::requestPage(std::uint64_t pageIndex, std::int64_t start,
                             std::uint32_t frames) noexcept {
    if (cancelled_ || capacity_ == 0 || (tail_ - head_) == capacity_ || frames == 0 || start < 0 ||
        static_cast<std::uint64_t>(start) >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - frames)
        return false;
    requests_[tail_ % capacity_] = Request{pageIndex, start, frames};
    ++tail_;
    start_ = start;
    frames_ = frames;
    cancelled_ = false;
    return true;
}
M5PrefetchStatus M5Prefetch::service(const M5PcmStore &store, M5PagePool &pool,
                                     const M5RenderIdentity &identity,
                                     std::uint64_t generation) noexcept {
    if (cancelled_)
        return M5PrefetchStatus::Cancelled;
    if (head_ == tail_)
        return M5PrefetchStatus::Missing;
    const Request request = requests_[head_ % capacity_];
    auto *slot = pool.tryAcquireFill();
    if (slot == nullptr)
        return M5PrefetchStatus::QueueFull;
    if (!pool.setMetadata(*slot, request.pageIndex, generation)) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Stale;
    }
    const auto sampleCount = static_cast<std::size_t>(request.frames) * store.config().channels;
    if (sampleCount > slot->payload.size() / sizeof(float)) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Missing;
    }
    auto output = std::span<float>(reinterpret_cast<float *>(slot->payload.data()), sampleCount);
    if (store.read(request.start, output, identity) != M5CacheStatus::Ready) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Stale;
    }
    if (!pool.publish(*slot)) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Missing;
    }
    ++head_;
    return M5PrefetchStatus::Ready;
}
M5PrefetchStatus M5Prefetch::service(const M5TimelineStore &store, M5PagePool &pool,
                                     std::uint64_t revision, bool modulation,
                                     std::uint64_t generation) noexcept {
    if (cancelled_)
        return M5PrefetchStatus::Cancelled;
    if (head_ == tail_)
        return M5PrefetchStatus::Missing;
    const Request request = requests_[head_ % capacity_];
    auto *slot = pool.tryAcquireFill();
    if (slot == nullptr)
        return M5PrefetchStatus::QueueFull;
    if (!pool.setMetadata(*slot, request.pageIndex, generation)) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Stale;
    }
    const auto frameSize = modulation ? sizeof(ModulationFrame) : sizeof(HarmonicContextFrame);
    const auto frameCount = std::min<std::uint64_t>(request.frames, store.config().pageFrames);
    if (frameCount * frameSize > slot->payload.size()) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Missing;
    }
    for (std::uint64_t i = 0; i < frameCount; ++i) {
        auto *destination = slot->payload.data() + i * frameSize;
        M5ReadStatus status = M5ReadStatus::Invalid;
        if (modulation) {
            ModulationFrame frame{};
            status = store.read(request.start + i, revision, &frame);
            if (status == M5ReadStatus::Ready)
                std::memcpy(destination, &frame, frameSize);
        } else {
            HarmonicContextFrame frame{};
            status = store.read(request.start + i, revision, &frame);
            if (status == M5ReadStatus::Ready)
                std::memcpy(destination, &frame, frameSize);
        }
        if (status != M5ReadStatus::Ready) {
            pool.abortFill(*slot);
            return status == M5ReadStatus::Stale ? M5PrefetchStatus::Stale
                                                 : M5PrefetchStatus::Missing;
        }
    }
    if (!pool.publish(*slot)) {
        pool.abortFill(*slot);
        return M5PrefetchStatus::Missing;
    }
    ++head_;
    return M5PrefetchStatus::Ready;
}

M5PrefetchStatus M5Prefetch::serviceWindow(const M5PcmStore &store, M5PagePool &pool,
                                           std::uint64_t generation, std::int64_t start,
                                           std::uint32_t frames) noexcept {
    const auto &config = store.config();
    if (!store.finalized() || start < config.startSample || start >= config.endSample ||
        frames == 0 || frames > static_cast<std::uint64_t>(config.endSample - start))
        return M5PrefetchStatus::Missing;
    const auto first = static_cast<std::uint64_t>(start - config.startSample);
    return serviceWindowPages(*this, pool, generation, first, first + frames - 1,
                              store.frameCount(), config.pageFrames, config.startSample,
                              [&] { return service(store, pool, config.identity, generation); });
}

M5PrefetchStatus M5Prefetch::serviceWindow(const M5TimelineStore &store, M5PagePool &pool,
                                           std::uint64_t generation, std::uint64_t first,
                                           std::uint64_t last) noexcept {
    if (!store.finalized())
        return M5PrefetchStatus::Missing;
    return serviceWindowPages(
        *this, pool, generation, first, last, store.frameCount(), store.config().pageFrames, 0,
        [&] { return service(store, pool, store.revision(), store.isModulation(), generation); });
}
} // namespace dsp::m5
