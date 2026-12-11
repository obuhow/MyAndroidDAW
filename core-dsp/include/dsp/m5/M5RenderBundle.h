#pragma once

#include "dsp/m5/M5RenderIdentity.h"

#include <cstdint>
#include <memory>

namespace dsp::m5 {

class M5RenderBundle {
  public:
    enum class Readiness : std::uint8_t { Pending, Ready, Cancelled, Failed, Stale };
    M5RenderBundle(M5RenderIdentity identity, std::uint32_t requiredStreams,
                   std::int64_t startSample, std::int64_t endSample) noexcept
        : identity_(identity), requiredStreams_(requiredStreams), start_(startSample),
          end_(endSample) {
        if (!identity_.valid() || requiredStreams_ == 0 || end_ < start_)
            readiness_ = Readiness::Failed;
    }
    bool markStreamComplete() noexcept {
        if (readiness_ != Readiness::Pending)
            return false;
        if (completed_ == requiredStreams_)
            return false;
        ++completed_;
        if (completed_ == requiredStreams_)
            readiness_ = Readiness::Ready;
        return true;
    }
    void cancel() noexcept {
        if (readiness_ == Readiness::Pending)
            readiness_ = Readiness::Cancelled;
    }
    void fail() noexcept {
        if (readiness_ == Readiness::Pending)
            readiness_ = Readiness::Failed;
    }
    void stale() noexcept {
        if (readiness_ == Readiness::Pending)
            readiness_ = Readiness::Stale;
    }
    const M5RenderIdentity &identity() const noexcept { return identity_; }
    Readiness readiness() const noexcept { return readiness_; }
    std::uint32_t completedStreams() const noexcept { return completed_; }
    std::uint32_t requiredStreams() const noexcept { return requiredStreams_; }
    bool matches(const M5RenderIdentity &identity) const noexcept { return identity_ == identity; }
    std::int64_t startSample() const noexcept { return start_; }
    std::int64_t endSample() const noexcept { return end_; }

  private:
    M5RenderIdentity identity_;
    std::uint32_t requiredStreams_;
    std::uint32_t completed_ = 0;
    std::int64_t start_;
    std::int64_t end_;
    Readiness readiness_ = Readiness::Pending;
};

} // namespace dsp::m5
