#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace dsp::m5 {

enum class M5PageState : std::uint8_t { Free, Filling, Published, Reading, Retired };

static_assert(std::atomic<std::uint8_t>::is_always_lock_free,
              "M5 RT page state requires lock-free atomics");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "M5 RT page metadata requires lock-free atomics");

// Fixed-capacity ownership primitive.  Payload is never touched by the state
// machine; producers fill an exclusive slot before release-publishing it.
class M5PagePool {
  public:
    struct Slot {
        std::atomic<M5PageState> state{M5PageState::Free};
        std::atomic<std::uint64_t> generation{0};
        std::atomic<std::uint64_t> pageIndex{0};
        std::vector<std::byte> payload;
    };
    M5PagePool(std::size_t slots, std::size_t bytesPerSlot);
    Slot *tryAcquireFill() noexcept;
    bool setMetadata(Slot &, std::uint64_t pageIndex, std::uint64_t generation) noexcept;
    static bool nextGeneration(std::uint64_t current, std::uint64_t *next) noexcept;
    bool publish(Slot &) noexcept;
    Slot *acquirePublished(std::uint64_t generation) noexcept;
    Slot *acquirePublishedPage(std::uint64_t pageIndex, std::uint64_t generation) noexcept;
    bool isPublishedPage(std::uint64_t pageIndex, std::uint64_t generation) const noexcept;
    // Single producer only. A page currently pinned by the reader is resident
    // and cannot be reclaimed until that read completes.
    bool isResidentPage(std::uint64_t pageIndex, std::uint64_t generation) const noexcept;
    void retireOutside(std::uint64_t firstPage, std::uint64_t lastPage,
                       std::uint64_t generation) noexcept;
    bool acknowledgeReadingPage(std::uint64_t pageIndex, std::uint64_t generation) noexcept;
    bool acknowledge(Slot &) noexcept;
    // Completes a bounded resident read without making the immutable page
    // unavailable to the same single consumer. Reclamation is a separate
    // non-RT operation after bundle replacement.
    bool releaseRead(Slot &) noexcept;
    bool retirePublished(Slot &) noexcept;
    bool retirePublishedPage(std::uint64_t pageIndex, std::uint64_t generation) noexcept;
    bool retire(Slot &) noexcept;
    bool abortFill(Slot &) noexcept;
    std::size_t size() const noexcept { return slots_.size(); }

  private:
    std::vector<std::unique_ptr<Slot>> slots_;
};

} // namespace dsp::m5
