#include "dsp/m5/M5PagePool.h"

#include <limits>

namespace dsp::m5 {
M5PagePool::M5PagePool(std::size_t slots, std::size_t bytesPerSlot) {
    slots_.reserve(slots);
    for (std::size_t i = 0; i < slots; ++i) {
        auto slot = std::make_unique<Slot>();
        slot->payload.resize(bytesPerSlot);
        slots_.push_back(std::move(slot));
    }
}
M5PagePool::Slot *M5PagePool::tryAcquireFill() noexcept {
    for (auto &slot : slots_) {
        auto expected = M5PageState::Free;
        if (slot->state.compare_exchange_strong(expected, M5PageState::Filling,
                                                std::memory_order_acquire,
                                                std::memory_order_relaxed))
            return slot.get();
    }
    return nullptr;
}
bool M5PagePool::setMetadata(Slot &slot, std::uint64_t pageIndex,
                             std::uint64_t generation) noexcept {
    if (generation == 0 || slot.state.load(std::memory_order_relaxed) != M5PageState::Filling)
        return false;
    slot.pageIndex.store(pageIndex, std::memory_order_relaxed);
    slot.generation.store(generation, std::memory_order_relaxed);
    return true;
}
bool M5PagePool::nextGeneration(std::uint64_t current, std::uint64_t *next) noexcept {
    if (next == nullptr || current == 0 || current == std::numeric_limits<std::uint64_t>::max())
        return false;
    *next = current + 1;
    return true;
}
bool M5PagePool::publish(Slot &slot) noexcept {
    auto expected = M5PageState::Filling;
    return slot.state.compare_exchange_strong(expected, M5PageState::Published,
                                              std::memory_order_release, std::memory_order_relaxed);
}
M5PagePool::Slot *M5PagePool::acquirePublished(std::uint64_t generation) noexcept {
    for (auto &slot : slots_) {
        if (slot->generation.load(std::memory_order_acquire) == generation) {
            auto expected = M5PageState::Published;
            if (slot->state.compare_exchange_strong(expected, M5PageState::Reading,
                                                    std::memory_order_acquire,
                                                    std::memory_order_relaxed)) {
                if (slot->generation.load(std::memory_order_relaxed) == generation)
                    return slot.get();
                releaseRead(*slot);
            }
        }
    }
    return nullptr;
}
M5PagePool::Slot *M5PagePool::acquirePublishedPage(std::uint64_t pageIndex,
                                                   std::uint64_t generation) noexcept {
    for (auto &slot : slots_) {
        if (slot->generation.load(std::memory_order_acquire) == generation &&
            slot->pageIndex.load(std::memory_order_acquire) == pageIndex) {
            auto expected = M5PageState::Published;
            if (slot->state.compare_exchange_strong(expected, M5PageState::Reading,
                                                    std::memory_order_acquire,
                                                    std::memory_order_relaxed)) {
                if (slot->generation.load(std::memory_order_relaxed) == generation &&
                    slot->pageIndex.load(std::memory_order_relaxed) == pageIndex)
                    return slot.get();
                releaseRead(*slot);
            }
        }
    }
    return nullptr;
}
bool M5PagePool::isPublishedPage(std::uint64_t pageIndex, std::uint64_t generation) const noexcept {
    for (const auto &slot : slots_) {
        if (slot->generation.load(std::memory_order_acquire) == generation &&
            slot->pageIndex.load(std::memory_order_acquire) == pageIndex &&
            slot->state.load(std::memory_order_acquire) == M5PageState::Published)
            return true;
    }
    return false;
}
bool M5PagePool::isResidentPage(std::uint64_t pageIndex, std::uint64_t generation) const noexcept {
    for (const auto &slot : slots_) {
        const auto state = slot->state.load(std::memory_order_acquire);
        if ((state == M5PageState::Published || state == M5PageState::Reading) &&
            slot->generation.load(std::memory_order_relaxed) == generation &&
            slot->pageIndex.load(std::memory_order_relaxed) == pageIndex)
            return true;
    }
    return false;
}
void M5PagePool::retireOutside(std::uint64_t firstPage, std::uint64_t lastPage,
                               std::uint64_t generation) noexcept {
    for (const auto &slot : slots_) {
        const auto page = slot->pageIndex.load(std::memory_order_relaxed);
        if (slot->generation.load(std::memory_order_relaxed) != generation || page < firstPage ||
            page > lastPage)
            retirePublished(*slot);
        retire(*slot);
    }
}
bool M5PagePool::acknowledgeReadingPage(std::uint64_t pageIndex,
                                        std::uint64_t generation) noexcept {
    for (auto &slot : slots_) {
        if (slot->generation.load(std::memory_order_relaxed) == generation &&
            slot->pageIndex.load(std::memory_order_relaxed) == pageIndex)
            return acknowledge(*slot);
    }
    return false;
}
bool M5PagePool::acknowledge(Slot &slot) noexcept {
    auto expected = M5PageState::Reading;
    return slot.state.compare_exchange_strong(expected, M5PageState::Retired,
                                              std::memory_order_release, std::memory_order_relaxed);
}
bool M5PagePool::releaseRead(Slot &slot) noexcept {
    auto expected = M5PageState::Reading;
    return slot.state.compare_exchange_strong(expected, M5PageState::Published,
                                              std::memory_order_release, std::memory_order_relaxed);
}
bool M5PagePool::retirePublished(Slot &slot) noexcept {
    auto expected = M5PageState::Published;
    return slot.state.compare_exchange_strong(expected, M5PageState::Retired,
                                              std::memory_order_acq_rel, std::memory_order_relaxed);
}
bool M5PagePool::retirePublishedPage(std::uint64_t pageIndex, std::uint64_t generation) noexcept {
    for (auto &slot : slots_) {
        if (slot->generation.load(std::memory_order_acquire) == generation &&
            slot->pageIndex.load(std::memory_order_acquire) == pageIndex)
            return retirePublished(*slot) && retire(*slot);
    }
    return false;
}
bool M5PagePool::retire(Slot &slot) noexcept {
    auto expected = M5PageState::Retired;
    return slot.state.compare_exchange_strong(expected, M5PageState::Free,
                                              std::memory_order_release, std::memory_order_relaxed);
}
bool M5PagePool::abortFill(Slot &slot) noexcept {
    auto expected = M5PageState::Filling;
    return slot.state.compare_exchange_strong(expected, M5PageState::Free,
                                              std::memory_order_release, std::memory_order_relaxed);
}
} // namespace dsp::m5
