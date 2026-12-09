#pragma once

#include "dsp/m5/M5Control.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dsp::m5 {

class ModulationTimeline {
  public:
    static constexpr std::size_t kDefaultStorageBudgetBytes = 64u * 1024u * 1024u;

    struct Config {
        std::uint64_t revision = 0;
        std::int32_t sampleRate = 48000;
        std::int32_t windowSize = 2048;
        std::int32_t hopSize = 512;
        std::int64_t sourceLength = 0;
        std::uint32_t algorithmVersion = 1;
        std::size_t storageBudgetBytes = kDefaultStorageBudgetBytes;
    };

    struct CreateResult;

    ModulationTimeline() = default;
    ModulationTimeline(const Config &cfg, std::vector<ModulationFrame> frames);
    ModulationTimeline(const ModulationTimeline &) = default;
    ModulationTimeline &operator=(const ModulationTimeline &) = default;
    ModulationTimeline(ModulationTimeline &&) = default;
    ModulationTimeline &operator=(ModulationTimeline &&) = default;

    static CreateResult create(const Config &cfg, std::vector<ModulationFrame> frames);
    static ModulationTimeline fromFrames(const Config &cfg, std::vector<ModulationFrame> frames);

    static std::pair<bool, std::string> validate(const Config &cfg,
                                                 const std::vector<ModulationFrame> &frames);

    bool valid() const noexcept { return valid_; }
    const std::string &error() const noexcept { return error_; }

    std::uint64_t revision() const noexcept { return cfg_.revision; }
    std::uint32_t algorithmVersion() const noexcept { return cfg_.algorithmVersion; }
    std::int32_t sampleRate() const noexcept { return cfg_.sampleRate; }
    std::int32_t windowSize() const noexcept { return cfg_.windowSize; }
    std::int32_t hopSize() const noexcept { return cfg_.hopSize; }
    std::int64_t sourceLength() const noexcept { return cfg_.sourceLength; }
    std::size_t frameCount() const noexcept { return frames_.size(); }
    std::size_t storageBytes() const noexcept { return frames_.size() * sizeof(ModulationFrame); }
    const ModulationFrame *data() const noexcept {
        return frames_.empty() ? nullptr : frames_.data();
    }
    const ModulationFrame &frame(std::size_t index) const;
    const ModulationFrame &operator[](std::size_t index) const { return frame(index); }
    bool empty() const noexcept { return frames_.empty(); }
    const Config &config() const noexcept { return cfg_; }
    const std::vector<ModulationFrame> &frames() const noexcept { return frames_; }

  private:
    Config cfg_{};
    std::vector<ModulationFrame> frames_;
    bool valid_ = false;
    std::string error_;
};

struct ModulationTimeline::CreateResult {
    bool ok = false;
    std::string error;
    ModulationTimeline timeline;
};

class TimelineReader {
  public:
    TimelineReader() noexcept : timeline_(nullptr), expectedRevision_(0) {}
    explicit TimelineReader(const ModulationTimeline &timeline) noexcept;
    TimelineReader(const ModulationTimeline &timeline, std::uint64_t expectedRevision) noexcept;

    bool hasTimeline() const noexcept { return timeline_ != nullptr; }
    std::uint64_t expectedRevision() const noexcept { return expectedRevision_; }

    ModulationFrame read(std::int64_t sample) const noexcept;
    ModulationFrame at(std::int64_t sample) const noexcept { return read(sample); }
    ModulationFrame lookup(std::int64_t sample) const noexcept { return read(sample); }
    ModulationFrame get(std::int64_t sample) const noexcept { return read(sample); }
    ModulationFrame frameAt(std::int64_t sample) const noexcept { return read(sample); }

    bool hasApplicableFrame(std::int64_t sample) const noexcept;
    bool applicable(std::int64_t sample) const noexcept { return hasApplicableFrame(sample); }

    std::int64_t nextBoundary(std::int64_t sample) const noexcept;
    std::int64_t nextControlBoundary(std::int64_t sample) const noexcept {
        return nextBoundary(sample);
    }
    std::int64_t nextFrameBoundary(std::int64_t sample) const noexcept {
        return nextBoundary(sample);
    }

  private:
    const ModulationTimeline *timeline_;
    std::uint64_t expectedRevision_;
};

} // namespace dsp::m5