#pragma once

#include <cstdint>

namespace dsp {

inline constexpr double kMinBpm = 20.0;
inline constexpr double kMaxBpm = 300.0;
inline constexpr double kDefaultBpm = 120.0;
inline constexpr std::int32_t kTicksPerBeat = 960;

struct TimeSignature {
    std::uint32_t numerator = 4;
    std::uint32_t denominator = 4;
};

struct BarBeatTick {
    std::int64_t bar = 1;
    std::int32_t beat = 1;
    std::int32_t tick = 0;
};

enum class SnapDivision { Bar, Beat, HalfBeat, QuarterBeat };

class TempoGrid final {
  public:
    TempoGrid(double sampleRate = 48000.0, double bpm = kDefaultBpm,
              TimeSignature sig = {}) noexcept;

    void setSampleRate(double sampleRate) noexcept;
    void setBpm(double bpm) noexcept;
    void setTimeSignature(TimeSignature sig) noexcept;

    double sampleRate() const noexcept;
    double bpm() const noexcept;
    TimeSignature timeSignature() const noexcept;
    double framesPerBeat() const noexcept;
    double framesPerBar() const noexcept;

    BarBeatTick frameToBarBeatTick(std::int64_t frame) const noexcept;
    std::int64_t barBeatTickToFrame(BarBeatTick pos) const noexcept;
    std::int64_t snapFrame(std::int64_t frame, SnapDivision division) const noexcept;

  private:
    double sampleRate_;
    double bpm_;
    TimeSignature timeSignature_;
};

} // namespace dsp
