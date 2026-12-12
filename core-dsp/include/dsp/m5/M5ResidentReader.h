#pragma once

#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5PagePool.h"
#include "dsp/m5/M5TimelineStore.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace dsp::m5 {

// These views borrow a pool and immutable identity/configuration.  They are
// intended for one RT consumer.  All page acquisition is bounded and all
// backing-store work is performed by M5Prefetch::service on the worker.
class M5ResidentPcmReader {
  public:
    M5ResidentPcmReader(M5PagePool *pool, M5RenderIdentity identity, std::uint32_t channels,
                        std::uint32_t pageFrames, std::int64_t startSample, std::int64_t endSample,
                        std::uint64_t generation) noexcept
        : pool_(pool), identity_(identity), channels_(channels), pageFrames_(pageFrames),
          startSample_(startSample), endSample_(endSample), generation_(generation) {}

    M5CacheStatus read(std::int64_t startSample, std::span<float> output,
                       const M5RenderIdentity &expected) const noexcept;

  private:
    M5PagePool *pool_;
    M5RenderIdentity identity_;
    std::uint32_t channels_;
    std::uint32_t pageFrames_;
    std::int64_t startSample_;
    std::int64_t endSample_;
    std::uint64_t generation_;
};

class M5ResidentTimelineReader {
  public:
    M5ResidentTimelineReader(M5PagePool *pool, M5TimelineStoreConfig config,
                             std::uint64_t frameCount, bool modulation, std::uint64_t generation,
                             std::int64_t sourceStart = 0) noexcept
        : pool_(pool), config_(config), frameCount_(frameCount), modulation_(modulation),
          generation_(generation), sourceStart_(sourceStart) {}

    std::int64_t sourceRange() const noexcept { return sourceStart_ + config_.sourceLength; }
    std::int32_t sampleRate() const noexcept { return config_.sampleRate; }
    std::int32_t windowSize() const noexcept { return config_.windowSize; }
    std::int64_t firstFrameSample() const noexcept { return sourceStart_ + windowSize(); }
    std::int32_t hopSize() const noexcept { return config_.hopSize; }
    std::uint64_t frameCount() const noexcept { return frameCount_; }

    M5ReadStatus read(std::uint64_t index, std::uint64_t expectedRevision,
                      ModulationFrame *out) const noexcept;
    M5ReadStatus read(std::uint64_t index, std::uint64_t expectedRevision,
                      HarmonicContextFrame *out) const noexcept;
    M5ReadStatus readAtSample(std::int64_t sample, std::uint64_t expectedRevision,
                              ModulationFrame *out) const noexcept;
    M5ReadStatus readAtSample(std::int64_t sample, std::uint64_t expectedRevision,
                              HarmonicContextFrame *out) const noexcept;

  private:
    M5PagePool *pool_;
    M5TimelineStoreConfig config_;
    std::uint64_t frameCount_;
    bool modulation_;
    std::uint64_t generation_;
    std::int64_t sourceStart_;
};

} // namespace dsp::m5
