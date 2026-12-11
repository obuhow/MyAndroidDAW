#pragma once

#include "dsp/m5/M5TimelineStore.h"

namespace dsp::m5 {

// Borrowed RT view. The store must be resident/validated before construction;
// this class deliberately has no ownership and performs no I/O.
class M5TimelineReader {
  public:
    M5TimelineReader(const M5TimelineStore *store, std::uint64_t revision) noexcept
        : store_(store), revision_(revision) {}
    M5ReadStatus read(std::uint64_t index, ModulationFrame &frame) const noexcept {
        return store_ == nullptr ? M5ReadStatus::Missing : store_->read(index, revision_, &frame);
    }
    M5ReadStatus read(std::uint64_t index, HarmonicContextFrame &frame) const noexcept {
        return store_ == nullptr ? M5ReadStatus::Missing : store_->read(index, revision_, &frame);
    }
    std::uint64_t revision() const noexcept { return revision_; }

  private:
    const M5TimelineStore *store_;
    std::uint64_t revision_;
};

} // namespace dsp::m5
