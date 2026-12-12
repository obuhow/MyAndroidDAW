#pragma once

#include "dsp/m5/HarmonicContextTimeline.h"
#include "dsp/m5/M5ResidentReader.h"
#include "dsp/m5/M5TimelineStore.h"
#include "dsp/m5/ModulationTimeline.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

enum class M5ControlStatus : std::uint8_t {
    Valid,
    Neutral,
    Missing,
    Stale,
    Corrupt,
    Cancelled,
};

class ModulationControlProvider {
  public:
    virtual ~ModulationControlProvider() = default;
    virtual std::uint64_t identity() const noexcept = 0;
    virtual std::int64_t sourceRange() const noexcept = 0;
    virtual std::int32_t sampleRate() const noexcept = 0;
    virtual std::int32_t windowSize() const noexcept = 0;
    virtual std::int64_t firstFrameSample() const noexcept { return windowSize(); }
    virtual std::int32_t hopSize() const noexcept = 0;
    virtual std::uint64_t frameCount() const noexcept = 0;
    virtual M5ControlStatus lookupAtSample(std::int64_t sample,
                                           ModulationFrame &out) const noexcept = 0;
    virtual M5ControlStatus readFrameByIndex(std::uint64_t index,
                                             ModulationFrame &out) const noexcept = 0;
};

class HarmonicControlProvider {
  public:
    virtual ~HarmonicControlProvider() = default;
    virtual std::uint64_t identity() const noexcept = 0;
    virtual std::int64_t sourceRange() const noexcept = 0;
    virtual std::int32_t sampleRate() const noexcept = 0;
    virtual std::int32_t windowSize() const noexcept = 0;
    virtual std::int64_t firstFrameSample() const noexcept { return windowSize(); }
    virtual std::int32_t hopSize() const noexcept = 0;
    virtual std::uint64_t frameCount() const noexcept = 0;
    virtual M5ControlStatus lookupAtSample(std::int64_t sample,
                                           HarmonicContextFrame &out) const noexcept = 0;
    virtual M5ControlStatus readFrameByIndex(std::uint64_t index,
                                             HarmonicContextFrame &out) const noexcept = 0;
};

class InMemoryModulationProvider final : public ModulationControlProvider {
  public:
    explicit InMemoryModulationProvider(const ModulationTimeline &timeline) noexcept
        : timeline_(&timeline) {}
    explicit InMemoryModulationProvider(const ModulationTimeline *timeline) noexcept
        : timeline_(timeline) {}
    std::uint64_t identity() const noexcept override {
        return timeline_ ? timeline_->revision() : 0;
    }
    std::int64_t sourceRange() const noexcept override {
        return timeline_ ? timeline_->sourceLength() : 0;
    }
    std::int32_t sampleRate() const noexcept override {
        return timeline_ ? timeline_->sampleRate() : 0;
    }
    std::int32_t windowSize() const noexcept override {
        return timeline_ ? timeline_->windowSize() : 0;
    }
    std::int32_t hopSize() const noexcept override { return timeline_ ? timeline_->hopSize() : 0; }
    std::uint64_t frameCount() const noexcept override {
        return timeline_ ? timeline_->frameCount() : 0;
    }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   ModulationFrame &out) const noexcept override;
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     ModulationFrame &out) const noexcept override;

  private:
    const ModulationTimeline *timeline_;
};

class InMemoryHarmonicProvider final : public HarmonicControlProvider {
  public:
    explicit InMemoryHarmonicProvider(const HarmonicContextTimeline &timeline) noexcept
        : timeline_(&timeline) {}
    explicit InMemoryHarmonicProvider(const HarmonicContextTimeline *timeline) noexcept
        : timeline_(timeline) {}
    std::uint64_t identity() const noexcept override {
        return timeline_ ? timeline_->config().revision : 0;
    }
    std::int64_t sourceRange() const noexcept override {
        return timeline_ ? timeline_->config().sourceLength : 0;
    }
    std::int32_t sampleRate() const noexcept override {
        return timeline_ ? HarmonicContextTimeline::kSampleRate : 0;
    }
    std::int32_t windowSize() const noexcept override {
        return timeline_ ? HarmonicContextTimeline::kWindow : 0;
    }
    std::int64_t firstFrameSample() const noexcept override {
        return timeline_ ? timeline_->config().sourceStart + windowSize() : 0;
    }
    std::int32_t hopSize() const noexcept override {
        return timeline_ ? HarmonicContextTimeline::kHop : 0;
    }
    std::uint64_t frameCount() const noexcept override {
        return timeline_ ? timeline_->frameCount() : 0;
    }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   HarmonicContextFrame &out) const noexcept override;
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     HarmonicContextFrame &out) const noexcept override;

  private:
    const HarmonicContextTimeline *timeline_;
};

class PagedModulationProvider final : public ModulationControlProvider {
  public:
    static constexpr std::size_t kCachePages = 4;
    explicit PagedModulationProvider(const M5TimelineStore &store,
                                     std::int64_t sourceStart = 0) noexcept
        : store_(&store), sourceStart_(sourceStart) {}
    std::uint64_t identity() const noexcept override { return store_ ? store_->revision() : 0; }
    std::int64_t sourceRange() const noexcept override {
        return store_ ? sourceStart_ + store_->config().sourceLength : 0;
    }
    std::int32_t sampleRate() const noexcept override {
        return store_ ? store_->config().sampleRate : 0;
    }
    std::int32_t windowSize() const noexcept override {
        return store_ ? store_->config().windowSize : 0;
    }
    std::int64_t firstFrameSample() const noexcept override { return sourceStart_ + windowSize(); }
    std::int32_t hopSize() const noexcept override { return store_ ? store_->config().hopSize : 0; }
    std::uint64_t frameCount() const noexcept override { return store_ ? store_->frameCount() : 0; }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   ModulationFrame &out) const noexcept override;
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     ModulationFrame &out) const noexcept override;

  private:
    M5ControlStatus load(std::uint64_t page, ModulationFrame &out) const noexcept;
    const M5TimelineStore *store_;
    std::int64_t sourceStart_;
    mutable std::array<std::array<ModulationFrame, M5TimelineStore::kPageFrames>, kCachePages>
        pages_{};
    mutable std::array<std::uint64_t, kCachePages> pageNumbers_{};
    mutable std::array<bool, kCachePages> loaded_{};
    mutable std::size_t nextSlot_ = 0;
};

class PagedHarmonicProvider final : public HarmonicControlProvider {
  public:
    static constexpr std::size_t kCachePages = 4;
    explicit PagedHarmonicProvider(const M5TimelineStore &store,
                                   std::int64_t sourceStart = 0) noexcept
        : store_(&store), sourceStart_(sourceStart) {}
    std::uint64_t identity() const noexcept override { return store_ ? store_->revision() : 0; }
    std::int64_t sourceRange() const noexcept override {
        return store_ ? sourceStart_ + store_->config().sourceLength : 0;
    }
    std::int32_t sampleRate() const noexcept override {
        return store_ ? store_->config().sampleRate : 0;
    }
    std::int32_t windowSize() const noexcept override {
        return store_ ? store_->config().windowSize : 0;
    }
    std::int64_t firstFrameSample() const noexcept override { return sourceStart_ + windowSize(); }
    std::int32_t hopSize() const noexcept override { return store_ ? store_->config().hopSize : 0; }
    std::uint64_t frameCount() const noexcept override { return store_ ? store_->frameCount() : 0; }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   HarmonicContextFrame &out) const noexcept override;
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     HarmonicContextFrame &out) const noexcept override;

  private:
    M5ControlStatus load(std::uint64_t page, HarmonicContextFrame &out) const noexcept;
    const M5TimelineStore *store_;
    std::int64_t sourceStart_;
    mutable std::array<std::array<HarmonicContextFrame, M5TimelineStore::kPageFrames>, kCachePages>
        pages_{};
    mutable std::array<std::uint64_t, kCachePages> pageNumbers_{};
    mutable std::array<bool, kCachePages> loaded_{};
    mutable std::size_t nextSlot_ = 0;
};

// Audio-side providers backed only by resident, prefilled page pools.  They
// never touch a file and borrow the reader/resource lifetime supplied by the
// owning render bundle.
class M5ResidentModulationProvider final : public ModulationControlProvider {
  public:
    M5ResidentModulationProvider(M5ResidentTimelineReader reader, std::uint64_t revision) noexcept
        : reader_(reader), revision_(revision) {}
    std::uint64_t identity() const noexcept override { return revision_; }
    std::int64_t sourceRange() const noexcept override { return reader_.sourceRange(); }
    std::int32_t sampleRate() const noexcept override { return reader_.sampleRate(); }
    std::int32_t windowSize() const noexcept override { return reader_.windowSize(); }
    std::int64_t firstFrameSample() const noexcept override { return reader_.firstFrameSample(); }
    std::int32_t hopSize() const noexcept override { return reader_.hopSize(); }
    std::uint64_t frameCount() const noexcept override { return reader_.frameCount(); }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   ModulationFrame &out) const noexcept override;
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     ModulationFrame &out) const noexcept override;

  private:
    M5ResidentTimelineReader reader_;
    std::uint64_t revision_;
};

class M5ResidentHarmonicProvider final : public HarmonicControlProvider {
  public:
    M5ResidentHarmonicProvider(M5ResidentTimelineReader reader, std::uint64_t revision) noexcept
        : reader_(reader), revision_(revision) {}
    std::uint64_t identity() const noexcept override { return revision_; }
    std::int64_t sourceRange() const noexcept override { return reader_.sourceRange(); }
    std::int32_t sampleRate() const noexcept override { return reader_.sampleRate(); }
    std::int32_t windowSize() const noexcept override { return reader_.windowSize(); }
    std::int64_t firstFrameSample() const noexcept override { return reader_.firstFrameSample(); }
    std::int32_t hopSize() const noexcept override { return reader_.hopSize(); }
    std::uint64_t frameCount() const noexcept override { return reader_.frameCount(); }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   HarmonicContextFrame &out) const noexcept override;
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     HarmonicContextFrame &out) const noexcept override;

  private:
    M5ResidentTimelineReader reader_;
    std::uint64_t revision_;
};

} // namespace dsp::m5
