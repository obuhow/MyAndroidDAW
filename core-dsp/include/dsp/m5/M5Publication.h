#pragma once

#include "dsp/m5/M5PagePool.h"

#include <atomic>
#include <cstdint>

namespace dsp::m5 {

class M5Publication {
  public:
    explicit M5Publication(M5PagePool &pool) noexcept : pool_(pool) {}
    bool publish(M5PagePool::Slot &slot) noexcept { return pool_.publish(slot); }
    M5PagePool::Slot *acquire(std::uint64_t generation) noexcept {
        return pool_.acquirePublished(generation);
    }
    bool acknowledge(M5PagePool::Slot &slot) noexcept { return pool_.acknowledge(slot); }

  private:
    M5PagePool &pool_;
};

} // namespace dsp::m5
