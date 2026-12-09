#pragma once

#include "dsp/DynamicBiquadEQ.h"
#include "dsp/Mixer.h"
#include "dsp/SidechainUnmasker.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace dsp {

struct ReductionFrame {
    std::size_t trackIndex = 0;
    std::uint64_t trackId = 0;
    std::uint64_t epoch = 0;
    bool valid = true;
    std::array<float, 2 * DynamicBiquadEQ::kMaxBands> dynamic{};
    std::array<float, SidechainUnmasker::kMaxBands> unmask{};
    // Same indexing as the gains. NaN means no comparator sample.
    std::array<float, 2 * DynamicBiquadEQ::kMaxBands> dynamicDetector = [] {
        std::array<float, 2 * DynamicBiquadEQ::kMaxBands> levels;
        levels.fill(std::numeric_limits<float>::quiet_NaN());
        return levels;
    }();
    std::array<float, SidechainUnmasker::kMaxBands> unmaskDetector = [] {
        std::array<float, SidechainUnmasker::kMaxBands> levels;
        levels.fill(std::numeric_limits<float>::quiet_NaN());
        return levels;
    }();
};

// Single callback writer / concurrent readers; all frame fields are atomic so the
// sequence validation never races over non-atomic storage.
class ReductionPublication {
  public:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<float>::is_always_lock_free);
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    static constexpr std::size_t kKeysBusSlot = kMaxTracks;
    static constexpr std::size_t kSlots = kMaxTracks + 1;

    [[nodiscard]] std::uint64_t epoch() const noexcept {
        return epoch_.load(std::memory_order_acquire);
    }
    std::uint64_t invalidate() noexcept {
        return epoch_.fetch_add(1, std::memory_order_acq_rel) + 1;
    }
    void publish(std::uint64_t blockEpoch, const ReductionFrame &frame) noexcept {
        if (blockEpoch != epoch() || frame.trackIndex >= kSlots)
            return;
        auto &slot = slots_[frame.trackIndex];
        const auto oldEpoch = slot.epoch.load(std::memory_order_acquire);
        const auto oldOwner = slot.trackId.load(std::memory_order_relaxed);
        if (oldEpoch == blockEpoch && oldOwner > frame.trackId)
            return;
        slot.sequence.fetch_add(1, std::memory_order_acq_rel);
        // If a reader sees any field from a newer write, its closing sequence
        // load must also see at least that writer's opening (odd) sequence.
        slot.trackId.store(frame.trackId, std::memory_order_release);
        slot.epoch.store(blockEpoch, std::memory_order_release);
        slot.valid.store(frame.valid, std::memory_order_release);
        for (std::size_t i = 0; i < frame.dynamic.size(); ++i) {
            slot.dynamic[i].store(frame.dynamic[i], std::memory_order_release);
            slot.dynamicDetector[i].store(frame.dynamicDetector[i], std::memory_order_release);
        }
        for (std::size_t i = 0; i < frame.unmask.size(); ++i) {
            slot.unmask[i].store(frame.unmask[i], std::memory_order_release);
            slot.unmaskDetector[i].store(frame.unmaskDetector[i], std::memory_order_release);
        }
        slot.sequence.fetch_add(1, std::memory_order_release);
    }
    [[nodiscard]] bool read(std::size_t trackIndex, std::uint64_t trackId,
                            ReductionFrame &out) const noexcept {
        if (trackIndex >= kSlots)
            return false;
        const auto currentEpoch = epoch();
        const auto &slot = slots_[trackIndex];
        for (int attempt = 0; attempt < 4; ++attempt) {
            const auto before = slot.sequence.load(std::memory_order_acquire);
            if ((before & 1U) != 0)
                continue;
            ReductionFrame frame{};
            frame.trackIndex = trackIndex;
            frame.trackId = slot.trackId.load(std::memory_order_acquire);
            frame.epoch = slot.epoch.load(std::memory_order_acquire);
            frame.valid = slot.valid.load(std::memory_order_acquire);
            for (std::size_t i = 0; i < frame.dynamic.size(); ++i) {
                frame.dynamic[i] = slot.dynamic[i].load(std::memory_order_acquire);
                frame.dynamicDetector[i] = slot.dynamicDetector[i].load(std::memory_order_acquire);
            }
            for (std::size_t i = 0; i < frame.unmask.size(); ++i) {
                frame.unmask[i] = slot.unmask[i].load(std::memory_order_acquire);
                frame.unmaskDetector[i] = slot.unmaskDetector[i].load(std::memory_order_acquire);
            }
            const auto after = slot.sequence.load(std::memory_order_acquire);
            if (before == after && frame.valid && frame.epoch == currentEpoch &&
                frame.epoch == epoch() && frame.trackId == trackId) {
                out = frame;
                return true;
            }
        }
        return false;
    }

  private:
    struct Slot {
        std::atomic<std::uint64_t> sequence{0};
        std::atomic<std::uint64_t> trackId{0};
        std::atomic<std::uint64_t> epoch{0};
        std::atomic<bool> valid{false};
        std::array<std::atomic<float>, 2 * DynamicBiquadEQ::kMaxBands> dynamic{};
        std::array<std::atomic<float>, SidechainUnmasker::kMaxBands> unmask{};
        std::array<std::atomic<float>, 2 * DynamicBiquadEQ::kMaxBands> dynamicDetector{};
        std::array<std::atomic<float>, SidechainUnmasker::kMaxBands> unmaskDetector{};
    };
    std::atomic<std::uint64_t> epoch_{1};
    std::array<Slot, kSlots> slots_{};
};

} // namespace dsp
