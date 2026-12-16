#pragma once

#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5PagePool.h"
#include "dsp/m5/M5TimelineStore.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp::m5 {

enum class M5PrefetchStatus : std::uint8_t { Ready, Missing, Stale, Cancelled, QueueFull };

// Platform-neutral bounded scheduler. The Android worker may execute requests
// off-thread; RT only consumes already-filled page slots.
class M5Prefetch {
  public:
    explicit M5Prefetch(std::size_t capacity);
    bool request(std::int64_t startSample, std::uint32_t frames) noexcept;
    bool requestPage(std::uint64_t pageIndex, std::int64_t startSample,
                     std::uint32_t frames) noexcept;
    void cancel() noexcept {
        head_ = tail_;
        cancelled_ = true;
    }
    void replace() noexcept {
        head_ = tail_;
        cancelled_ = false;
    }
    bool pending() const noexcept { return head_ != tail_; }
    bool cancelled() const noexcept { return cancelled_; }
    std::size_t capacity() const noexcept { return capacity_; }
    static constexpr std::size_t allocationBytes(std::size_t capacity) noexcept {
        return sizeof(M5Prefetch) + capacity * sizeof(Request);
    }
    std::int64_t startSample() const noexcept { return start_; }
    std::uint32_t frames() const noexcept { return frames_; }
    M5PrefetchStatus service(const M5PcmStore &store, M5PagePool &pool,
                             const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
    M5PrefetchStatus service(const M5TimelineStore &store, M5PagePool &pool, std::uint64_t revision,
                             bool modulation, std::uint64_t generation) noexcept;
    // Single non-RT producer, with an empty request queue. Keeps overlapping
    // pages and reclaims pages outside the new window. QueueFull is retryable
    // after the reader releases an out-of-window page.
    M5PrefetchStatus serviceWindow(const M5PcmStore &, M5PagePool &, std::uint64_t generation,
                                   std::int64_t startSample, std::uint32_t frames) noexcept;
    M5PrefetchStatus serviceWindow(const M5TimelineStore &, M5PagePool &, std::uint64_t generation,
                                   std::uint64_t firstFrame, std::uint64_t lastFrame) noexcept;

  private:
    std::size_t capacity_;
    struct Request {
        std::uint64_t pageIndex = 0;
        std::int64_t start = 0;
        std::uint32_t frames = 0;
    };
    std::vector<Request> requests_;
    std::size_t head_ = 0;
    std::size_t tail_ = 0;
    bool cancelled_ = false;
    std::int64_t start_ = 0;
    std::uint32_t frames_ = 0;
};

} // namespace dsp::m5
