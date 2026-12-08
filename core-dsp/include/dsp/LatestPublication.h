#pragma once

#include <array>
#include <atomic>

namespace dsp {

// One producer owns the writable slot; one consumer owns the readable slot.
// Only the middle slot can change hands. References must not survive the
// corresponding publish/acquire operation.
template <typename T> class LatestPublication {
  public:
    T &writable() noexcept { return slots_[writer_]; }

    // Returns true if an unread publication was replaced.
    bool publish() noexcept {
        const auto previous = middle_.exchange(writer_ | kDirty);
        writer_ = previous & kIndex;
        return (previous & kDirty) != 0;
    }

    const T *acquire() noexcept {
        if ((middle_.load() & kDirty) == 0)
            return nullptr;
        reader_ = middle_.exchange(reader_) & kIndex;
        return &slots_[reader_];
    }

    const T &readable() const noexcept { return slots_[reader_]; }

  private:
    static constexpr unsigned kDirty = 4;
    static constexpr unsigned kIndex = 3;
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    std::array<T, 3> slots_{};
    std::atomic<unsigned> middle_{1};
    unsigned writer_{2};
    unsigned reader_{0};
};

} // namespace dsp
